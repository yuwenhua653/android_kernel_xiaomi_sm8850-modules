// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nezha camera scheduling leases. ioctl numbers and manual watchdog period
 * from mi_cam.h (Copyright (c) 2017-2019, The Linux Foundation) and mi_cam.c
 * in JohnTheFarm3r/android_kernel_xiaomi_nezha d0275a26d614.
 *
 * Native CRM events are the primary source. Never accept a PID, a package
 * name, or policy data from userspace. No callbacks from scheduler code.
 */
#include <linux/cred.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/jiffies.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/pid.h>
#include <linux/sched/signal.h>
#include <linux/timekeeping.h>
#include <linux/workqueue.h>

#include "../nezha_cam_events.h"

#define MI_CAM_SCHED_ENABLE   _IO(240, 0)
#define MI_CAM_SCHED_DISABLE  _IO(240, 1)
#define MI_CAM_SCHED_SET_WDOG _IO(240, 4)
#define MI_CAM_TIMEOUT_NS     (5ULL * NSEC_PER_SEC)
#define MI_CAM_CRM_NS         (750ULL * NSEC_PER_MSEC)
#define MI_CAM_SWEEP_MS       250

extern void nezha_walt_camera_lease(unsigned int slot, u64 until);

enum { CRM_SLOT, MANUAL_SLOT, LEASE_COUNT };

struct micam_lease {
	struct file *file;
	struct pid *owner;
	u64 expires;
};

static DEFINE_MUTEX(lease_lock);
static struct micam_lease leases[LEASE_COUNT];
static unsigned long crm_frames, manual_enables, lease_timeouts;

static void micam_sweep(struct work_struct *work);
static DECLARE_DELAYED_WORK(lease_sweep, micam_sweep);

static bool micam_caller(void)
{
	return __kuid_val(current_uid()) == 1047 &&
	       __kuid_val(current_euid()) == 1047;
}

/* Caller holds lease_lock. Drop the TGID reference after revocation. */
static void revoke_lease(unsigned int slot)
{
	struct micam_lease *s = &leases[slot];

	if (!s->owner)
		return;
	nezha_walt_camera_lease(slot, 0);
	put_pid(s->owner);
	*s = (struct micam_lease){};
}

static bool micam_expire(u64 now)
{
	bool active = false;
	unsigned int i;

	for (i = 0; i < LEASE_COUNT; ++i) {
		if (leases[i].owner && now >= leases[i].expires) {
			revoke_lease(i);
			lease_timeouts++;
		}
		active |= !!leases[i].owner;
	}
	return active;
}

/*
 * WALT enforces the exact deadline using boottime, even when work is
 * delayed across suspend. The worker only frees stale identity references.
 * A queued sweep is never postponed by a different slot's frame stream.
 */
static void micam_sweep(struct work_struct *work)
{
	mutex_lock(&lease_lock);
	if (micam_expire(ktime_get_boottime_ns()))
		schedule_delayed_work(&lease_sweep, msecs_to_jiffies(MI_CAM_SWEEP_MS));
	mutex_unlock(&lease_lock);
}

static void renew_lease(unsigned int slot, struct file *file, u64 expires)
{
	struct micam_lease *s = &leases[slot];

	if (!s->owner) {
		s->file = file;
		s->owner = get_pid(task_tgid(current));
	}
	s->expires = expires;
	nezha_walt_camera_lease(slot, expires);
	schedule_delayed_work(&lease_sweep, msecs_to_jiffies(MI_CAM_SWEEP_MS));
}

static int micam_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct micam_lease *s = &leases[CRM_SLOT];
	struct file *file = data;
	u64 now;

	if (!file || (event != NEZHA_CAM_FRAME && event != NEZHA_CAM_CLOSE))
		return NOTIFY_DONE;
	if (event == NEZHA_CAM_FRAME && !micam_caller())
		return NOTIFY_DONE;

	mutex_lock(&lease_lock);
	now = ktime_get_boottime_ns();
	micam_expire(now);
	if (event == NEZHA_CAM_CLOSE) {
		/* Final fput need not run in the original caller's context. */
		if (s->file == file)
			revoke_lease(CRM_SLOT);
	} else {
		/* CRM has one open file. A passed file may change submitter. */
		if (s->owner && (s->file != file || s->owner != task_tgid(current)))
			revoke_lease(CRM_SLOT);
		renew_lease(CRM_SLOT, file, now + MI_CAM_CRM_NS);
		crm_frames++;
	}
	mutex_unlock(&lease_lock);
	return NOTIFY_OK;
}

static long micam_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct micam_lease *s = &leases[MANUAL_SLOT];
	u64 now;
	long ret = 0;

	if (!micam_caller())
		return -EACCES;
	mutex_lock(&lease_lock);
	now = ktime_get_boottime_ns();
	micam_expire(now);
	switch (cmd) {
	case MI_CAM_SCHED_ENABLE:
	case MI_CAM_SCHED_SET_WDOG:
		if (s->owner && (s->file != file || s->owner != task_tgid(current))) {
			ret = -EBUSY;
			break;
		}
		if (cmd == MI_CAM_SCHED_SET_WDOG && !s->owner) {
			ret = -ETIMEDOUT;
			break;
		}
		renew_lease(MANUAL_SLOT, file, now + MI_CAM_TIMEOUT_NS);
		if (cmd == MI_CAM_SCHED_ENABLE)
			manual_enables++;
		break;
	case MI_CAM_SCHED_DISABLE:
		if (s->owner && (s->file != file || s->owner != task_tgid(current)))
			ret = -EPERM;
		else
			revoke_lease(MANUAL_SLOT);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&lease_lock);
	return ret;
}

static int micam_release(struct inode *inode, struct file *file)
{
	mutex_lock(&lease_lock);
	if (file == leases[MANUAL_SLOT].file)
		revoke_lease(MANUAL_SLOT);
	mutex_unlock(&lease_lock);
	return 0;
}

static int micam_get(char *buf, const struct kernel_param *kp)
{
	unsigned long value;
	u64 now;

	mutex_lock(&lease_lock);
	now = ktime_get_boottime_ns();
	if (kp->arg)
		value = *(unsigned long *)kp->arg;
	else
		value = leases[CRM_SLOT].expires > now ||
			leases[MANUAL_SLOT].expires > now;
	mutex_unlock(&lease_lock);
	return scnprintf(buf, PAGE_SIZE, "%lu\n", value);
}

static const struct kernel_param_ops micam_readonly = {
	.get = micam_get,
};
module_param_cb(crm_frames, &micam_readonly, &crm_frames, 0444);
module_param_cb(manual_enables, &micam_readonly, &manual_enables, 0444);
module_param_cb(lease_timeouts, &micam_readonly, &lease_timeouts, 0444);
module_param_cb(lease_active, &micam_readonly, NULL, 0444);

static const struct file_operations micam_fops = {
	.owner = THIS_MODULE,
	.release = micam_release,
	.unlocked_ioctl = micam_ioctl,
};

static struct miscdevice micam_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "mi_cam_sched",
	.fops = &micam_fops,
};

static struct notifier_block micam_notifier = {
	.notifier_call = micam_event,
};

static void micam_stop(void)
{
	/* Blocking unregister quiesces all CRM producers. The misc owner
	 * reference prevents module exit while an ioctl file remains open.
	 */
	nezha_cam_unregister(&micam_notifier);
	cancel_delayed_work_sync(&lease_sweep);
	mutex_lock(&lease_lock);
	revoke_lease(CRM_SLOT);
	revoke_lease(MANUAL_SLOT);
	mutex_unlock(&lease_lock);
}

static int __init micam_init(void)
{
	int ret = nezha_cam_register(&micam_notifier);

	if (ret)
		return ret;
	ret = misc_register(&micam_device);
	if (ret)
		micam_stop();
	return ret;
}

static void __exit micam_exit(void)
{
	misc_deregister(&micam_device);
	micam_stop();
}

module_init(micam_init);
module_exit(micam_exit);
MODULE_DESCRIPTION("Xiaomi Nezha camera task demand accounting");
MODULE_LICENSE("GPL v2");

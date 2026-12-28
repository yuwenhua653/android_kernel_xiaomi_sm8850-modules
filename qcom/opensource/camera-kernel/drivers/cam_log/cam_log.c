// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nezha camera log channel. Interface based on the GPL camera log driver
 * and cam_log.h (Copyright (c) 2017-2019, The Linux Foundation).
 * Reference: JohnTheFarm3r/android_kernel_xiaomi_nezha d0275a26d614,
 * techpack/camera/drivers/cam_log. Keep payloads out of the kernel log.
 */
#include "../nezha_cam_access.h"
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#define CAMLOG_SWITCH       _IOW('M', 1, int)
#define CAMLOG_DUMP         _IOW('M', 2, int)
#define CAMLOG_DEBUG_LEVEL  _IOW('M', 3, int)
#define CAMLOG_QUEUED_BYTES _IOR('M', 4, int)
#define CAMLOG_LAST_MESSAGE _IOR('M', 5, char *)
#define CAMLOG_DEBUG_ON     _IOW('M', 6, int)
#define CAMLOG_DEBUG_OFF    _IOW('M', 7, int)

#define CAMLOG_LEN 1024
/* The factory byte FIFO rounds six 1032-byte records to 8192 bytes. */
#define CAMLOG_DEPTH 7
#define CAMLOG_RECORD_BYTES (CAMLOG_LEN + sizeof(uid_t) + sizeof(pid_t))

struct camlog_record {
	char data[CAMLOG_LEN];
};

static struct camlog_record records[CAMLOG_DEPTH];
static struct camlog_record last_record;
static unsigned int head;
static unsigned int used;
static bool debug_enabled;
static DEFINE_MUTEX(log_lock);
static DECLARE_WAIT_QUEUE_HEAD(log_wait);

static ssize_t camlog_write(struct file *file, const char __user *src,
			    size_t count, loff_t *pos)
{
	struct camlog_record rec = {};
	size_t n = min_t(size_t, count, CAMLOG_LEN - 1);
	unsigned int index;

	if (!nezha_cam_service())
		return -EACCES;
	if (!n)
		return 0;
	if (copy_from_user(rec.data, src, n))
		return -EFAULT;
	n = strnlen(rec.data, n);
	if (!n)
		return 0;

	mutex_lock(&log_lock);
	index = (head + used) % CAMLOG_DEPTH;
	records[index] = rec;
	last_record = rec;
	if (used == CAMLOG_DEPTH)
		head = (head + 1) % CAMLOG_DEPTH;
	else
		used++;
	if (debug_enabled)
		pr_debug_ratelimited("camlog: queued %u records\n", used);
	mutex_unlock(&log_lock);
	wake_up_interruptible(&log_wait);
	return n;
}

static ssize_t camlog_read(struct file *file, char __user *dst,
			   size_t count, loff_t *pos)
{
	struct camlog_record rec;
	ssize_t n;

	if (!nezha_cam_service())
		return -EACCES;
	if (!count)
		return 0;
	mutex_lock(&log_lock);
	if (!used) {
		mutex_unlock(&log_lock);
		return 0;
	}
	n = strnlen(records[head].data, CAMLOG_LEN);
	if (count < n) {
		mutex_unlock(&log_lock);
		return -EMSGSIZE;
	}
	rec = records[head];
	head = (head + 1) % CAMLOG_DEPTH;
	used--;
	mutex_unlock(&log_lock);
	/* Like the vendor device, one read consumes one record. */
	return copy_to_user(dst, rec.data, n) ? -EFAULT : n;
}

static long camlog_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *ptr = (void __user *)arg;
	struct camlog_record rec;
	int value = 0;

	if (!nezha_cam_service())
		return -EACCES;
	if (cmd == CAMLOG_DEBUG_LEVEL && copy_from_user(&value, ptr, sizeof(value)))
		return -EFAULT;

	mutex_lock(&log_lock);
	switch (cmd) {
	case CAMLOG_SWITCH:
		debug_enabled = !debug_enabled;
		break;
	case CAMLOG_DUMP:
		/* Do not export camera payloads to dmesg. */
		pr_debug_ratelimited("camlog: draining %u records\n", used);
		used = 0;
		head = 0;
		break;
	case CAMLOG_DEBUG_LEVEL:
		debug_enabled = value > 0;
		break;
	case CAMLOG_DEBUG_ON:
	case CAMLOG_DEBUG_OFF:
		debug_enabled = cmd == CAMLOG_DEBUG_ON;
		break;
	case CAMLOG_QUEUED_BYTES:
		value = used * CAMLOG_RECORD_BYTES;
		mutex_unlock(&log_lock);
		return copy_to_user(ptr, &value, sizeof(value)) ? -EFAULT : 0;
	case CAMLOG_LAST_MESSAGE:
		rec = last_record;
		mutex_unlock(&log_lock);
		return copy_to_user(ptr, rec.data,
				    strnlen(rec.data, CAMLOG_LEN - 1) + 1) ? -EFAULT : 0;
	default:
		mutex_unlock(&log_lock);
		return -ENOTTY;
	}
	mutex_unlock(&log_lock);
	return 0;
}

static __poll_t camlog_poll(struct file *file, poll_table *wait)
{
	__poll_t mask;

	if (!nezha_cam_service())
		return EPOLLERR;
	poll_wait(file, &log_wait, wait);
	mutex_lock(&log_lock);
	mask = used ? EPOLLIN | EPOLLRDNORM : 0;
	mutex_unlock(&log_lock);
	return mask;
}

static const struct file_operations camlog_fops = {
	.owner = THIS_MODULE,
	.read = camlog_read,
	.write = camlog_write,
	.poll = camlog_poll,
	.unlocked_ioctl = camlog_ioctl,
};

static struct miscdevice camlog_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "camlog",
	.fops = &camlog_fops,
};
module_misc_device(camlog_device);

MODULE_DESCRIPTION("Xiaomi Nezha camera log queue");
MODULE_LICENSE("GPL v2");

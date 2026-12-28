// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nezha camera IPC. COC text ABI based on the GPL cam_msger.c and
 * cam_msger.h (Copyright (c) 2017-2019, The Linux Foundation) in
 * JohnTheFarm3r/android_kernel_xiaomi_nezha d0275a26d614,
 * techpack/camera/drivers/cam_msger. No task selection, memory,
 * scheduling or filesystem controls.
 *
 * The optional nezha.session mailbox is a local extension. The CRM
 * notifier supplies a borrowed file identity only, never frame data.
 */
#include "../nezha_cam_access.h"
#include "../nezha_cam_events.h"
#include <linux/fs.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/pid.h>
#include <linux/poll.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#define CAM_PEERS 7
#define CAM_NAME 60
#define CAM_FRAMES 16
#define CAM_FRAME_SIZE 2048
#define CAM_SESSION "nezha.session"
#define CAM_EXIT "1015"

/* Native protocol errors expected by camera clients. */
#define CAM_DUPLICATE   (-1002)
#define CAM_NO_SLOT     (-1003)
#define CAM_LONG_NAME   (-1004)
#define CAM_UNSUPPORTED (-1008)
#define CAM_FORMAT      (-1010)
#define CAM_NO_READER   (-1011)
#define CAM_SIZE        (-1013)
#define CAM_EMPTY       (-1016)
#define CAM_DENIED      (-1018)

struct cam_mailbox {
	struct file *file;
	struct pid *tgid;
	pid_t tid, pid;
	char name[CAM_NAME];
	unsigned int front, rear;
	u64 ticket;
	bool reading;
	char frames[CAM_FRAMES][CAM_FRAME_SIZE];
};

/*
 * All queue and session state is protected by peers_lock. The last slot
 * is private to the CRM subscriber and never participates in COC routing.
 * The static waitqueue lives through fput and poll queue removal.
 */
static struct cam_mailbox *peers[CAM_PEERS + 1];
static DEFINE_MUTEX(peers_lock);
static DECLARE_WAIT_QUEUE_HEAD(peers_wait);
static bool subscribed;
static struct {
	const void *source;
	u64 last_ns, seq, dropped;
} session;

static bool cam_ipc_allowed(void)
{
	/* Recheck credentials on each operation, even for passed descriptors. */
	return nezha_cam_service() && __kuid_val(current_uid()) == 1047 &&
	       __kuid_val(current_euid()) == 1047;
}

static int cam_ipc_open(struct inode *inode, struct file *file)
{
	return cam_ipc_allowed() ? 0 : -EACCES;
}

static struct cam_mailbox *find_peer(struct file *file)
{
	unsigned int i;

	for (i = 0; i <= CAM_PEERS; ++i)
		if (peers[i] && peers[i]->file == file &&
		    peers[i]->tgid == task_tgid(current))
			return peers[i];
	return NULL;
}

/* Process names are also included as strings in exit notifications. */
static bool valid_label(const char *name)
{
	const unsigned char *c = (const unsigned char *)name;

	if (!*c)
		return false;
	for (; *c; ++c)
		if (*c < '!' || *c > '~' || *c == '|' || *c == '"' || *c == '\\')
			return false;
	return true;
}

static int register_reader(struct file *file, const char *name)
{
	struct cam_mailbox *box;
	unsigned int i, slot = CAM_PEERS;
	bool monitor = !strcmp(name, CAM_SESSION);

	if (strnlen(name, CAM_NAME) == CAM_NAME)
		return CAM_LONG_NAME;
	if (!valid_label(name) || !strcmp(name, CAM_EXIT))
		return CAM_FORMAT;
	for (i = 0; i <= CAM_PEERS; ++i) {
		box = peers[i];
		if (!box) {
			if (!monitor && slot == CAM_PEERS && i < CAM_PEERS)
				slot = i;
			continue;
		}
		if (box->file == file || !strcmp(box->name, name) ||
		    (!monitor && i < CAM_PEERS && box->tgid == task_tgid(current)))
			return CAM_DUPLICATE;
	}
	if (!monitor && slot == CAM_PEERS)
		return CAM_NO_SLOT;
	box = kvzalloc(sizeof(*box), GFP_KERNEL);
	if (!box)
		return -ENOMEM;
	box->file = file;
	box->tgid = get_pid(task_tgid(current));
	box->tid = task_pid_nr(current);
	box->pid = task_tgid_nr(current);
	strscpy(box->name, name, sizeof(box->name));
	peers[slot] = box;
	if (monitor) {
		memset(&session, 0, sizeof(session));
		WRITE_ONCE(subscribed, true);
	}
	return 0;
}

static void advance_front(struct cam_mailbox *box)
{
	box->front = (box->front + 1) % CAM_FRAMES;
	++box->ticket;
}

static void enqueue(struct cam_mailbox *box, const char *data)
{
	unsigned int next = (box->rear + 1) % CAM_FRAMES;

	if (next == box->front)
		advance_front(box);
	strscpy(box->frames[box->rear], data, CAM_FRAME_SIZE);
	box->rear = next;
}

/* snd|recipient|sender|body becomes sender|body. Preserve pipes in body.
 * Allow native send-only clients, without impersonating a registered peer
 * or either of the kernel-generated sender labels.
 */
static int send_frame(struct file *file, char *to)
{
	struct cam_mailbox *box, *dst = NULL;
	unsigned int i;
	char *data, *sep;

	data = strchr(to, '|');
	if (!data || data == to || data - to >= CAM_NAME)
		return CAM_FORMAT;
	*data++ = '\0';
	sep = strchr(data, '|');
	if (!sep || sep == data || sep - data >= CAM_NAME)
		return CAM_FORMAT;
	*sep = '\0';
	if (!valid_label(to) || !valid_label(data))
		return CAM_FORMAT;
	if (!strcmp(to, CAM_SESSION) || !strcmp(data, CAM_SESSION) ||
	    !strcmp(data, CAM_EXIT) ||
	    (peers[CAM_PEERS] && peers[CAM_PEERS]->file == file))
		return CAM_DENIED;
	for (i = 0; i < CAM_PEERS; ++i) {
		box = peers[i];
		if (!box)
			continue;
		if (box->file == file && box->tgid != task_tgid(current))
			return CAM_DENIED;
		if (!strcmp(box->name, data) && box->tgid != task_tgid(current))
			return CAM_DENIED;
		if (!strcmp(box->name, to))
			dst = box;
	}
	if (!dst)
		return CAM_NO_READER;
	*sep = '|';
	enqueue(dst, data);
	return 0;
}

static ssize_t cam_ipc_write(struct file *file, const char __user *src,
			     size_t count, loff_t *pos)
{
	char *buf;
	size_t n;
	int ret;

	if (!cam_ipc_allowed())
		return CAM_DENIED;
	if (count <= 4 || count > CAM_FRAME_SIZE)
		return CAM_SIZE;
	buf = memdup_user_nul(src, count);
	if (IS_ERR(buf))
		return PTR_ERR(buf);

	/* A fixed-width vendor buffer may be zero-padded. */
	n = strnlen(buf, count);
	if (n <= 4 || (n < count && memchr_inv(buf + n, 0, count - n))) {
		ret = CAM_FORMAT;
		goto out;
	}
	mutex_lock(&peers_lock);
	if (!strncmp(buf, "reg|", 4))
		ret = register_reader(file, buf + 4);
	else if (!strncmp(buf, "snd|", 4))
		ret = send_frame(file, buf + 4);
	else
		ret = CAM_UNSUPPORTED;
	mutex_unlock(&peers_lock);
	if (!ret)
		wake_up_interruptible(&peers_wait);
out:
	kfree(buf);
	return ret ? ret : (ssize_t)count;
}

static ssize_t cam_ipc_read(struct file *file, char __user *dst, size_t count,
			    loff_t *pos)
{
	struct cam_mailbox *box;
	char *frame, *tmp;
	ssize_t n;
	u64 ticket;
	bool wake = false;

	if (!cam_ipc_allowed())
		return CAM_DENIED;
	if (!count)
		return 0;
	mutex_lock(&peers_lock);
	box = find_peer(file);
	if (!box || box->reading || box->rear == box->front) {
		n = CAM_EMPTY;
		goto out;
	}
	frame = box->frames[box->front];
	n = strnlen(frame, CAM_FRAME_SIZE - 1);
	if (count < n) {
		n = -EMSGSIZE;
		goto out;
	}
	tmp = kmemdup(frame, n + 1, GFP_KERNEL);
	if (!tmp) {
		n = -ENOMEM;
		goto out;
	}
	ticket = box->ticket;
	box->reading = true;
	mutex_unlock(&peers_lock);

	/* A page fault must not hold up a CRM notifier or lose a message.
	 * The read holds a file reference until return. Check the ticket in
	 * case writers wrapped the ring while the user copy was in progress.
	 */
	if (copy_to_user(dst, tmp, min_t(size_t, count, n + 1)))
		n = -EFAULT;
	kfree(tmp);
	mutex_lock(&peers_lock);
	if (n >= 0 && box->ticket == ticket)
		advance_front(box);
	box->reading = false;
	wake = box->front != box->rear;
out:
	mutex_unlock(&peers_lock);
	if (wake)
		wake_up_interruptible(&peers_wait);
	return n;
}

static __poll_t cam_ipc_poll(struct file *file, poll_table *wait)
{
	struct cam_mailbox *box;
	__poll_t mask = 0;

	if (!cam_ipc_allowed())
		return EPOLLERR;
	poll_wait(file, &peers_wait, wait);
	mutex_lock(&peers_lock);
	box = find_peer(file);
	if (box && !box->reading && box->front != box->rear)
		mask = EPOLLIN | EPOLLRDNORM;
	mutex_unlock(&peers_lock);
	return mask;
}

/* Check only the referenced registrant, never a PID supplied by userspace.
 * Final fput can run outside its task. A normal close or a single thread
 * exiting with a live thread group is not a process death.
 */
static bool owner_exited(struct cam_mailbox *box)
{
	struct task_struct *task;
	bool exited;

	rcu_read_lock();
	task = pid_task(box->tgid, PIDTYPE_TGID);
	exited = !task || !atomic_read(&task->signal->live);
	rcu_read_unlock();
	return exited;
}

static void report_exit(struct cam_mailbox *box)
{
	unsigned int i;
	char msg[256];

	snprintf(msg, sizeof(msg),
		 CAM_EXIT "|{\"id\":5,\"what\":1015,\"time\":%llu,\"replay\":0,"
		 "\"data\":{\"tid\":%d,\"pid\":%d,\"name\":\"%s\"}}",
		 (unsigned long long)ktime_get_ns(), box->tid, box->pid, box->name);
	for (i = 0; i < CAM_PEERS; ++i)
		if (peers[i])
			enqueue(peers[i], msg);
}

static int cam_ipc_release(struct inode *inode, struct file *file)
{
	struct cam_mailbox *box = NULL;
	unsigned int i;
	bool wake = false;

	mutex_lock(&peers_lock);
	for (i = 0; i <= CAM_PEERS; ++i) {
		if (peers[i] && peers[i]->file == file) {
			box = peers[i];
			peers[i] = NULL;
			if (i == CAM_PEERS) {
				WRITE_ONCE(subscribed, false);
				memset(&session, 0, sizeof(session));
			} else if (owner_exited(box)) {
				report_exit(box);
				wake = true;
			}
			break;
		}
	}
	mutex_unlock(&peers_lock);
	if (box) {
		put_pid(box->tgid);
		kvfree(box);
	}
	if (wake)
		wake_up_interruptible(&peers_wait);
	return 0;
}

static bool post_session(struct cam_mailbox *box, const char *event, bool heartbeat)
{
	unsigned int next = (box->rear + 1) % CAM_FRAMES;
	char msg[128];

	++session.seq;
	/* Reserve room for end. Oldest entries may be evicted at a new
	 * boundary. Sequence numbers and cumulative drops expose gaps.
	 */
	if (heartbeat && (next == box->front || (next + 1) % CAM_FRAMES == box->front)) {
		++session.dropped;
		return false;
	}
	if (next == box->front)
		++session.dropped;
	snprintf(msg, sizeof(msg),
		 CAM_SESSION "|{\"event\":\"%s\",\"seq\":%llu,\"dropped\":%llu}",
		 event, (unsigned long long)session.seq,
		 (unsigned long long)session.dropped);
	enqueue(box, msg);
	return true;
}

/* One CRM opener. Match only the opaque identity, never dereference or
 * pin it. A subscription made during capture starts at the next frame.
 */
static int cam_ipc_event(struct notifier_block *nb, unsigned long action, void *data)
{
	struct cam_mailbox *box;
	bool wake = false;
	u64 now;

	if (!READ_ONCE(subscribed) || !data ||
	    (action != NEZHA_CAM_FRAME && action != NEZHA_CAM_CLOSE))
		return NOTIFY_DONE;
	mutex_lock(&peers_lock);
	box = peers[CAM_PEERS];
	if (!box)
		goto out;
	if (action == NEZHA_CAM_CLOSE) {
		if (session.source != data)
			goto out;
		session.source = NULL;
		wake = post_session(box, "end", false);
	} else {
		now = ktime_get_ns();
		if (session.source != data) {
			if (session.source) {
				/* Unexpected replacement without the previous close. */
				++session.seq;
				++session.dropped;
			}
			session.source = data;
			session.last_ns = now;
			wake = post_session(box, "start", false);
		} else if (now - session.last_ns >= NSEC_PER_SEC) {
			session.last_ns = now;
			wake = post_session(box, "heartbeat", true);
		}
	}
out:
	mutex_unlock(&peers_lock);
	if (wake)
		wake_up_interruptible(&peers_wait);
	return NOTIFY_OK;
}

static struct notifier_block cam_ipc_nb = {
	.notifier_call = cam_ipc_event,
};

static const struct file_operations cam_ipc_fops = {
	.owner = THIS_MODULE,
	.open = cam_ipc_open,
	.poll = cam_ipc_poll,
	.read = cam_ipc_read,
	.write = cam_ipc_write,
	.release = cam_ipc_release,
};

static struct miscdevice cam_ipc_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "cam_msger",
	.fops = &cam_ipc_fops,
};

static int __init cam_ipc_init(void)
{
	int ret;

	ret = nezha_cam_register(&cam_ipc_nb);
	if (ret)
		return ret;
	ret = misc_register(&cam_ipc_device);
	if (ret)
		nezha_cam_unregister(&cam_ipc_nb);
	return ret;
}

static void __exit cam_ipc_exit(void)
{
	misc_deregister(&cam_ipc_device);
	nezha_cam_unregister(&cam_ipc_nb);
}
module_init(cam_ipc_init);
module_exit(cam_ipc_exit);

MODULE_DESCRIPTION("Xiaomi Nezha camera message transport");
MODULE_LICENSE("GPL v2");

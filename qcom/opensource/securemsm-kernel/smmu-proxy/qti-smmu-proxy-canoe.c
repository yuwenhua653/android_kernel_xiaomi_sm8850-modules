// SPDX-License-Identifier: GPL-2.0-only
/* Canoe primary VM transport for the Qualcomm trusted camera protocol. */
#include <linux/compat.h>
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include <linux/firmware/qcom/camera-dmabuf.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/gunyah_msgq.h>
#include <linux/miscdevice.h>
#include <linux/of.h>
#include <linux/pm_wakeup.h>
#include <linux/workqueue.h>
#include "qti-smmu-proxy-common.h"

/* Both Canoe trusted VM DTs declare this queue label and maximum payload. */
#define CAMERA_MSGQ_LABEL	0x10a
#define CAMERA_MSGQ_SIZE	240

static DEFINE_MUTEX(sender_lock);
static struct device *sender;
static struct gunyah_msgq_pair queue;
static u32 pending_reply;
static u16 trusted_vmid, oem_vmid;
static struct workqueue_struct *reclaim_wq;
static atomic_t reclaim_pending = ATOMIC_INIT(0);

static int camera_vmid(const char *name, u16 *vmid)
{
	struct device_node *np;
	const char *fw;
	u32 id;

	for_each_compatible_node(np, NULL, "qcom,gh-secure-vm-loader") {
		if (!of_device_is_available(np) ||
		    of_property_read_string(np, "qcom,firmware-name", &fw) || strcmp(fw, name))
			continue;
		if (of_property_read_u32(np, "qcom,vmid", &id) || !id || id >= 64 ||
		    id == QCOM_SCM_VMID_HLOS) {
			of_node_put(np);
			return -EINVAL;
		}
		*vmid = id;
		of_node_put(np);
		return 0;
	}
	return -ENOENT;
}

static int camera_check_reply(const struct smmu_proxy_resp_hdr *hdr, size_t len,
			      u32 expected, size_t expected_len)
{
	if (len < sizeof(*hdr) || hdr->msg_size != len)
		return -EBADMSG;
	if (hdr->msg_type == SMMU_PROXY_ERR_RESP)
		return len == sizeof(*hdr) && hdr->ret ? -EREMOTEIO : -EBADMSG;
	if (hdr->msg_type != expected || len != expected_len)
		return -EBADMSG;
	return hdr->ret ? -EREMOTEIO : 0;
}

static size_t camera_reply_size(u32 type)
{
	return type == SMMU_PROXY_MAP_RESP ? sizeof(struct smmu_proxy_map_resp) :
					    sizeof(struct smmu_proxy_resp_hdr);
}

static int camera_receive(void *buf, u32 expected, size_t *received)
{
	unsigned long end = jiffies + msecs_to_jiffies(350);
	enum gunyah_error err;
	bool ready;

	do {
		err = gunyah_hypercall_msgq_recv(queue.rx, buf, CAMERA_MSGQ_SIZE, received, &ready);
		if (err == GUNYAH_ERROR_OK)
			return camera_check_reply(buf, *received, expected, camera_reply_size(expected));
		if (err != GUNYAH_ERROR_MSGQUEUE_EMPTY && err != GUNYAH_ERROR_RETRY)
			return gunyah_error_remap(err);
		usleep_range(1000, 2000);
	} while (time_before(jiffies, end));
	return -ETIMEDOUT;
}

/* One outstanding request per queue. There is no transaction ID in the ABI.
 * Drain a late reply before sending another request on the same capabilities.
 */
static int camera_exchange(void *req, size_t len, u32 expected, void *resp, bool *sent)
{
	u8 buf[CAMERA_MSGQ_SIZE] __aligned(8);
	struct gunyah_msgq_pair fresh;
	enum gunyah_error err;
	size_t size = 0;
	bool ready;
	int ret;

	lockdep_assert_held(&sender_lock);
	*sent = false;
	if (!sender)
		return -ENODEV;
	pm_stay_awake(sender);
	ret = gunyah_rm_get_msgq_pair(trusted_vmid, CAMERA_MSGQ_LABEL, &fresh);
	if (ret)
		goto out;
	if (queue.tx != fresh.tx || queue.rx != fresh.rx)
		pending_reply = 0;
	queue = fresh;
	if (pending_reply) {
		ret = camera_receive(buf, pending_reply, &size);
		if (ret && ret != -EREMOTEIO)
			goto out;
		pending_reply = 0;
	}
	err = gunyah_hypercall_msgq_send(queue.tx, len, req, GUNYAH_HYPERCALL_MSGQ_TX_FLAGS_PUSH,
					 &ready);
	if (err != GUNYAH_ERROR_OK) {
		ret = err == GUNYAH_ERROR_MSGQUEUE_FULL ? -EAGAIN : gunyah_error_remap(err);
		goto out;
	}
	*sent = true;
	pending_reply = expected;
	ret = camera_receive(buf, expected, &size);
	if (!ret || ret == -EREMOTEIO)
		pending_reply = 0;
	if (!ret && resp)
		memcpy(resp, buf, size);
out:
	pm_relax(sender);
	return ret;
}

int smmu_proxy_switch_sid(struct device *dev, u32 op)
{
	struct smmu_proxy_switch_sid_req req = {
		.hdr = { SMMU_PROXY_SWITCH_SID, sizeof(req) },
		.switch_dir = op,
	};
	bool sent;
	int ret;

	if (!dev || op > SMMU_PROXY_SWITCH_OP_RELEASE_SID ||
	    of_property_read_u32(dev->of_node, "qti,smmu-proxy-cb-id", &req.cb_id) ||
	    req.cb_id > QTI_SMMU_PROXY_ROTATOR_CB)
		return -EINVAL;
	mutex_lock(&sender_lock);
	ret = camera_exchange(&req, sizeof(req), SMMU_PROXY_SWITCH_SID_RESP, NULL, &sent);
	mutex_unlock(&sender_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(smmu_proxy_switch_sid);

struct camera_buffer {
	struct page *pages;
	size_t len;
	struct gunyah_rm_mem_acl_entry acl[2];
	unsigned int count;
	u64 owners;
	u32 handle;
	bool parcel, unknown_handle, remote_map;
	struct delayed_work reclaim;
};

static int camera_reclaim(struct camera_buffer *b)
{
	struct qcom_scm_vmperm host = { .vmid = QCOM_SCM_VMID_HLOS, .perm = QCOM_SCM_PERM_RWX };
	struct smmu_proxy_unmap_req req = {
		.hdr = { SMMU_PROXY_UNMAP, sizeof(req) }, .hdl = b->handle,
	};
	bool sent;
	int ret;

	lockdep_assert_held(&sender_lock);
	if (b->unknown_handle)
		return -EIO;
	if (b->remote_map &&
	    !camera_exchange(&req, sizeof(req), SMMU_PROXY_UNMAP_RESP, NULL, &sent))
		b->remote_map = false;
	if (b->parcel) {
		/* RM can reject reclaim while the receiver still owns a mapping.
		 * A confirmed reclaim also covers a lost or late UNMAP reply.
		 */
		ret = gunyah_rm_reclaim_range(b->handle);
		if (ret)
			return ret;
		b->parcel = false;
		b->remote_map = false;
	}
	if (b->owners != BIT_ULL(QCOM_SCM_VMID_HLOS))
		return qcom_scm_assign_mem(page_to_phys(b->pages), b->len, &b->owners, &host, 1);
	return 0;
}

static int camera_lend(struct camera_buffer *b)
{
	struct qcom_scm_vmperm guests[2];
	unsigned int i;
	int ret;

	if (b->unknown_handle)
		return -EIO;
	if (b->parcel)
		return 0;
	if (b->owners != BIT_ULL(QCOM_SCM_VMID_HLOS)) {
		ret = camera_reclaim(b);
		if (ret)
			return ret;
	}
	for (i = 0; i < b->count; i++) {
		guests[i].vmid = le16_to_cpu(b->acl[i].vmid);
		guests[i].perm = QCOM_SCM_PERM_RW;
	}
	ret = qcom_scm_assign_mem(page_to_phys(b->pages), b->len, &b->owners, guests, b->count);
	if (ret)
		return ret;
	ret = gunyah_rm_lend_range(page_to_phys(b->pages), b->len, b->acl, b->count,
				   &b->handle, &b->unknown_handle);
	if (ret) {
		if (!b->unknown_handle)
			camera_reclaim(b);
		return ret;
	}
	b->parcel = true;
	return 0;
}

static int camera_check_iova(u64 iova, u64 mapped, size_t len)
{
	if (!iova || !IS_ALIGNED(iova, PAGE_SIZE) || mapped != len ||
	    !mapped || mapped > UINT_MAX || iova + mapped - 1 < iova)
		return -ERANGE;
	return 0;
}

static struct sg_table *camera_map(struct dma_buf_attachment *a, enum dma_data_direction dir)
{
	struct camera_buffer *b = a->dmabuf->priv;
	u8 wire[sizeof(struct smmu_proxy_map_req) + sizeof(b->acl)] __aligned(8) = {};
	struct smmu_proxy_map_req *req = (void *)wire;
	struct smmu_proxy_map_resp resp;
	struct sg_table *sgt;
	bool sent;
	int ret;

	if (!(a->dma_map_attrs & DMA_ATTR_QTI_SMMU_PROXY_MAP) || dir == DMA_NONE ||
	    of_property_read_u32(a->dev->of_node, "qti,smmu-proxy-cb-id", &req->cb_id) ||
	    req->cb_id > QTI_SMMU_PROXY_ROTATOR_CB)
		return ERR_PTR(-EACCES);
	sgt = kzalloc(sizeof(*sgt), GFP_KERNEL);
	if (!sgt)
		return ERR_PTR(-ENOMEM);
	ret = sg_alloc_table(sgt, 1, GFP_KERNEL);
	if (ret)
		goto free_sgt;
	mutex_lock(&sender_lock);
	ret = sender ? camera_lend(b) : -ENODEV;
	if (!ret) {
		req->hdr.msg_type = SMMU_PROXY_MAP;
		req->hdr.msg_size = sizeof(*req) + b->count * sizeof(*b->acl);
		req->hdl = b->handle;
		req->acl_desc.n_acl_entries = cpu_to_le32(b->count);
		memcpy(req->acl_desc.acl_entries, b->acl, b->count * sizeof(*b->acl));
		ret = camera_exchange(req, req->hdr.msg_size, SMMU_PROXY_MAP_RESP, &resp, &sent);
		if (sent && ret != -EREMOTEIO)
			b->remote_map = true;
		if (!ret)
			ret = camera_check_iova(resp.iova, resp.mapping_len, b->len);
	}
	mutex_unlock(&sender_lock);
	if (ret) {
		sg_free_table(sgt);
		goto free_sgt;
	}
	sg_set_page(sgt->sgl, b->pages, b->len, 0);
	sg_dma_address(sgt->sgl) = resp.iova;
	sg_dma_len(sgt->sgl) = resp.mapping_len;
	return sgt;
free_sgt:
	kfree(sgt);
	return ERR_PTR(ret);
}

static void camera_unmap(struct dma_buf_attachment *a, struct sg_table *sgt,
			 enum dma_data_direction dir)
{
	/* The trusted VM caches mappings by parcel and context bank until UNMAP. */
	sg_free_table(sgt);
	kfree(sgt);
}

static void camera_free_buffer(struct camera_buffer *b)
{
	qcom_camera_free_pages(b->pages, b->len);
	kfree(b);
}

static void camera_retry_reclaim(struct work_struct *work)
{
	struct camera_buffer *b = container_of(to_delayed_work(work), struct camera_buffer, reclaim);
	int ret;

	mutex_lock(&sender_lock);
	ret = camera_reclaim(b);
	mutex_unlock(&sender_lock);
	if (ret) {
		queue_delayed_work(reclaim_wq, &b->reclaim, 5 * HZ);
		return;
	}
	camera_free_buffer(b);
	atomic_dec(&reclaim_pending);
	module_put(THIS_MODULE);
}

static void camera_release(struct dma_buf *buf)
{
	struct camera_buffer *b = buf->priv;
	int ret;

	mutex_lock(&sender_lock);
	ret = camera_reclaim(b);
	if (ret)
		atomic_inc(&reclaim_pending);
	mutex_unlock(&sender_lock);
	if (!ret) {
		camera_free_buffer(b);
		return;
	}
	pr_err_ratelimited("camera: retaining %zu bytes after parcel reclaim error %d\n", b->len, ret);
	/* A malformed LEND reply supplied no usable handle. Keep these pages out
	 * of the allocator for the rest of this boot.
	 */
	__module_get(THIS_MODULE);
	if (!b->unknown_handle)
		queue_delayed_work(reclaim_wq, &b->reclaim, HZ);
}

static int camera_deny_cpu(struct dma_buf *buf, enum dma_data_direction dir)
{
	return -EACCES;
}

static const struct dma_buf_ops camera_buf_ops = {
	.map_dma_buf = camera_map,
	.unmap_dma_buf = camera_unmap,
	.release = camera_release,
	.begin_cpu_access = camera_deny_cpu,
	.end_cpu_access = camera_deny_cpu,
};

bool qcom_camera_can_proxy(struct dma_buf *buf)
{
	return buf && buf->ops == &camera_buf_ops;
}
EXPORT_SYMBOL_GPL(qcom_camera_can_proxy);

struct dma_buf *qcom_camera_alloc_protected(size_t len)
{
	DEFINE_DMA_BUF_EXPORT_INFO(info);
	struct csf_version ver;
	struct camera_buffer *b;
	struct dma_buf *buf;
	int ret;

	if (!len || !IS_ALIGNED(len, SMMU_PROXY_MEM_ALIGNMENT) || len > UINT_MAX)
		return ERR_PTR(-EINVAL);
	ret = smmu_proxy_get_csf_version(&ver);
	if (ret)
		return ERR_PTR(ret < 0 ? ret : -EREMOTEIO);
	if (ver.arch_ver != 2 || ver.max_ver != 5 || ver.min_ver > 1)
		return ERR_PTR(-EOPNOTSUPP);
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return ERR_PTR(-ENOMEM);
	mutex_lock(&sender_lock);
	ret = !sender ? -ENODEV : 0;
	if (!ret && ver.min_ver && !oem_vmid)
		ret = -ENODEV;
	if (!ret && atomic_read(&reclaim_pending))
		ret = -EBUSY;
	b->acl[0].vmid = cpu_to_le16(trusted_vmid);
	b->acl[1].vmid = cpu_to_le16(oem_vmid);
	mutex_unlock(&sender_lock);
	if (ret)
		goto free;
	b->count = 1 + ver.min_ver;
	b->acl[0].perms = b->acl[1].perms = GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W;
	b->owners = BIT_ULL(QCOM_SCM_VMID_HLOS);
	b->len = len;
	b->pages = qcom_camera_alloc_pages(len);
	if (!b->pages) {
		ret = -ENOMEM;
		goto free;
	}
	INIT_DELAYED_WORK(&b->reclaim, camera_retry_reclaim);
	info.ops = &camera_buf_ops;
	info.size = len;
	info.flags = O_RDWR;
	info.priv = b;
	buf = dma_buf_export(&info);
	if (IS_ERR(buf))
		camera_free_buffer(b);
	return buf;
free:
	kfree(b);
	return ERR_PTR(ret);
}
EXPORT_SYMBOL_GPL(qcom_camera_alloc_protected);

static long proxy_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct csf_version v = {};
	int ret;

	if (cmd != QTI_SMMU_PROXY_GET_VERSION_IOCTL)
		return -ENOTTY;
	ret = smmu_proxy_get_csf_version(&v);
	if (ret)
		return ret < 0 ? ret : -EREMOTEIO;
	return copy_to_user((void __user *)arg, &v, sizeof(v)) ? -EFAULT : 0;
}

static const struct file_operations proxy_fops = {
	.owner = THIS_MODULE, .unlocked_ioctl = proxy_ioctl, .compat_ioctl = compat_ptr_ioctl,
};
static struct miscdevice proxy_misc = {
	.minor = MISC_DYNAMIC_MINOR, .name = "qti-smmu-proxy", .fops = &proxy_fops,
};

static int proxy_probe(struct platform_device *pdev)
{
	u16 tvm, oem = 0;
	int ret;

	ret = camera_vmid("trustedvm", &tvm);
	if (ret)
		return ret;
	ret = camera_vmid("oemvm", &oem);
	if ((ret && ret != -ENOENT) || tvm == oem)
		return -EINVAL;
	ret = device_init_wakeup(&pdev->dev, true);
	if (ret)
		return ret;
	mutex_lock(&sender_lock);
	if (sender) {
		ret = -EBUSY;
	} else {
		proxy_misc.parent = &pdev->dev;
		ret = misc_register(&proxy_misc);
		if (!ret) {
			sender = &pdev->dev;
			trusted_vmid = tvm;
			oem_vmid = oem;
		}
	}
	mutex_unlock(&sender_lock);
	if (ret)
		device_init_wakeup(&pdev->dev, false);
	return ret;
}

static void proxy_remove(struct platform_device *pdev)
{
	misc_deregister(&proxy_misc);
	mutex_lock(&sender_lock);
	sender = NULL;
	mutex_unlock(&sender_lock);
	device_init_wakeup(&pdev->dev, false);
}

static const struct of_device_id proxy_match[] = {
	{ .compatible = "smmu-proxy-sender" }, {}
};
MODULE_DEVICE_TABLE(of, proxy_match);

static struct platform_driver proxy_driver = {
	.probe = proxy_probe, .remove = proxy_remove,
	.driver = { .name = "qti-smmu-proxy", .of_match_table = proxy_match },
};

static int __init camera_proxy_init(void)
{
	int ret;

	reclaim_wq = alloc_workqueue("camera-parcel-reclaim", WQ_MEM_RECLAIM | WQ_UNBOUND, 0);
	if (!reclaim_wq)
		return -ENOMEM;
	ret = platform_driver_register(&proxy_driver);
	if (ret)
		destroy_workqueue(reclaim_wq);
	return ret;
}
module_init(camera_proxy_init);

static void __exit camera_proxy_exit(void)
{
	platform_driver_unregister(&proxy_driver);
	destroy_workqueue(reclaim_wq);
}
module_exit(camera_proxy_exit);

MODULE_DESCRIPTION("Canoe primary VM trusted camera DMA-BUF and SID proxy");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("DMA_BUF");

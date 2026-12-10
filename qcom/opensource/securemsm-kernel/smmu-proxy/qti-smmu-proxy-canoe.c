// SPDX-License-Identifier: GPL-2.0-only
/* Canoe primary VM transport for the Qualcomm trusted camera protocol. */
#include <linux/compat.h>
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include "canoe-membuf.h"
#include <linux/firmware/qcom/camera-dmabuf.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/gunyah_msgq.h>
#include <linux/miscdevice.h>
#include <linux/of.h>
#include <linux/iommu.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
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
	struct dma_buf *backing;
	bool peripheral;
	bool granted;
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
	if (b->owners != BIT_ULL(QCOM_SCM_VMID_HLOS)) {
		ret = qcom_scm_assign_mem(page_to_phys(b->pages), b->len, &b->owners, &host, 1);
		if (ret)
			return ret;
		qcom_camera_backing_returned(b->backing);
	}
	b->granted = false;
	return 0;
}

static int camera_lend(struct camera_buffer *b)
{
	struct qcom_scm_vmperm guests[2];
	unsigned int i;
	int ret;

	if (b->unknown_handle)
		return -EIO;
	if (b->parcel || (b->peripheral && b->granted))
		return 0;
	if (b->owners != BIT_ULL(QCOM_SCM_VMID_HLOS)) {
		ret = camera_reclaim(b);
		if (ret)
			return ret;
	}
	for (i = 0; i < b->count; i++) {
		guests[i].vmid = le16_to_cpu(b->acl[i].vmid);
		guests[i].perm = b->acl[i].perms;
	}
	ret = qcom_scm_assign_mem(page_to_phys(b->pages), b->len, &b->owners, guests, b->count);
	if (ret)
		return ret;
	if (b->peripheral) {
		b->granted = true;
		return 0;
	}
	ret = gunyah_rm_lend_range(page_to_phys(b->pages), b->len, b->acl, b->count,
				   &b->handle, &b->unknown_handle);
	if (ret) {
		if (!b->unknown_handle)
			camera_reclaim(b);
		return ret;
	}
	b->parcel = true;
	b->granted = true;
	return 0;
}

static int camera_check_iova(u64 iova, u64 mapped, size_t len)
{
	if (!iova || !IS_ALIGNED(iova, PAGE_SIZE) || mapped != len ||
	    !mapped || mapped > UINT_MAX || iova + mapped - 1 < iova)
		return -ERANGE;
	return 0;
}

/* Only the P11U CVP non-pixel CB has this firmware ownership domain. */
static bool camera_preview_buffer(const struct camera_buffer *b)
{
	return b->peripheral && b->count && b->count <= ARRAY_SIZE(b->acl) &&
		le16_to_cpu(b->acl[b->count - 1].vmid) == CANOE_VMID_CP_CAMERA_PREVIEW &&
		b->acl[b->count - 1].perms == GUNYAH_RM_ACL_R;
}

static u32 camera_eva_cb_vmid(struct device *dev)
{
	u32 vmid;

	if (dev_is_platform(dev) &&
		of_device_is_compatible(dev->of_node, "qcom,msm-cvp,context-bank") &&
		!of_property_read_u32(dev->of_node, "qcom,iommu-vmid", &vmid) &&
		(vmid == CANOE_VMID_CP_NON_PIXEL || vmid == CANOE_VMID_CP_PIXEL))
		return vmid;
	return 0;
}

static struct sg_table *camera_map(struct dma_buf_attachment *a, enum dma_data_direction dir)
{
	struct camera_buffer *b = a->dmabuf->priv;
	u8 wire[sizeof(struct smmu_proxy_map_req) + sizeof(b->acl)] __aligned(8) = {};
	struct smmu_proxy_map_req *req = (void *)wire;
	struct smmu_proxy_map_resp resp;
	struct sg_table *sgt;
	u32 eva_vmid = camera_eva_cb_vmid(a->dev);
	bool eva = eva_vmid != 0;
	bool sent;
	int ret;

	if (dir == DMA_NONE)
		return ERR_PTR(-EINVAL);
	if (eva) {
		struct iommu_domain *domain = iommu_get_domain_for_dev(a->dev);

		/* A platform CB with page-aligned CMA uses the IOMMU SG path.
		 * Refuse to map if an entire IOMMU granule is not owned by EVA.
		 */
		if (!b->peripheral || b->count != 1 ||
		    le16_to_cpu(b->acl[0].vmid) != eva_vmid ||
		    b->acl[0].perms != (GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W) ||
		    !domain || !iommu_is_dma_domain(domain) || !domain->pgsize_bitmap ||
		    !IS_ALIGNED(page_to_phys(b->pages) | b->len,
				1UL << __ffs(domain->pgsize_bitmap)) ||
		    a->dma_map_attrs & DMA_ATTR_QTI_SMMU_PROXY_MAP)
			return ERR_PTR(-EACCES);
	} else if (of_property_read_u32(a->dev->of_node, "qti,smmu-proxy-cb-id", &req->cb_id) ||
		   req->cb_id > QTI_SMMU_PROXY_ROTATOR_CB) {
		return ERR_PTR(-EACCES);
	} else if (b->peripheral && camera_preview_buffer(b) &&
		   req->cb_id == QTI_SMMU_PROXY_DISPLAY_CB &&
		   of_device_is_compatible(a->dev->of_node, "qcom,sde-kms")) {
		/* SDE has already switched the SID to the preview read-only domain. */
		if (a->dma_map_attrs & DMA_ATTR_QTI_SMMU_PROXY_MAP)
			return ERR_PTR(-EACCES);
	} else if (b->peripheral) {
		if (camera_preview_buffer(b) && b->count == 1)
			return ERR_PTR(-EACCES);
		if (a->dma_map_attrs & DMA_ATTR_QTI_SMMU_PROXY_MAP ||
		    !of_device_is_compatible(a->dev->of_node, "qcom,msm-cam-smmu-cb") ||
		    !of_property_read_bool(a->dev->of_node, "qcom,secure-cb") || req->cb_id)
			return ERR_PTR(-EACCES);
	} else if (!(a->dma_map_attrs & DMA_ATTR_QTI_SMMU_PROXY_MAP)) {
		return ERR_PTR(-EACCES);
	}
	sgt = kzalloc(sizeof(*sgt), GFP_KERNEL);
	if (!sgt)
		return ERR_PTR(-ENOMEM);
	ret = sg_alloc_table(sgt, 1, GFP_KERNEL);
	if (ret)
		goto free_sgt;
	mutex_lock(&sender_lock);
	ret = sender ? camera_lend(b) : -ENODEV;
	if (!ret && eva) {
		sg_set_page(sgt->sgl, b->pages, b->len, 0);
		ret = dma_map_sgtable(a->dev, sgt, dir, DMA_ATTR_SKIP_CPU_SYNC);
	} else if (!ret && b->peripheral) {
		/* The legacy secure CB returns the stage-2 physical extent. */
		resp.iova = page_to_phys(b->pages);
		resp.mapping_len = b->len;
	} else if (!ret) {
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
	if (eva)
		return sgt;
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
	/* The trusted VM caches its mappings. The EVA bank is mapped locally. */
	if (camera_eva_cb_vmid(a->dev))
		dma_unmap_sgtable(a->dev, sgt, dir, DMA_ATTR_SKIP_CPU_SYNC);
	sg_free_table(sgt);
	kfree(sgt);
}

static void camera_free_buffer(struct camera_buffer *b)
{
	dma_buf_put(b->backing);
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

struct camera_loan {
	enum qcom_camera_region region;
	u16 vmids[2];
	unsigned int count;
	u32 handle;
};

static bool camera_owns(struct dma_buf *buf)
{
	return buf && buf->ops == &camera_buf_ops;
}

static int camera_query(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	struct camera_buffer *b;

	if (!camera_owns(*secure))
		return -ENODATA;
	b = (*secure)->priv;
	return data && b->peripheral ? -EOPNOTSUPP : 0;
}

bool qcom_camera_is_protected(struct dma_buf *buf)
{
	return camera_owns(buf) ||
		!qcom_camera_heap_transaction(buf, QCOM_HEAP_QUERY, camera_query, NULL);
}
EXPORT_SYMBOL_GPL(qcom_camera_is_protected);

static int camera_eva_region(struct dma_buf *buf, enum qcom_camera_region *region)
{
	struct camera_buffer *b;

	if (!camera_owns(buf))
		return -EOPNOTSUPP;
	b = buf->priv;
	if (!b->peripheral) {
		*region = QCOM_CAM_TRUSTED;
		return 0;
	}
	if (b->count != 1 || b->acl[0].perms != (GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W))
		return -EACCES;
	switch (le16_to_cpu(b->acl[0].vmid)) {
	case CANOE_VMID_CP_NON_PIXEL:
		*region = QCOM_CAM_EVA;
		return 0;
	case CANOE_VMID_CP_PIXEL:
		*region = QCOM_CAM_EVA_PIXEL;
		return 0;
	default:
		return -EACCES;
	}
}

static int camera_eva_query(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	enum qcom_camera_region *region = data;

	if (*secure)
		return camera_eva_region(*secure, region);
	*region = QCOM_CAM_HOST;
	return 0;
}

int qcom_camera_eva_pin(struct dma_buf *buf, enum qcom_camera_region *region)
{
	if (!buf || !region)
		return -EINVAL;
	if (camera_owns(buf))
		return camera_eva_region(buf, region);
	/* The wrapper lock covers classification and the LEND/RECLAIM exclusion.
	 * Unknown exporters return EXDEV; they must not be guessed to be HLOS.
	 */
	return qcom_camera_heap_transaction(buf, QCOM_HEAP_PIN, camera_eva_query, region);
}
EXPORT_SYMBOL_GPL(qcom_camera_eva_pin);

void qcom_camera_eva_unpin(struct dma_buf *buf)
{
	if (!camera_owns(buf))
		WARN_ON(qcom_camera_heap_transaction(buf, QCOM_HEAP_UNPIN, NULL, NULL));
}
EXPORT_SYMBOL_GPL(qcom_camera_eva_unpin);

bool qcom_camera_can_proxy(struct dma_buf *buf)
{
	if (camera_owns(buf))
		return !((struct camera_buffer *)buf->priv)->peripheral;
	return !qcom_camera_heap_transaction(buf, QCOM_HEAP_QUERY, camera_query, &sender);
}
EXPORT_SYMBOL_GPL(qcom_camera_can_proxy);

static int camera_display_mode(struct dma_buf *buf)
{
	struct camera_buffer *b;

	if (!camera_owns(buf))
		return -EOPNOTSUPP;
	b = buf->priv;
	if (!b->peripheral)
		return QCOM_CAM_DISPLAY_TRUSTED;
	return camera_preview_buffer(b) ? QCOM_CAM_DISPLAY_PREVIEW : -EACCES;
}

static int camera_display_query(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	return camera_display_mode(*secure);
}

int qcom_camera_display_usage(struct dma_buf *buf)
{
	if (camera_owns(buf))
		return camera_display_mode(buf);
	return qcom_camera_heap_transaction(buf, QCOM_HEAP_QUERY, camera_display_query, NULL);
}
EXPORT_SYMBOL_GPL(qcom_camera_display_usage);

/* Static firmware domains use SCM. Only the two Gunyah VMs get an RM parcel. */
static int camera_set_acl(struct camera_buffer *b, const struct camera_loan *loan,
			  const struct csf_version *ver)
{
	unsigned int i;
	u16 ids[2];

	switch (loan->region) {
	case QCOM_CAM_TRUSTED:
		if (ver->arch_ver != 2 || ver->max_ver != 5 || ver->min_ver > 1)
			return -EOPNOTSUPP;
		ids[0] = trusted_vmid;
		ids[1] = oem_vmid;
		b->count = 1 + ver->min_ver;
		break;
	case QCOM_CAM_LEGACY:
	case QCOM_CAM_CDSP:
		ids[0] = CANOE_VMID_CP_CAMERA;
		ids[1] = CANOE_VMID_CP_CDSP;
		b->count = loan->region == QCOM_CAM_CDSP ? 2 : 1;
		b->peripheral = true;
		break;
	case QCOM_CAM_PREVIEW:
		if (loan->count != 1 && loan->count != 2)
			return -EINVAL;
		b->count = loan->count;
		ids[0] = b->count == 2 ? CANOE_VMID_CP_CAMERA : CANOE_VMID_CP_CAMERA_PREVIEW;
		ids[b->count - 1] = CANOE_VMID_CP_CAMERA_PREVIEW;
		b->peripheral = true;
		break;
	case QCOM_CAM_EVA:
	case QCOM_CAM_EVA_PIXEL:
		ids[0] = loan->region == QCOM_CAM_EVA ? CANOE_VMID_CP_NON_PIXEL : CANOE_VMID_CP_PIXEL;
		b->count = 1;
		b->peripheral = true;
		break;
	default:
		return -EINVAL;
	}
	/* A supplied userspace ACL must exactly match the firmware protocol. */
	if (loan->count && loan->count != b->count)
		return -EACCES;
	for (i = 0; i < b->count; i++) {
		if (!ids[i] || (loan->count && ids[i] != loan->vmids[i]))
			return -EACCES;
		b->acl[i].vmid = cpu_to_le16(ids[i]);
		b->acl[i].perms = ids[i] == CANOE_VMID_CP_CAMERA_PREVIEW ?
			GUNYAH_RM_ACL_R : GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W;
	}
	return 0;
}

static struct dma_buf *camera_new(size_t len, struct dma_buf *offered,
				  struct camera_loan *loan)
{
	DEFINE_DMA_BUF_EXPORT_INFO(info);
	struct csf_version ver = {};
	struct camera_buffer *b;
	struct dma_buf *buf;
	int ret;

	if (!len || len > UINT_MAX - (PAGE_SIZE - 1))
		return ERR_PTR(-EINVAL);
	len = PAGE_ALIGN(len);
	if (loan->region == QCOM_CAM_TRUSTED) {
		if (!IS_ALIGNED(len, SMMU_PROXY_MEM_ALIGNMENT))
			return ERR_PTR(-EINVAL);
		ret = smmu_proxy_get_csf_version(&ver);
		if (ret)
			return ERR_PTR(ret < 0 ? ret : -EREMOTEIO);
	}
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return ERR_PTR(-ENOMEM);
	mutex_lock(&sender_lock);
	ret = !sender ? -ENODEV : camera_set_acl(b, loan, &ver);
	if (!ret && atomic_read(&reclaim_pending))
		ret = -EBUSY;
	mutex_unlock(&sender_lock);
	if (ret)
		goto free;
	b->owners = BIT_ULL(QCOM_SCM_VMID_HLOS);
	b->len = len;
	b->handle = U32_MAX;
	b->backing = qcom_camera_cma_backing(offered, len, b->peripheral, &b->pages);
	if (IS_ERR(b->backing)) {
		ret = PTR_ERR(b->backing);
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

struct dma_buf *qcom_camera_alloc_protected(size_t len)
{
	struct camera_loan loan = { .region = QCOM_CAM_TRUSTED };

	return camera_new(len, NULL, &loan);
}
EXPORT_SYMBOL_GPL(qcom_camera_alloc_protected);

struct dma_buf *qcom_camera_alloc_legacy(size_t len, enum qcom_camera_region region)
{
	struct camera_loan loan = { .region = region };
	struct dma_buf *buf;
	int ret;

	if (region == QCOM_CAM_TRUSTED)
		return ERR_PTR(-EINVAL);
	buf = camera_new(len, NULL, &loan);
	if (IS_ERR(buf))
		return buf;
	mutex_lock(&sender_lock);
	ret = camera_lend(buf->priv);
	mutex_unlock(&sender_lock);
	if (ret) {
		dma_buf_put(buf);
		return ERR_PTR(ret);
	}
	return buf;
}
EXPORT_SYMBOL_GPL(qcom_camera_alloc_legacy);

static int camera_lend_external(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	struct camera_loan *loan = data;
	struct dma_buf *buf = camera_new((*backing)->size, *backing, loan);
	struct camera_buffer *b;
	int ret;

	if (IS_ERR(buf))
		return PTR_ERR(buf);
	b = buf->priv;
	mutex_lock(&sender_lock);
	ret = camera_lend(b);
	if (!ret || b->owners != BIT_ULL(QCOM_SCM_VMID_HLOS) || b->unknown_handle) {
		/* Both refs keep the range alive. An uncertain transfer seals the fd. */
		get_dma_buf(b->backing);
		dma_buf_put(*backing);
		*backing = b->backing;
		*secure = buf;
		loan->handle = b->handle;
	}
	mutex_unlock(&sender_lock);
	if (!*secure)
		dma_buf_put(buf);
	return ret;
}

int canoe_camera_lend_fd(struct dma_buf *buf, enum qcom_camera_region region,
			 const u16 *ids, unsigned int nr, u32 *handle)
{
	struct camera_loan loan = { .region = region, .count = nr };
	int ret;

	if (nr > ARRAY_SIZE(loan.vmids))
		return -EINVAL;
	if (nr)
		memcpy(loan.vmids, ids, nr * sizeof(*ids));
	ret = qcom_camera_heap_transaction(buf, QCOM_HEAP_LEND, camera_lend_external, &loan);
	if (!ret)
		*handle = loan.handle;
	return ret;
}

int qcom_camera_prepare_import(struct dma_buf *buf, bool proxy)
{
	u32 handle;
	int ret;

	if (!proxy)
		return qcom_camera_is_protected(buf) ? 0 : -EACCES;
	if (qcom_camera_can_proxy(buf))
		return 0;
	ret = canoe_camera_lend_fd(buf, QCOM_CAM_TRUSTED, NULL, 0, &handle);
	/* Two secure context banks may import the same fresh fd concurrently. */
	return ret == -EBUSY && qcom_camera_can_proxy(buf) ? 0 : ret;
}
EXPORT_SYMBOL_GPL(qcom_camera_prepare_import);

static int camera_return_external(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	struct camera_buffer *b;
	int ret;

	if (!camera_owns(*secure))
		return -ENODATA;
	b = (*secure)->priv;
	mutex_lock(&sender_lock);
	ret = camera_reclaim(b);
	mutex_unlock(&sender_lock);
	if (!ret) {
		dma_buf_put(*secure);
		*secure = NULL;
	}
	return ret;
}

int canoe_camera_return_fd(struct dma_buf *buf)
{
	return qcom_camera_heap_transaction(buf, QCOM_HEAP_RECLAIM, camera_return_external, NULL);
}

static int camera_get_handle(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	struct camera_buffer *b;

	if (!camera_owns(*secure))
		return -ENODATA;
	b = (*secure)->priv;
	if (!b->parcel)
		return -ENODATA;
	*(u32 *)data = b->handle;
	return 0;
}

int canoe_camera_fd_handle(struct dma_buf *buf, u32 *handle)
{
	return qcom_camera_heap_transaction(buf, QCOM_HEAP_QUERY, camera_get_handle, handle);
}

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
		ret = canoe_membuf_register(&pdev->dev, tvm, oem);
		if (!ret) {
			ret = misc_register(&proxy_misc);
			if (ret)
				canoe_membuf_unregister();
		}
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
	canoe_membuf_unregister();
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

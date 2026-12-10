// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2018-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.​
 */

#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/dma-direction.h>
#include <linux/iommu.h>
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
#include <linux/firmware/qcom/camera-dmabuf.h>
#else
#include <linux/msm_dma_iommu_mapping.h>
#include <soc/qcom/secure_buffer.h>
#include <linux/mem-buf.h>
#include <linux/qcom-dma-mapping.h>
#endif
#include <linux/slab.h>
#include <linux/types.h>
#include "msm_cvp_core.h"
#include "msm_cvp_debug.h"
#include "msm_cvp_resources.h"
#include "cvp_core_hfi.h"
#include "msm_cvp_dsp.h"
#include "msm_cvp_buf.h"


static struct sg_table* __cvp_dma_buf_map_attachment(struct dma_buf_attachment* attach, enum dma_data_direction direction)
{
#if (LINUX_VERSION_CODE < KERNEL_VERSION(6, 2, 0))
	return dma_buf_map_attachment(attach, direction);
#else
	return dma_buf_map_attachment_unlocked(attach, direction);
#endif
}

static void __cvp_dma_buf_unmap_attachment(struct dma_buf_attachment* attach, struct sg_table* sg_table, enum dma_data_direction direction)
{
#if (LINUX_VERSION_CODE < KERNEL_VERSION(6, 2, 0))
	return dma_buf_unmap_attachment(attach, sg_table,direction);
#else
	return dma_buf_unmap_attachment_unlocked(attach, sg_table, direction);
#endif
}

/* Firmware addresses are 32-bit and describe the entire contiguous buffer. */
static int cvp_validate_dma_span(struct sg_table *table, size_t size,
				 u32 align, dma_addr_t *iova)
{
	struct scatterlist *sg;
	u64 first, next;
	unsigned int i;

	if (!table || !table->sgl || !table->nents || !size || size > U32_MAX ||
	    !align || !is_power_of_2(align))
		return -EINVAL;
	first = next = sg_dma_address(table->sgl);
	if (!first || !IS_ALIGNED(first, align))
		return -ERANGE;
	for_each_sgtable_dma_sg(table, sg, i) {
		u64 len = sg_dma_len(sg);

		if (!len || sg_dma_address(sg) != next || next > U32_MAX ||
		    len > (1ULL << 32) - next)
			return -ERANGE;
		next += len;
	}
	if (next - first < size)
		return -ERANGE;
	*iova = first;
	return 0;
}

static int msm_dma_get_device_address(struct dma_buf *dbuf, u32 align,
	dma_addr_t *iova, u32 flags, struct msm_cvp_platform_resources *res,
	struct cvp_dma_mapping_info *mapping_info)
{
	int rc = 0;
	struct dma_buf_attachment *attach;
	struct sg_table *table = NULL;
	struct context_bank_info *cb = NULL;

	if (!dbuf || !iova || !mapping_info || !res) {
		dprintk(CVP_ERR, "Invalid params: %pK, %pK, %pK\n",
			dbuf, iova, mapping_info);
		return -EINVAL;
	}

	if (is_iommu_present(res)) {
		cb = msm_cvp_smem_get_context_bank(res, flags);
		if (!cb) {
			dprintk(CVP_ERR,
				"%s: Failed to get context bank device\n",
				 __func__);
			rc = -EIO;
			goto mem_map_failed;
		}

		/* Prepare a dma buf for dma on the given device */
		attach = dma_buf_attach(dbuf, cb->dev);
		if (IS_ERR_OR_NULL(attach)) {
			rc = PTR_ERR(attach) ?: -ENOMEM;
			dprintk(CVP_ERR, "Failed to attach dmabuf\n");
			goto mem_buf_attach_failed;
		}

		/*
		 * Get the scatterlist for the given attachment
		 * Mapping of sg is taken care by map attachment
		 */
		/*
		 * We do not need dma_map function to perform cache operations
		 * on the whole buffer size and hence pass skip sync flag.
		 * We do the required cache operations separately for the
		 * required buffer size
		 */
		attach->dma_map_attrs |= DMA_ATTR_SKIP_CPU_SYNC;
		if (flags & SMEM_CAMERA)
			attach->dma_map_attrs |= DMA_ATTR_QTI_SMMU_PROXY_MAP;
#ifdef DMA_ATTR_IOMMU_USE_UPSTREAM_HINT
		if (res->sys_cache_present)
			attach->dma_map_attrs |= DMA_ATTR_IOMMU_USE_UPSTREAM_HINT;
#endif

		table = __cvp_dma_buf_map_attachment(attach, DMA_BIDIRECTIONAL);
		if (IS_ERR_OR_NULL(table)) {
			dprintk(CVP_ERR, "Failed to map table %d\n", PTR_ERR(table));
			dprintk(CVP_ERR,
				"Mapping detail dma_buf 0x%llx, %s, size %#x\n",
				dbuf, dbuf->name, dbuf->size);
			rc = PTR_ERR(table) ?: -ENOMEM;
			goto mem_map_table_failed;
		}

		rc = cvp_validate_dma_span(table, dbuf->size, align, iova);
		if (rc)
			goto mem_map_sg_failed;

		mapping_info->dev = cb->dev;
		mapping_info->domain = cb->domain;
		mapping_info->table = table;
		mapping_info->attach = attach;
		mapping_info->buf = dbuf;
		mapping_info->cb_info = (void *)cb;
	} else {
		return -ENODEV;
	}

	return 0;
mem_map_sg_failed:
	__cvp_dma_buf_unmap_attachment(attach, table, DMA_BIDIRECTIONAL);
mem_map_table_failed:
	dma_buf_detach(dbuf, attach);
mem_buf_attach_failed:
mem_map_failed:
	return rc;
}

static int msm_dma_put_device_address(u32 flags,
	struct cvp_dma_mapping_info *mapping_info)
{
	int rc = 0;

	if (!mapping_info) {
		dprintk(CVP_WARN, "Invalid mapping_info\n");
		return -EINVAL;
	}

	if (!mapping_info->dev || !mapping_info->table ||
		!mapping_info->buf || !mapping_info->attach ||
		!mapping_info->cb_info) {
		dprintk(CVP_WARN,
			"Invalid params mapping_info: dev %x,table %x buf %x",
			mapping_info->dev, mapping_info->table, mapping_info->buf);

		dprintk(CVP_WARN, "attach %x cb_info %x\n",
			mapping_info->attach, mapping_info->cb_info);
		return -EINVAL;
	}

	__cvp_dma_buf_unmap_attachment(mapping_info->attach,
		mapping_info->table, DMA_BIDIRECTIONAL);
	dma_buf_detach(mapping_info->buf, mapping_info->attach);

	mapping_info->dev = NULL;
	mapping_info->domain = NULL;
	mapping_info->table = NULL;
	mapping_info->attach = NULL;
	mapping_info->buf = NULL;
	mapping_info->cb_info = NULL;


	return rc;
}

struct dma_buf *msm_cvp_smem_get_dma_buf(int fd)
{
	struct dma_buf *dma_buf;

	dma_buf = dma_buf_get(fd);
	if (IS_ERR_OR_NULL(dma_buf)) {
		dprintk(CVP_ERR, "Failed to get dma_buf for %d, error %ld\n",
				fd, PTR_ERR(dma_buf));
		dma_buf = NULL;
	}

	return dma_buf;
}

void msm_cvp_smem_put_dma_buf(void *dma_buf)
{
	if (!dma_buf) {
		dprintk(CVP_ERR, "%s: NULL dma_buf\n", __func__);
		return;
	}

	dma_heap_buffer_free((struct dma_buf *)dma_buf);
}

static int cvp_pin_buffer_flags(struct dma_buf *buf, u32 *flags)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
	enum qcom_camera_region region;
	u32 secure = 0;
	int rc = qcom_camera_eva_pin(buf, &region);

	if (rc)
		return rc;
	switch (region) {
	case QCOM_CAM_HOST:
		break;
	case QCOM_CAM_EVA:
		secure = SMEM_SECURE | SMEM_NON_PIXEL;
		break;
	case QCOM_CAM_EVA_PIXEL:
		secure = SMEM_SECURE | SMEM_PIXEL;
		break;
	case QCOM_CAM_TRUSTED:
		secure = SMEM_SECURE | SMEM_CAMERA;
		break;
	default:
		qcom_camera_eva_unpin(buf);
		return -EACCES;
	}
	*flags = (*flags & ~(SMEM_SECURE | SMEM_PIXEL | SMEM_NON_PIXEL | SMEM_CAMERA)) | secure;
	return 0;
#else
	int *vmids, *perms, count, i, rc;

	rc = mem_buf_dma_buf_copy_vmperm(buf, &vmids, &perms, &count);
	if (rc)
		return rc;
	for (i = 0; i < count; i++) {
		if (vmids[i] == VMID_CP_PIXEL)
			*flags |= SMEM_SECURE | SMEM_PIXEL;
		else if (vmids[i] == VMID_CP_NON_PIXEL)
			*flags |= SMEM_SECURE | SMEM_NON_PIXEL;
		else if (vmids[i] == VMID_CP_CAMERA || vmids[i] == VMID_TVM)
			*flags |= SMEM_SECURE | SMEM_CAMERA;
	}
	kfree(vmids);
	kfree(perms);
	return 0;
#endif
}

static void cvp_unpin_buffer(struct dma_buf *buf)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
	qcom_camera_eva_unpin(buf);
#endif
}

static int msm_cvp_map_smem_helper(struct msm_cvp_smem *smem, struct msm_cvp_inst *inst)
{
	struct dma_buf *dma_buf = smem->dma_buf;
	struct cvp_dma_buf_vmap vmap = {0};
	dma_addr_t iova;
	u32 checksum = 0;
	int index, rc;
	size_t i;

	rc = cvp_pin_buffer_flags(dma_buf, &smem->flags);
	if (rc)
		return rc;
	rc = msm_dma_get_device_address(dma_buf, SZ_4K, &iova, smem->flags,
			&inst->core->resources, &smem->mapping_info);
	/* A successful attachment now prevents a concurrent reclaim. */
	cvp_unpin_buffer(dma_buf);
	if (rc)
		return rc;
	smem->size = dma_buf->size;
	smem->device_addr = iova;
	smem->kvaddr = NULL;
	index = get_pkt_index_from_type(smem->pkt_type);
	/* Checksums are optional diagnostics, never a reason to access protected
	 * memory from the CPU. Only a successful begin/vmap needs a later end.
	 */
	if (!(smem->flags & SMEM_SECURE) && index > 0 && cvp_hfi_defs[index].checksum_enabled) {
		rc = dma_buf_begin_cpu_access(dma_buf, DMA_BIDIRECTIONAL);
		if (rc)
			return 0;
		rc = msm_cvp_dma_buf_vmap(dma_buf, &vmap);
		if (rc || !vmap.vaddr) {
			dma_buf_end_cpu_access(dma_buf, DMA_BIDIRECTIONAL);
			return 0;
		}
		smem->kvaddr = vmap.vaddr;
		for (i = 0; i < min_t(size_t, 256, dma_buf->size / sizeof(u32)); i++)
			checksum += ((u32 *)smem->kvaddr)[i];
		dprintk(CVP_MEM, "Map checksum %#x fd=%d\n", checksum, smem->fd);
	}
	return 0;
}

int msm_cvp_map_smem(struct msm_cvp_inst *inst,
			struct msm_cvp_smem *smem,
			const char *str)
{
	int rc = 0;

	if (!inst || !smem) {
		dprintk(CVP_ERR, "%s: Invalid params: %pK %pK\n",
				__func__, inst, smem);
		return -EINVAL;
	}

	rc = msm_cvp_map_smem_helper(smem, inst);

	if (!rc) {
		print_smem(CVP_MEM, str, inst, smem);
		atomic_inc(&inst->smem_count);
	}
#ifdef CVP_SW_DBG_BUF_ENABLED
	if (msm_cvp_sw_dbg_buf_dump & BIT(1))
		eva_kmd_buf_dump(inst, smem, 0);
#endif

	return rc;
}

static int msm_cvp_unmap_smem_helper(struct msm_cvp_smem *smem)
{
	struct cvp_dma_buf_vmap vmap = { .vaddr = smem->kvaddr };
	int rc;

	if (smem->kvaddr) {
		msm_cvp_dma_buf_vunmap(smem->dma_buf, &vmap);
		smem->kvaddr = NULL;
		dma_buf_end_cpu_access(smem->dma_buf, DMA_BIDIRECTIONAL);
	}
	rc = msm_dma_put_device_address(smem->flags, &smem->mapping_info);
	if (!rc)
		smem->device_addr = 0;
	return rc;
}

int msm_cvp_unmap_smem(struct msm_cvp_inst *inst,
		struct msm_cvp_smem *smem,
		const char *str)
{
	int rc = 0;

	if (!smem) {
		dprintk(CVP_ERR, "%s: Invalid params: %pK\n", __func__, smem);
		rc = -EINVAL;
		return rc;
	}

	print_smem(CVP_MEM, str, inst, smem);
	rc = msm_cvp_unmap_smem_helper(smem);

	if (!rc)
		atomic_dec(&inst->smem_count);

#ifdef CVP_SW_DBG_BUF_ENABLED
	if (msm_cvp_sw_dbg_buf_dump & BIT(1))
		eva_kmd_buf_dump(inst, smem, 1);
#endif

	return rc;
}

int msm_cvp_unmap_smem_frpc(struct cvp_dsp_fastrpc_driver_entry *frpc_node,
		struct msm_cvp_smem *smem,
		const char *str)
{
	int rc = 0;

	if (!smem) {
		dprintk(CVP_ERR, "%s: Invalid params: %pK\n", __func__, smem);
		rc = -EINVAL;
		return rc;
	}

	print_smem_no_instance(CVP_MEM, str, smem);
	rc = msm_cvp_unmap_smem_helper(smem);

	if (!rc)
		atomic_dec(&frpc_node->smem_count);

	return rc;
}

static struct dma_buf *cvp_alloc_buffer(size_t size, u32 flags, int user_access)
{
	struct dma_heap *heap;
	struct dma_buf *buf;
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 18, 0)
	int vmid, perms = PERM_READ | PERM_WRITE, rc;
	struct mem_buf_lend_kernel_arg arg = {
		.nr_acl_entries = 1, .vmids = &vmid, .perms = &perms,
	};
#endif
	u32 type = flags & (SMEM_PIXEL | SMEM_NON_PIXEL | SMEM_CAMERA);

	if (type && type != SMEM_PIXEL && type != SMEM_NON_PIXEL)
		return ERR_PTR(-EINVAL);
	if (!!(flags & SMEM_SECURE) != !!type)
		return ERR_PTR(-EINVAL);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
	if (type)
		return qcom_camera_alloc_legacy(size,
			type == SMEM_PIXEL ? QCOM_CAM_EVA_PIXEL : QCOM_CAM_EVA);
#endif
	heap = dma_heap_find("qcom,system");
	if (!heap)
		return ERR_PTR(-ENODEV);
	buf = dma_heap_buffer_alloc(heap, size, user_access, 0);
	dma_heap_put(heap);
	if (IS_ERR_OR_NULL(buf))
		return buf ?: ERR_PTR(-ENOMEM);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 18, 0)
	if (type) {
		vmid = type == SMEM_PIXEL ? VMID_CP_PIXEL : VMID_CP_NON_PIXEL;
		rc = mem_buf_lend(buf, &arg);
		if (rc) {
			dma_buf_put(buf);
			return ERR_PTR(rc);
		}
	}
#endif
	return buf;
}

static int alloc_dma_mem(size_t size, u32 align, int map_kernel,
	struct msm_cvp_platform_resources *res, struct msm_cvp_smem *mem,
	int user_access)
{
	struct cvp_dma_buf_vmap vmap = {0};
	struct dma_buf *buf;
	dma_addr_t iova;
	int rc;

	if (!res || !mem || !size || size > U32_MAX - (SZ_4K - 1))
		return -EINVAL;
	if (!is_iommu_present(res))
		return -ENODEV;
	if (map_kernel && (mem->flags & SMEM_SECURE))
		return -EACCES;
	if (align > U32_MAX - (SZ_4K - 1))
		return -EINVAL;
	align = max_t(u32, SZ_4K, ALIGN(align, SZ_4K));
	if (!is_power_of_2(align))
		return -EINVAL;
	size = ALIGN(size, SZ_4K);
	buf = cvp_alloc_buffer(size, mem->flags, user_access);
	if (IS_ERR(buf))
		return PTR_ERR(buf);
	rc = msm_dma_get_device_address(buf, align, &iova, mem->flags, res, &mem->mapping_info);
	if (rc)
		goto put_buffer;
	if (map_kernel) {
		rc = dma_buf_begin_cpu_access(buf, DMA_BIDIRECTIONAL);
		if (rc)
			goto unmap_buffer;
		rc = msm_cvp_dma_buf_vmap(buf, &vmap);
		if (rc || !vmap.vaddr) {
			rc = rc ?: -ENOMEM;
			dma_buf_end_cpu_access(buf, DMA_BIDIRECTIONAL);
			goto unmap_buffer;
		}
	}
	if (!gfa_cv.dmabuf_f_op)
		gfa_cv.dmabuf_f_op = buf->file->f_op;
	mem->size = size;
	mem->dma_buf = buf;
	mem->device_addr = iova;
	mem->kvaddr = vmap.vaddr;
	return 0;

unmap_buffer:
	msm_dma_put_device_address(mem->flags, &mem->mapping_info);
put_buffer:
	dma_buf_put(buf);
	return rc;
}

static int free_dma_mem(struct msm_cvp_smem *mem)
{
	struct cvp_dma_buf_vmap vmap = {0};
	dprintk(CVP_MEM,
		"%s: dma_buf = %pK, device_addr = %x, size = %d, kvaddr = %pK\n",
		__func__, mem->dma_buf, mem->device_addr, mem->size, mem->kvaddr);

	if (mem->device_addr) {
		msm_dma_put_device_address(mem->flags, &mem->mapping_info);
		mem->device_addr = 0x0;
	}

	if (mem->kvaddr) {
		vmap.vaddr = mem->kvaddr;
		msm_cvp_dma_buf_vunmap(mem->dma_buf, &vmap);
		mem->kvaddr = NULL;
		dma_buf_end_cpu_access(mem->dma_buf, DMA_BIDIRECTIONAL);
	}

	if (mem->dma_buf) {
		dma_heap_buffer_free(mem->dma_buf);
		mem->dma_buf = NULL;
	}

	return 0;
}

int msm_cvp_smem_alloc(size_t size, u32 align, int map_kernel,
		void *res, struct msm_cvp_smem *smem, int user_access)
{
	int rc = 0;

	if (!smem || !size) {
		dprintk(CVP_ERR, "%s: NULL smem or %d size\n",
			__func__, (u32)size);
		return -EINVAL;
	}

	rc = alloc_dma_mem(size, align, map_kernel,
		(struct msm_cvp_platform_resources *)res, smem, user_access);

	return rc;
}

int msm_cvp_smem_free(struct msm_cvp_smem *smem)
{
	int rc = 0;

	if (!smem) {
		dprintk(CVP_ERR, "NULL smem passed\n");
		return -EINVAL;
	}
	rc = free_dma_mem(smem);

	return rc;
};

int msm_cvp_smem_cache_operations(struct dma_buf *dbuf,
	enum smem_cache_ops cache_op, unsigned long offset, unsigned long size)
{
	enum dma_data_direction direction;
	int rc;

	if (!dbuf || offset > dbuf->size || size > dbuf->size - offset)
		return -EINVAL;
	switch (cache_op) {
	case SMEM_CACHE_CLEAN:
	case SMEM_CACHE_CLEAN_INVALIDATE:
		direction = DMA_BIDIRECTIONAL;
		break;
	case SMEM_CACHE_INVALIDATE:
		direction = DMA_FROM_DEVICE;
		break;
	default:
		return -EINVAL;
	}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
	/* Native exporters implement whole-buffer CPU access, not the legacy
	 * partial callbacks. Calling the latter would skip cache maintenance.
	 */
	rc = dma_buf_begin_cpu_access(dbuf, direction);
	if (rc)
		return rc;
	return dma_buf_end_cpu_access(dbuf, direction);
#else
	if (offset > U32_MAX || size > U32_MAX)
		return -EINVAL;
	rc = dma_buf_begin_cpu_access_partial(dbuf, direction, offset, size);
	if (rc)
		return rc;
	return dma_buf_end_cpu_access_partial(dbuf, direction, offset, size);
#endif
}

struct context_bank_info *msm_cvp_smem_get_context_bank(
	struct msm_cvp_platform_resources *res,
	unsigned int flags)
{
	struct context_bank_info *cb = NULL, *match = NULL;
	char *search_str;
	char *non_secure_cb = "cvp_hlos";
	char *secure_nonpixel_cb = "cvp_sec_nonpixel";
	char *secure_pixel_cb = "cvp_sec_pixel";
	char *camera_cb = "cvp_camera";
	char *dsp_cb = "cvp_dsp";
	bool is_secure = (flags & SMEM_SECURE) ? true : false;

	if (flags & SMEM_PIXEL)
		search_str = secure_pixel_cb;
	else if (flags & SMEM_NON_PIXEL)
		search_str = secure_nonpixel_cb;
	else if (flags & SMEM_CAMERA)
		/* Secure Camera pixel buffer */
		search_str = camera_cb;
	else if (flags & SMEM_CDSP)
		search_str = dsp_cb;
	else
		search_str = non_secure_cb;

	list_for_each_entry(cb, &res->context_banks, list) {
		if (cb->is_secure == is_secure &&
			!strcmp(search_str, cb->name)) {
			match = cb;
			break;
		}
	}

	if (!match)
		dprintk(CVP_ERR,
			"%s: cb not found for flags %x, is_secure %d\n",
			__func__, flags, is_secure);

	return match;
}

int msm_cvp_map_ipcc_regs(u32 *iova)
{
	struct context_bank_info *cb;
	struct msm_cvp_core *core;
	struct cvp_hfi_ops *ops_tbl;
	struct iris_hfi_device *dev = NULL;
	phys_addr_t paddr;
	u32 size;
	dma_addr_t addr;

	core = cvp_driver->cvp_core;
	if (core) {
		ops_tbl = core->dev_ops;
		if (ops_tbl)
			dev = ops_tbl->hfi_device_data;
	}

	if (!dev || !iova)
		return -EINVAL;

	paddr = dev->res->ipcc_reg_base;
	size = dev->res->ipcc_reg_size;

	if (!paddr || !size)
		return -EINVAL;

	cb = msm_cvp_smem_get_context_bank(dev->res, 0);
	if (!cb) {
		dprintk(CVP_ERR, "%s: fail to get context bank\n", __func__);
		return -EINVAL;
	}
	if (dev->res->ipcc_reg_base_iova)
		return -EBUSY;
	addr = dma_map_resource(cb->dev, paddr, size, DMA_BIDIRECTIONAL, 0);
	if (dma_mapping_error(cb->dev, addr)) {
		dprintk(CVP_WARN, "%s: fail to map IPCC regs\n", __func__);
		return -EFAULT;
	}
	if (!addr || addr > U32_MAX || size > (1ULL << 32) - addr) {
		dma_unmap_resource(cb->dev, addr, size, DMA_BIDIRECTIONAL, 0);
		return -ERANGE;
	}
	*iova = addr;
	dev->res->ipcc_reg_base_iova = addr;

	return 0;
}

int msm_cvp_unmap_ipcc_regs(u32 iova)
{
	struct context_bank_info *cb;
	struct msm_cvp_core *core;
	struct cvp_hfi_ops *ops_tbl;
	struct iris_hfi_device *dev = NULL;
	u32 size;

	core = cvp_driver->cvp_core;
	if (core) {
		ops_tbl = core->dev_ops;
		if (ops_tbl)
			dev = ops_tbl->hfi_device_data;
	}

	if (!dev)
		return -EINVAL;

	size = dev->res->ipcc_reg_size;

	if (!iova || !size || iova != dev->res->ipcc_reg_base_iova)
		return -EINVAL;

	cb = msm_cvp_smem_get_context_bank(dev->res, 0);
	if (!cb) {
		dprintk(CVP_ERR, "%s: fail to get context bank\n", __func__);
		return -EINVAL;
	}
	dma_unmap_resource(cb->dev, iova, size, DMA_BIDIRECTIONAL, 0);
	dev->res->ipcc_reg_base_iova = 0;
	return 0;
}

// SPDX-License-Identifier: GPL-2.0-only
/* SnapAlloc's non-secure, cached system heap on ACK 6.18. */
#define pr_fmt(fmt) "MYRON23 " fmt
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/module.h>
#include <linux/ratelimit.h>
#include "myron_panel_trial.h"

static struct dma_buf *alloc_system(struct dma_heap *heap, unsigned long len,
				    u32 fd_flags, u64 heap_flags)
{
	struct dma_heap *backing = dma_heap_get_drvdata(heap);
	struct dma_buf *buf;

	/*
	 * Return the actual system dma_buf. DRM and KGSL rely on the
	 * exporter's ops and its DMA attachment, cache and mapping rules.
	 */
	buf = dma_heap_buffer_alloc(backing, len, fd_flags, heap_flags);
	if (IS_ERR(buf))
		pr_err_ratelimited("qcom,system bytes=%lu error=%ld\n", len, PTR_ERR(buf));
	else if (len == 12771328)
		pr_notice_once("qcom,system scanout-size allocation OK bytes=%lu\n", len);
	else if (len == 28672)
		pr_notice_once("qcom,system metadata-size allocation OK bytes=%lu\n", len);
	else if (len == 589824)
		pr_notice_once("qcom,system 384x384 allocation OK bytes=%lu\n", len);
	return buf;
}

static const struct dma_heap_ops system_ops = {
	.allocate = alloc_system,
};

int myron_publish_system_heap(void)
{
	struct dma_heap_export_info info = {
		.name = "qcom,system",
		.ops = &system_ops,
	};
	struct dma_heap *backing, *alias;

	/* Use a native provider if one was registered. No secure heap names
	 * or protected-memory requests are translated by this adapter.
	 */
	alias = dma_heap_find(info.name);
	if (alias) {
		dma_heap_put(alias);
		pr_notice("heap qcom,system already available\n");
		return 0;
	}
	backing = dma_heap_find("system");
	if (!backing)
		return -ENODEV;

	/* dma_heap_ops has no owner and an open heap fd can outlive the
	 * device. Pin both this callback and its backing heap until reboot.
	 */
	if (!try_module_get(THIS_MODULE)) {
		dma_heap_put(backing);
		return -ENODEV;
	}
	info.priv = backing;
	alias = dma_heap_add(&info);
	if (IS_ERR(alias)) {
		module_put(THIS_MODULE);
		dma_heap_put(backing);
		return PTR_ERR(alias);
	}
	pr_notice("heap qcom,system ready backing=system\n");
	return 0;
}

MODULE_IMPORT_NS("DMA_BUF_HEAP");

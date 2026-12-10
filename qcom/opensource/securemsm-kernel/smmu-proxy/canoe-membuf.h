/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _CANOE_MEMBUF_H
#define _CANOE_MEMBUF_H
#include <linux/firmware/qcom/camera-dmabuf.h>
#define CANOE_VMID_CP_NON_PIXEL 0x0b
#define CANOE_VMID_CP_PIXEL 0x0a
#define CANOE_VMID_CP_CAMERA 0x0d
#define CANOE_VMID_CP_CAMERA_PREVIEW 0x1d
#define CANOE_VMID_CP_CDSP 0x2a
struct device;
int canoe_membuf_register(struct device *parent, u16 tvm, u16 oem);
void canoe_membuf_unregister(void);
int canoe_camera_lend_fd(struct dma_buf *buf, enum qcom_camera_region region,
			 const u16 *ids, unsigned int nr, u32 *handle);
int canoe_camera_return_fd(struct dma_buf *buf);
int canoe_camera_fd_handle(struct dma_buf *buf, u32 *handle);
#endif

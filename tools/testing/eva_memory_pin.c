/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <limits.h>
#include <stddef.h>
typedef uint32_t u32;
#define KERNEL_VERSION(a,b,c) (((a)<<16)|((b)<<8)|(c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6,18,0)
#define CANOE_VMID_CP_NON_PIXEL 11
#define CANOE_VMID_CP_PIXEL 10
#define GUNYAH_RM_ACL_R 4
#define GUNYAH_RM_ACL_W 2
#define le16_to_cpu(x) (x)
#define WARN_ON(x) assert(!(x))
#define SMEM_SECURE 1
#define SMEM_PIXEL 2
#define SMEM_NON_PIXEL 4
#define SMEM_CAMERA 8
struct dma_buf { const void *ops; void *priv; };
struct canoe_heap_buffer {
 int lock;
 struct dma_buf *backing, *secure;
 unsigned attachments, import_pins;
 bool host_used;
};
struct camera_buffer { bool peripheral; unsigned count; struct { uint16_t vmid; unsigned perms; } acl[2]; };
static const int canoe_ops, camera_ops;
typedef int (*qcom_camera_heap_fn)(struct dma_buf **, struct dma_buf **, void *);
static void mutex_lock(int *lock) { assert(!*lock); *lock=1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock=0; }
static bool camera_owns(struct dma_buf *b) { return b && b->ops==&camera_ops; }
/* PRODUCTION FUNCTIONS */
static int change(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
 int *calls=data; ++*calls; return 0;
}
int main(void)
{
 struct camera_buffer cb={.peripheral=true,.count=1,.acl={{11,6}}};
 struct dma_buf protected={&camera_ops,&cb}, ordinary={}, alien={};
 struct canoe_heap_buffer heap={.backing=&ordinary};
 struct dma_buf wrapper={&canoe_ops,&heap};
 enum qcom_camera_region region=QCOM_CAM_LEGACY;
 u32 flags=SMEM_SECURE|SMEM_CAMERA|0x100;
 int calls=0;
 assert(!cvp_pin_buffer_flags(&wrapper,&flags));
 assert(flags==0x100 && heap.import_pins==1);
 assert(qcom_camera_heap_transaction(&wrapper,QCOM_HEAP_LEND,change,&calls)==-EBUSY);
 assert(qcom_camera_heap_transaction(&wrapper,QCOM_HEAP_RECLAIM,change,&calls)==-EBUSY);
 assert(!calls);
 cvp_unpin_buffer(&wrapper);
 assert(!heap.import_pins);
 assert(qcom_camera_heap_transaction(&wrapper,QCOM_HEAP_UNPIN,NULL,NULL)==-EINVAL);
 heap.secure=&protected;
 assert(!cvp_pin_buffer_flags(&wrapper,&flags));
 assert(flags==(0x100|SMEM_SECURE|SMEM_NON_PIXEL));
 /* A successful attach takes over exclusion before the query pin is dropped. */
 heap.attachments=1;
 cvp_unpin_buffer(&wrapper);
 assert(qcom_camera_heap_transaction(&wrapper,QCOM_HEAP_RECLAIM,change,&calls)==-EBUSY);
 heap.attachments=0;
 assert(!qcom_camera_heap_transaction(&wrapper,QCOM_HEAP_RECLAIM,change,&calls) && calls==1);
 cb.acl[0].vmid=10;
 assert(!cvp_pin_buffer_flags(&wrapper,&flags));
 assert(flags==(0x100|SMEM_SECURE|SMEM_PIXEL));
 cvp_unpin_buffer(&wrapper);
 cb.acl[0].perms=4;
 assert(cvp_pin_buffer_flags(&wrapper,&flags)==-EACCES && !heap.import_pins);
 cb.acl[0].perms=6; cb.count=2;
 assert(qcom_camera_eva_pin(&wrapper,&region)==-EACCES && !heap.import_pins);
 cb.count=1;
 for(unsigned vmid=0;vmid<64;vmid++) {
  cb.acl[0].vmid=vmid;
  int ret=qcom_camera_eva_pin(&protected,&region);
  assert(ret==((vmid==10 || vmid==11)?0:-EACCES));
 }
 cb.peripheral=false;
 assert(!cvp_pin_buffer_flags(&wrapper,&flags));
 assert(flags==(0x100|SMEM_SECURE|SMEM_CAMERA));
 cvp_unpin_buffer(&wrapper);
 assert(!qcom_camera_eva_pin(&protected,&region) && region==QCOM_CAM_TRUSTED);
 qcom_camera_eva_unpin(&protected);
 assert(qcom_camera_eva_pin(&alien,&region)==-EXDEV);
 assert(qcom_camera_eva_pin(NULL,&region)==-EINVAL);
 assert(qcom_camera_eva_pin(&wrapper,NULL)==-EINVAL);
 heap.import_pins=UINT_MAX;
 assert(qcom_camera_eva_pin(&wrapper,&region)==-EOVERFLOW && heap.import_pins==UINT_MAX);
 heap.import_pins=0; heap.secure=&alien;
 assert(qcom_camera_eva_pin(&wrapper,&region)==-EOPNOTSUPP && !heap.import_pins);
 assert(!heap.lock);
}

/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t dma_addr_t;
#define KERNEL_VERSION(a,b,c) (((a)<<16)|((b)<<8)|(c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6,18,0)
#define U32_MAX UINT32_MAX
#define SZ_4K 4096
#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
#define max_t(t,a,b) ((t)(a)>(t)(b)?(t)(a):(t)(b))
#define is_power_of_2(x) ((x) && !((x)&((x)-1)))
#define SMEM_SECURE 1
#define SMEM_PIXEL 2
#define SMEM_NON_PIXEL 4
#define SMEM_CAMERA 8
#define DMA_BIDIRECTIONAL 0
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define PTR_ERR(x) ((int)(intptr_t)(x))
#define IS_ERR(x) ((uintptr_t)(x)>=(uintptr_t)-4095)
#define IS_ERR_OR_NULL(x) (!(x)||IS_ERR(x))
struct dma_heap { int dummy; };
struct file { void *f_op; };
struct dma_buf { struct file *file; };
struct cvp_dma_mapping_info { bool live; };
struct msm_cvp_platform_resources { bool iommu; };
struct msm_cvp_smem { u32 flags; size_t size; struct dma_buf *dma_buf; dma_addr_t device_addr; void *kvaddr; struct cvp_dma_mapping_info mapping_info; };
struct cvp_dma_buf_vmap { void *vaddr; };
static struct { void *dmabuf_f_op; } gfa_cv;
static struct dma_heap heap;
static struct file file={.f_op=(void *)1};
static struct dma_buf buffer={&file};
static int heap_gets,heap_puts,buf_puts,maps,unmaps,begins,ends,vmaps,secure_allocs,secure_region;
static int alloc_error,map_error,begin_error,vmap_error;
static bool no_heap, null_alloc, null_vmap;
static struct dma_heap *dma_heap_find(const char *name) { assert(!strcmp(name,"qcom,system")); if(no_heap)return NULL; ++heap_gets; return &heap; }
static void dma_heap_put(struct dma_heap *h) { assert(h==&heap); ++heap_puts; }
static struct dma_buf *dma_heap_buffer_alloc(struct dma_heap *h,size_t s,int u,int f) { return alloc_error?ERR_PTR(alloc_error):null_alloc?NULL:&buffer; }
static struct dma_buf *qcom_camera_alloc_legacy(size_t s,int region) { ++secure_allocs; secure_region=region; return alloc_error?ERR_PTR(alloc_error):&buffer; }
static void dma_buf_put(struct dma_buf *b) { assert(b==&buffer); ++buf_puts; }
static bool is_iommu_present(struct msm_cvp_platform_resources *r) { return r->iommu; }
static int msm_dma_get_device_address(struct dma_buf *b,u32 a,dma_addr_t *i,u32 f,struct msm_cvp_platform_resources *r,struct cvp_dma_mapping_info *m) { ++maps; if(map_error)return map_error; *i=0x1000; m->live=true; return 0; }
static int msm_dma_put_device_address(u32 f,struct cvp_dma_mapping_info *m) { assert(m->live); m->live=false; ++unmaps; return 0; }
static int dma_buf_begin_cpu_access(struct dma_buf *b,int d) { ++begins; return begin_error; }
static int dma_buf_end_cpu_access(struct dma_buf *b,int d) { ++ends; return 0; }
static int msm_cvp_dma_buf_vmap(struct dma_buf *b,struct cvp_dma_buf_vmap *v) { ++vmaps; if(vmap_error)return vmap_error; v->vaddr=null_vmap?NULL:(void *)0x1234; return 0; }
/* PRODUCTION FUNCTIONS */
static void reset(void) {
 heap_gets=heap_puts=buf_puts=maps=unmaps=begins=ends=vmaps=secure_allocs=0;
 alloc_error=map_error=begin_error=vmap_error=0;
 no_heap=null_alloc=null_vmap=false;
}
int main(void)
{
 struct msm_cvp_platform_resources res={true};
 struct msm_cvp_smem mem={};
 assert(!alloc_dma_mem(1,1,1,&res,&mem,2));
 assert(heap_gets==1 && heap_puts==1 && !buf_puts && maps==1 && !unmaps);
 assert(begins==1 && vmaps==1 && !ends && mem.size==4096 && mem.device_addr==0x1000 && mem.kvaddr==(void *)0x1234);
 for(int failure=0;failure<5;failure++) {
  reset(); mem=(struct msm_cvp_smem){};
  if(failure==0) alloc_error=-ENOMEM;
  if(failure==1) map_error=-EIO;
  if(failure==2) begin_error=-EBUSY;
  if(failure==3) vmap_error=-EFAULT;
  if(failure==4) null_vmap=true;
  int expected[]={-ENOMEM,-EIO,-EBUSY,-EFAULT,-ENOMEM};
  assert(alloc_dma_mem(4096,4096,1,&res,&mem,2)==expected[failure]);
  assert(heap_gets==1 && heap_puts==1 && !mem.mapping_info.live);
  assert(!mem.dma_buf && !mem.size && !mem.device_addr && !mem.kvaddr);
  assert(buf_puts==(failure>0) && unmaps==(failure>=2) && ends==(failure>=3));
 }
 reset(); no_heap=true;
 assert(PTR_ERR(cvp_alloc_buffer(4096,0,2))==-ENODEV && !heap_gets && !heap_puts);
 reset(); null_alloc=true;
 assert(PTR_ERR(cvp_alloc_buffer(4096,0,2))==-ENOMEM && heap_puts==1);
 reset();
 assert(cvp_alloc_buffer(4096,SMEM_SECURE|SMEM_PIXEL,2)==&buffer && secure_region==QCOM_CAM_EVA_PIXEL);
 assert(cvp_alloc_buffer(4096,SMEM_SECURE|SMEM_NON_PIXEL,2)==&buffer && secure_region==QCOM_CAM_EVA);
 assert(secure_allocs==2 && !heap_gets);
 assert(PTR_ERR(cvp_alloc_buffer(4096,SMEM_SECURE,2))==-EINVAL);
 assert(PTR_ERR(cvp_alloc_buffer(4096,SMEM_PIXEL,2))==-EINVAL);
 assert(PTR_ERR(cvp_alloc_buffer(4096,SMEM_SECURE|SMEM_CAMERA,2))==-EINVAL);
 assert(PTR_ERR(cvp_alloc_buffer(4096,SMEM_SECURE|SMEM_PIXEL|SMEM_NON_PIXEL,2))==-EINVAL);
 reset(); mem=(struct msm_cvp_smem){.flags=SMEM_SECURE|SMEM_PIXEL};
 assert(alloc_dma_mem(4096,4096,1,&res,&mem,2)==-EACCES && !secure_allocs);
 mem=(struct msm_cvp_smem){};
 assert(alloc_dma_mem(0,1,0,&res,&mem,2)==-EINVAL);
 assert(alloc_dma_mem(U32_MAX,1,0,&res,&mem,2)==-EINVAL);
 assert(alloc_dma_mem(4096,U32_MAX,0,&res,&mem,2)==-EINVAL);
 assert(alloc_dma_mem(4096,12288,0,&res,&mem,2)==-EINVAL);
 res.iommu=false;
 assert(alloc_dma_mem(4096,4096,0,&res,&mem,2)==-ENODEV && !heap_gets);
}

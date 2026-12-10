/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64, dma_addr_t;
#define U32_MAX UINT32_MAX
#define is_power_of_2(x) ((x) && !((x)&((x)-1)))
#define IS_ALIGNED(x,a) (!((x)&((a)-1)))
struct scatterlist { u64 addr, len; };
struct sg_table { struct scatterlist *sgl; unsigned nents; };
#define sg_dma_address(s) ((s)->addr)
#define sg_dma_len(s) ((s)->len)
#define for_each_sgtable_dma_sg(t,s,i) for ((i)=0; (i)<(t)->nents && ((s)=&(t)->sgl[i]); (i)++)

#include <stdbool.h>
#include <string.h>
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define PTR_ERR(x) ((int)(intptr_t)(x))
#define IS_ERR(x) ((uintptr_t)(x)>=(uintptr_t)-4095)
#define IS_ERR_OR_NULL(x) (!(x)||IS_ERR(x))
#define dprintk(...) ((void)0)
#define DMA_BIDIRECTIONAL 0
#define SMEM_CAMERA 8
#define DMA_ATTR_SKIP_CPU_SYNC (1UL<<2)
#define DMA_ATTR_QTI_SMMU_PROXY_MAP (1UL<<18)
struct dma_buf { size_t size; const char *name; };
struct dma_buf_attachment { unsigned long dma_map_attrs; };
struct context_bank_info { void *dev,*domain; };
struct msm_cvp_platform_resources { bool iommu; };
struct cvp_dma_mapping_info { void *dev,*domain; struct sg_table *table; struct dma_buf_attachment *attach; struct dma_buf *buf; void *cb_info; };
static struct context_bank_info cb={ (void *)1,(void *)2 };
static struct dma_buf_attachment attachment;
static struct scatterlist segments[2]={{0x1000,4096},{0x2000,4096}};
static struct sg_table table={segments,2};
static int attaches,detaches,maps,unmaps,attach_error,map_error;
static bool missing_cb;
static bool is_iommu_present(struct msm_cvp_platform_resources *res) { return res->iommu; }
static struct context_bank_info *msm_cvp_smem_get_context_bank(struct msm_cvp_platform_resources *r,u32 f) { return missing_cb?NULL:&cb; }
static struct dma_buf_attachment *dma_buf_attach(struct dma_buf *buf,void *dev) { ++attaches; attachment.dma_map_attrs=0;return attach_error?ERR_PTR(attach_error):&attachment; }
static void dma_buf_detach(struct dma_buf *buf,struct dma_buf_attachment *a) { assert(a==&attachment);++detaches; }
static struct sg_table *__cvp_dma_buf_map_attachment(struct dma_buf_attachment *a,int direction) { assert(a==&attachment);++maps;return map_error?ERR_PTR(map_error):&table; }
static void __cvp_dma_buf_unmap_attachment(struct dma_buf_attachment *a,struct sg_table *t,int direction) { assert(a==&attachment && t==&table);++unmaps; }
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct dma_buf buf={8192,"buffer"};
 struct msm_cvp_platform_resources res={true};
 struct cvp_dma_mapping_info info={};
 dma_addr_t iova=0x55;
 assert(!msm_dma_get_device_address(&buf,4096,&iova,SMEM_CAMERA,&res,&info));
 assert(iova==0x1000 && info.attach==&attachment && info.table==&table && info.buf==&buf);
 assert(attachment.dma_map_attrs==(DMA_ATTR_SKIP_CPU_SYNC|DMA_ATTR_QTI_SMMU_PROXY_MAP));
 assert(!msm_dma_put_device_address(SMEM_CAMERA,&info) && detaches==1 && unmaps==1);
 assert(!info.buf && !info.table && !info.attach && !info.dev && !info.domain && !info.cb_info);
 assert(msm_dma_put_device_address(0,&info)==-EINVAL && unmaps==1);
 for(int failure=0;failure<3;failure++) {
  attaches=detaches=maps=unmaps=0; iova=0x55;
  attach_error=failure==0?-EBUSY:0;
  map_error=failure==1?-EIO:0;
  segments[1].addr=failure==2?0x4000:0x2000;
  int expected[]={-EBUSY,-EIO,-ERANGE};
  assert(msm_dma_get_device_address(&buf,4096,&iova,0,&res,&info)==expected[failure]);
  assert(attaches==1 && detaches==(failure>0) && unmaps==(failure==2));
  assert(iova==0x55 && !info.buf);
 }
 missing_cb=true;
 assert(msm_dma_get_device_address(&buf,4096,&iova,0,&res,&info)==-EIO);
 res.iommu=false;
 assert(msm_dma_get_device_address(&buf,4096,&iova,0,&res,&info)==-ENODEV);
 assert(msm_dma_get_device_address(&buf,4096,&iova,0,NULL,&info)==-EINVAL);
}

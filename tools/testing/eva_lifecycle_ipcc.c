/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint32_t u32;
typedef uint64_t dma_addr_t,phys_addr_t;
#define U32_MAX UINT32_MAX
#define DMA_MAPPING_ERROR (~(dma_addr_t)0)
#define DMA_BIDIRECTIONAL 0
#define dprintk(...) ((void)0)
struct resources { phys_addr_t ipcc_reg_base; u32 ipcc_reg_size,ipcc_reg_base_iova; };
struct iris_hfi_device { struct resources *res; };
struct cvp_hfi_ops { struct iris_hfi_device *hfi_device_data; };
struct msm_cvp_core { struct cvp_hfi_ops *dev_ops; };
static struct { struct msm_cvp_core *cvp_core; } driver,*cvp_driver=&driver;
struct context_bank_info { void *dev; };
static struct context_bank_info cb={(void *)1};
static bool missing;
static int maps,unmaps;
static dma_addr_t result,last_unmap;
static struct context_bank_info *msm_cvp_smem_get_context_bank(struct resources *r,int flags) { return missing?NULL:&cb; }
static dma_addr_t dma_map_resource(void *dev,phys_addr_t phys,size_t size,int direction,int attrs) { ++maps;return result; }
static bool dma_mapping_error(void *dev,dma_addr_t addr) { return addr==DMA_MAPPING_ERROR; }
static void dma_unmap_resource(void *dev,dma_addr_t addr,size_t size,int direction,int attrs) { ++unmaps;last_unmap=addr; }
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct resources res={.ipcc_reg_base=0x12340000,.ipcc_reg_size=4096};
 struct iris_hfi_device d={&res};struct cvp_hfi_ops ops={&d};struct msm_cvp_core core={&ops};
 driver.cvp_core=&core;
 u32 iova=0x55;
 result=DMA_MAPPING_ERROR;
 assert(msm_cvp_map_ipcc_regs(&iova)==-EFAULT && iova==0x55 && !unmaps);
 result=0x100001000ULL;
 assert(msm_cvp_map_ipcc_regs(&iova)==-ERANGE && iova==0x55 && last_unmap==result);
 result=0xfffff001;
 assert(msm_cvp_map_ipcc_regs(&iova)==-ERANGE && !res.ipcc_reg_base_iova);
 result=0;
 assert(msm_cvp_map_ipcc_regs(&iova)==-ERANGE);
 result=0xfffff000;
 assert(!msm_cvp_map_ipcc_regs(&iova) && iova==result && res.ipcc_reg_base_iova==iova);
 int old=maps;
 assert(msm_cvp_map_ipcc_regs(&iova)==-EBUSY && maps==old);
 assert(msm_cvp_unmap_ipcc_regs(0x1000)==-EINVAL);
 assert(!msm_cvp_unmap_ipcc_regs(iova) && !res.ipcc_reg_base_iova && last_unmap==iova);
 assert(msm_cvp_unmap_ipcc_regs(iova)==-EINVAL);
 assert(msm_cvp_map_ipcc_regs(NULL)==-EINVAL);
 missing=true; assert(msm_cvp_map_ipcc_regs(&iova)==-EINVAL);
 driver.cvp_core=NULL; assert(msm_cvp_map_ipcc_regs(&iova)==-EINVAL);
}

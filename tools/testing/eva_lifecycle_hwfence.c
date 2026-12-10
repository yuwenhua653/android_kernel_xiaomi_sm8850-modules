/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define BIT(i) (1U<<(i))
#define dprintk(...) ((void)0)
#define IOMMU_READ 1
#define IOMMU_WRITE 2
#define IOMMU_MMIO 4
struct resources { struct {
 unsigned long ipclite_iova,ipclite_phyaddr,ipclite_size;
 unsigned long hwmutex_iova,hwmutex_phyaddr,hwmutex_size;
 unsigned long aon_iova,aon_phyaddr,aon_size;
 unsigned long timer_iova,timer_phyaddr,timer_size;
} reg_mappings; };
struct iris_hfi_device { struct resources *res; unsigned hwfence_mapped; };
struct context_bank_info { void *domain; };
static struct context_bank_info cb={(void *)1};
static int failure,maps,unmaps;
static unsigned live;
static bool missing,short_unmap;
static struct context_bank_info *msm_cvp_smem_get_context_bank(struct resources *r,unsigned f) { return missing?NULL:&cb; }
static int cvp_iommu_map(void *domain,unsigned long addr,unsigned long phys,unsigned long size,int flags) {
 assert(domain==cb.domain && !(addr%4096) && size==4096 && phys);
 ++maps;if(maps==failure)return -ENOMEM;
 unsigned mask=BIT(addr/4096-1); assert(!(live&mask));live|=mask;return 0;
}
static size_t iommu_unmap(void *domain,unsigned long addr,size_t size) {
 assert(domain==cb.domain);++unmaps;
 unsigned mask=BIT(addr/4096-1);assert(live&mask);
 if(short_unmap)return 0;
 live&=~mask;return size;
}
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct resources res={.reg_mappings={4096,4096,4096,8192,8192,4096,12288,12288,4096,16384,16384,4096}};
 struct iris_hfi_device dev={&res,0};
 for(failure=1;failure<=4;failure++) {
  maps=unmaps=0;
  assert(__hwfence_regs_map(&dev)==-ENOMEM);
  assert(maps==failure && unmaps==failure-1 && !live && !dev.hwfence_mapped);
 }
 failure=0;maps=unmaps=0;
 assert(!__hwfence_regs_map(&dev) && maps==4 && dev.hwfence_mapped==15);
 assert(__hwfence_regs_map(&dev)==-EBUSY && maps==4);
 assert(!__hwfence_regs_unmap(&dev) && unmaps==4 && !live);
 assert(!__hwfence_regs_unmap(&dev) && unmaps==4);
 res.reg_mappings.hwmutex_phyaddr=0;
 assert(!__hwfence_regs_map(&dev) && dev.hwfence_mapped==13 && live==13);
 short_unmap=true;
 assert(__hwfence_regs_unmap(&dev)==-EIO && dev.hwfence_mapped==13);
 short_unmap=false;
 assert(!__hwfence_regs_unmap(&dev) && !live);
 missing=true;
 assert(__hwfence_regs_map(&dev)==-EINVAL);
 assert(!__hwfence_regs_unmap(&dev));
}

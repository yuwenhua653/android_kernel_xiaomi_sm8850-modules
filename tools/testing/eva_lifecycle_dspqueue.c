#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint64_t dma_addr_t;
typedef uint64_t phys_addr_t;
#define GFP_KERNEL 0
#define PAGE_SIZE 4096
#define SZ_1M (1024*1024)
#define QUEUE_SIZE (3*4096+256)
#define ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define IS_ALIGNED(n,a) (!((n)&((a)-1)))
#define U32_MAX UINT32_MAX
#define U64_MAX UINT64_MAX
#define DMA_BIDIRECTIONAL 0
#define DMA_ATTR_SKIP_CPU_SYNC 1
#define SMEM_CDSP 4
#define CVP_IFACEQ_NUMQ 3
#define CVP_IFACEQ_TABLE_SIZE 256
#define CVP_IFACEQ_QUEUE_SIZE 4096
#define CVP_SW_DBG_BUF_ENABLED 1
#define dprintk(...) ((void)0)
struct device {int id;};
struct scatterlist {unsigned length;uint64_t phys,dma;unsigned dma_len;};
struct sg_table {struct scatterlist *sgl;unsigned nents,orig_nents;};
struct context_bank_info {struct device *dev;void *domain;};
struct msm_cvp_smem {void *kvaddr;u32 device_addr,size;dma_addr_t dma_handle;struct {struct sg_table *table;struct context_bank_info *cb_info;} mapping_info;};
struct cvp_mem_addr {void *align_virtual_addr;u32 align_device_addr,mem_size;struct msm_cvp_smem mem_data;};
struct cvp_iface_q_info {void *q_hdr;struct cvp_mem_addr q_array;int hfi_lock;};
struct resources {struct {struct device *dev;} mem_cdsp;struct {int count;} qdss_addr_set;};
struct iris_hfi_device {struct resources *res;struct cvp_mem_addr dsp_iface_q_table,iface_q_table,sfr,qdss,sw_dbg_buf,mem_addr;phys_addr_t dsp_queue_phys;struct cvp_iface_q_info dsp_iface_queues[3],iface_queues[3];};
struct cvp_hfi_mem_map_table {u32 mem_map_num_entries,mem_map_table_base_addr;};
struct cvp_hfi_mem_map {u32 virtual_addr,physical_addr,size,attr;};
struct msm_cvp_core {struct {int dbg_lock;} kmd_dbg;};
static struct msm_cvp_core core;
static struct {struct msm_cvp_core *cvp_core;} driver={&core};
static typeof(driver) *cvp_driver=&driver;
static struct device alloc_dev={1},map_dev={2};
static struct context_bank_info cb={&map_dev,(void *)1};
static int fault,table_live,dma_live,sg_live,mapped,headers,map_calls,unmap_calls,freed,lock_destroyed,partial;
static uint64_t original_dma=0x123450000ULL;
static struct context_bank_info *msm_cvp_smem_get_context_bank(struct resources *r,int flags) {return fault==1?NULL:&cb;}
static void *kzalloc(size_t n,int f) {if(fault==2)return NULL;table_live++;return calloc(1,n);}
static void kfree(void *p) {assert(p && table_live==1);table_live--;free(p);}
static void *dma_alloc_coherent(struct device *d,size_t n,dma_addr_t *handle,int f)
{assert(d==&alloc_dev && n==SZ_1M);if(fault==3)return NULL;dma_live++;*handle=original_dma;return calloc(1,n);}
static void dma_free_coherent(struct device *d,size_t n,void *addr,dma_addr_t handle)
{assert(d==&alloc_dev && n==SZ_1M && handle==original_dma && dma_live==1 && !mapped && !sg_live);dma_live--;free(addr);}
static int dma_get_sgtable(struct device *d,struct sg_table *t,void *addr,dma_addr_t handle,size_t n)
{
 assert(d==&alloc_dev && dma_live && addr && handle==original_dma);
 if(fault==4)return -ENXIO;
 t->sgl=calloc(1,sizeof(*t->sgl));sg_live++;t->orig_nents=fault==5?2:1;
 t->sgl->length=fault==6?n-1:n;t->sgl->phys=fault==7?0:fault==8?0x400001:0x400000;return 0;
}
#define sg_phys(s) ((s)->phys)
#define sg_dma_address(s) ((s)->dma)
#define sg_dma_len(s) ((s)->dma_len)
static int dma_map_sgtable(struct device *d,struct sg_table *t,int dir,int attrs)
{
 assert(d==&map_dev && attrs==DMA_ATTR_SKIP_CPU_SYNC && sg_live);map_calls++;
 if(fault==9)return -EACCES;
 mapped=1;t->nents=fault==10?2:1;t->sgl->dma_len=fault==11?SZ_1M-1:SZ_1M;
 t->sgl->dma=fault==12?0:fault==13?0x800001:fault==14?0x100000000ULL:fault==15?0xfffff000:0x800000;
 return 0;
}
static void dma_unmap_sgtable(struct device *d,struct sg_table *t,int dir,int attrs)
{assert(d==&map_dev && mapped && t->sgl && attrs==DMA_ATTR_SKIP_CPU_SYNC);mapped=0;unmap_calls++;}
static void sg_free_table(struct sg_table *t) {assert(!mapped && sg_live==1);sg_live--;free(t->sgl);t->sgl=NULL;}
static void spin_lock_init(int *lock) {*lock=1;}
static void cvp_dsp_init_hfi_queue_hdr(struct iris_hfi_device *d) {assert(d->dsp_queue_phys==0x400000 && d->dsp_iface_q_table.mem_data.device_addr==0x800000);headers++;}
static size_t iommu_unmap(void *domain,u32 addr,u32 n) {assert(domain && n);return partial?n/2:n;}
static void __smem_free(struct iris_hfi_device *d,struct msm_cvp_smem *m)
{if(m->kvaddr){free(m->kvaddr);memset(m,0,sizeof(*m));freed++;}}
static void mutex_destroy(int *m) {assert(m==&core.kmd_dbg.dbg_lock && *m==1);*m=0;lock_destroyed++;}
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct resources res={.mem_cdsp={&alloc_dev}};struct iris_hfi_device d={.res=&res};
 for(fault=1;fault<=15;fault++) {
  int rc=__interface_dsp_queues_init(&d);assert(rc<0);
  assert(!dma_live && !sg_live && !table_live && !mapped && !d.dsp_queue_phys && !d.dsp_iface_q_table.align_virtual_addr);
 }
 fault=0;assert(!__interface_dsp_queues_init(&d));
 assert(d.dsp_queue_phys!=d.dsp_iface_q_table.mem_data.dma_handle && d.dsp_queue_phys!=d.dsp_iface_q_table.align_device_addr);
 int maps=map_calls;assert(!__interface_dsp_queues_init(&d) && maps==map_calls && headers==2);
 __interface_dsp_queues_release(&d);assert(!dma_live && !sg_live && !table_live && !mapped && !d.dsp_queue_phys);
 for(int i=0;i<3;i++)assert(!d.dsp_iface_queues[i].q_array.align_virtual_addr);
 int unmaps=unmap_calls;__interface_dsp_queues_release(&d);assert(unmaps==unmap_calls);
 assert(!__interface_dsp_queues_init(&d));
 d.iface_q_table.mem_data.kvaddr=d.iface_q_table.align_virtual_addr=calloc(1,64);
 d.sfr.mem_data.kvaddr=d.sfr.align_virtual_addr=calloc(1,64);
 d.sw_dbg_buf.mem_data.kvaddr=d.sw_dbg_buf.align_virtual_addr=calloc(1,64);core.kmd_dbg.dbg_lock=1;
 struct {struct cvp_hfi_mem_map_table hdr;struct cvp_hfi_mem_map map[2];} *q=calloc(1,sizeof(*q));
 q->map[0]=(struct cvp_hfi_mem_map){.virtual_addr=0x80001000,.size=4096};q->map[1]=(struct cvp_hfi_mem_map){.virtual_addr=0x80002000,.size=4096};
 res.qdss_addr_set.count=2;d.qdss.mem_data.kvaddr=d.qdss.align_virtual_addr=q;
 partial=1;assert(__interface_queues_release(&d)==-EIO && !freed && mapped && !lock_destroyed);
 assert(q->map[0].size==2048 && q->map[0].virtual_addr==0x80001800);
 partial=0;assert(!__interface_queues_release(&d) && freed==4 && lock_destroyed==1 && !mapped && !dma_live);
 assert(!__interface_queues_release(&d) && freed==4 && lock_destroyed==1);
 return 0;
}

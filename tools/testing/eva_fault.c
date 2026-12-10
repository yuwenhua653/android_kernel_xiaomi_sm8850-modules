#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>
#define GFP_KERNEL 0
#define CVP_CORE 0
#define CVP_ERR 0
#define NOTIFY_OK 1
#define dprintk(...) ((void)0)
#define DMA_BIT_MASK(n) ((n)==64?UINT64_MAX:UINT32_MAX)
#define IS_ERR_OR_NULL(p) (!(p))
#define PTR_ERR(p) ((void)(p),0)
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
typedef uint64_t u64;
typedef int spinlock_t;
static int locked;
#define spin_lock_init(p) (*(p)=0)
#define spin_lock_irqsave(p,f) do{(void)(p);(f)=0;assert(!locked);locked=1;}while(0)
#define spin_unlock_irqrestore(p,f) do{(void)(p);(void)(f);assert(locked);locked=0;}while(0)
struct work_struct { void (*fn)(struct work_struct *); bool queued; };
struct notifier_block { int (*notifier_call)(struct notifier_block *,unsigned long,void *); };
struct bus_type { int dummy; } bus;
struct device { struct bus_type *bus; struct { unsigned size; uint64_t mask; } *dma_parms; };
struct iommu_domain { int dummy; } domain;
struct context_bank_info { struct device *dev; struct iommu_domain *domain; struct cvp_fault_observer *fault_observer; };
struct msm_cvp_core { int dummy; } core;
struct msm_cvp_platform_resources { int dummy; };
static bool atomic_context,fail_alloc,fail_action,inject;
static int register_error, registered, unregisters, cancels, segment_writes, handled;
static unsigned long seen_flags;
static u64 seen_iova;
static struct notifier_block *active;
static void (*release_action)(void *);
static void *release_data,*allocations[16];
static unsigned allocations_count;
static void *devm_kzalloc(struct device *dev,size_t size,int flags) { (void)dev;(void)flags;if(fail_alloc)return NULL;void *p=calloc(1,size);assert(p);allocations[allocations_count++]=p;return p; }
static void dma_set_max_seg_size(struct device *d,unsigned n) {assert(d->dma_parms);d->dma_parms->size=n;segment_writes++;}
static void dma_set_seg_boundary(struct device *d,unsigned long n) {assert(d->dma_parms);d->dma_parms->mask=n;segment_writes++;}
#define INIT_WORK(w,f) ((w)->fn=(f))
static void schedule_work(struct work_struct *w) {assert(w->fn);w->queued=true;}
static void cancel_work_sync(struct work_struct *w) {assert(!registered);cancels++;w->queued=false;}
static int qcom_smmu_register_fault_notifier(struct iommu_domain *d,struct notifier_block *nb) {assert(d==&domain);if(register_error)return register_error;active=nb;registered=1;return 0;}
static void qcom_smmu_unregister_fault_notifier(struct iommu_domain *d,struct notifier_block *nb) {assert(d==&domain && active==nb && registered);registered=0;unregisters++;}
static int devm_add_action_or_reset(struct device *d,void (*fn)(void *),void *arg) { (void)d;if(fail_action){fn(arg);return -ENOMEM;}release_action=fn;release_data=arg;return 0; }
static int msm_cvp_smmu_fault_handler(struct iommu_domain *d,struct device *dev,unsigned long iova,int flags,void *token) {
 assert(d==&domain && dev && token==&core && !atomic_context && !locked);
 seen_iova=iova;seen_flags=flags;handled++;
 if(inject){u64 next=0x200000001ULL;inject=false;atomic_context=true;active->notifier_call(active,8,&next);atomic_context=false;}
 return -ENOSYS;
}
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct device dev={.bus=&bus};struct context_bank_info cb={.dev=&dev,.domain=&domain};struct msm_cvp_platform_resources res={0};
 fail_alloc=true;assert(msm_cvp_setup_context_bank(&res,&cb,&dev)==-ENOMEM);assert(!segment_writes);
 fail_alloc=false;assert(!msm_cvp_setup_context_bank(&res,&cb,&dev));assert(segment_writes==2 && dev.dma_parms->size==UINT32_MAX && dev.dma_parms->mask==UINT64_MAX);
 fail_alloc=true;assert(cvp_fault_observer_register(&cb,&core)==-ENOMEM && !registered);
 fail_alloc=false;register_error=-EOPNOTSUPP;assert(cvp_fault_observer_register(&cb,&core)==-EOPNOTSUPP && !registered && !unregisters);
 register_error=0;fail_action=true;assert(cvp_fault_observer_register(&cb,&core)==-ENOMEM);assert(!registered && unregisters==1 && cancels==1);
 fail_action=false;assert(!cvp_fault_observer_register(&cb,&core));
 struct cvp_fault_observer *o=release_data;u64 a=0x100000001ULL,b=0x100000002ULL;
 atomic_context=true;assert(active->notifier_call(active,2,&a)==NOTIFY_OK);active->notifier_call(active,4,&b);atomic_context=false;
 assert(!handled && o->work.queued);o->work.fn(&o->work);assert(handled==1 && seen_iova==b && seen_flags==4);
 inject=true;atomic_context=true;active->notifier_call(active,4,&b);atomic_context=false;o->work.fn(&o->work);assert(handled==3 && seen_iova==0x200000001ULL && seen_flags==8);
 atomic_context=true;active->notifier_call(active,1,&a);atomic_context=false;release_action(o);assert(!registered && unregisters==2 && cancels==2 && !o->work.queued);
 release_action(o);assert(unregisters==2 && cancels==2);
 for(unsigned i=0;i<allocations_count;i++)free(allocations[i]);
}

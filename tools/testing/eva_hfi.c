#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#define GFP_KERNEL 0
#define VM_TRUSTED 1
#define VM_PRIMARY 2
#define EVA_PRIMARY_VM_ONLY 1
#define TCSR_REG_BASE 20
#define TCSR_REG_SIZE 4
#define IRQF_TRIGGER_HIGH 1
#define dprintk(...) ((void)0)
#define unlikely(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
typedef unsigned char u8;
struct platform_device {int dev;};
struct cvp_hal_data {int irq,irq_wd,firmware_base;void *register_base,*tcsr_reg_base,*gcc_reg_base;int register_size,gcc_reg_size;};
struct msm_cvp_platform_resources {int firmware_base,register_base,register_size,irq,irq_wd,gcc_reg_base,gcc_reg_size;struct platform_device *pdev;};
struct iris_hfi_device {bool removing;struct cvp_hal_data *cvp_hal_data;int cvp_workq,iris_pm_workq,lock;void *response_pkt,*raw_packet;};
static struct {int vm_id;} vm_manager;
struct msm_cvp_core { struct {int vm_id;} *platform_data; };
static int fault_step,step,live_allocs,main_irq,wd_irq,wd_cancelled,pm_cancelled,queues_destroyed,lock_destroyed;
static int iris_hfi_wd_work,iris_hfi_pm_work;
static struct iris_hfi_device *current;
static int __check_core_registered(struct iris_hfi_device *d,int fw,u8 *reg,int size,int irq) {(void)d;(void)fw;(void)reg;(void)size;(void)irq;return 1;}
static void *kzalloc(size_t n,int flags) {(void)flags;if(++step==fault_step)return NULL;live_allocs++;return calloc(1,n);}
static void *devm_ioremap(int *dev,int addr,int size) {(void)dev;(void)addr;(void)size;if(++step==fault_step)return NULL;return (void *)(uintptr_t)0x1000;}
static int cvp_hfi_isr,iris_hfi_core_work_handler,iris_hfi_isr_wd;
static int request_threaded_irq(int irq,int top,int thread,int flags,const char *name,void *dev)
{(void)irq;(void)top;(void)thread;(void)flags;(void)name;assert(dev==current);if(++step==fault_step)return -EBUSY;main_irq=1;return 0;}
static int request_irq(int irq,int top,int flags,const char *name,void *dev)
{(void)irq;(void)top;(void)flags;(void)name;assert(dev==current && main_irq);if(++step==fault_step)return -ENOSPC;wd_irq=1;return 0;}
static void disable_irq_nosync(int irq) {assert(irq==7 && main_irq);}
static void disable_irq(int irq) {assert(current->removing);assert((irq==7 && main_irq)||(irq==8 && wd_irq));}
static void cancel_work_sync(int *work) {assert(work==&iris_hfi_wd_work && current->removing && main_irq && wd_irq);wd_cancelled++;}
static void free_irq(int irq,void *dev) {assert(dev==current);if(irq==8){assert(wd_irq && wd_cancelled);wd_irq=0;}else{assert(irq==7 && main_irq);main_irq=0;}}
static void destroy_workqueue(int q) {assert(!main_irq && !wd_irq && !lock_destroyed);if(q==2)assert(pm_cancelled);queues_destroyed++;}
static void cancel_delayed_work_sync(int *w) {assert(w==&iris_hfi_pm_work && queues_destroyed==1 && !lock_destroyed);pm_cancelled++;}
static void mutex_destroy(int *m) {assert(m==&current->lock && queues_destroyed==2 && pm_cancelled);lock_destroyed++;}
static void kfree(void *p) {if(p){live_allocs--;free(p);}}
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct msm_cvp_core core={0};
 assert(msm_cvp_vm_start(NULL)==-EINVAL && msm_cvp_vm_start(&core)==-EINVAL);
 __typeof__(*core.platform_data) platform={.vm_id=VM_TRUSTED};core.platform_data=&platform;
 assert(msm_cvp_vm_start(&core)==-EOPNOTSUPP);
 platform.vm_id=VM_PRIMARY;assert(!msm_cvp_vm_start(&core) && vm_manager.vm_id==VM_PRIMARY);
 struct platform_device p={0};struct msm_cvp_platform_resources res={.pdev=&p,.register_base=1,.register_size=4,.irq=7,.irq_wd=8};
 /* Steps: HAL allocation, register mapping, optional TCSR, main IRQ, WD IRQ. */
 for(int f=1;f<=5;f++) {
  struct iris_hfi_device dev={0};current=&dev;step=0;fault_step=f;
  int rc=msm_cvp_vm_init_reg_and_irq(&dev,&res);
  if(f==3) { /* TCSR remains optional in the production driver. */
   assert(!rc && dev.cvp_hal_data);wd_cancelled=1;free_irq(8,&dev);free_irq(7,&dev);kfree(dev.cvp_hal_data);wd_cancelled=0;
  } else {assert(rc==(f<=2?-ENOMEM:f==4?-EBUSY:-ENOSPC));assert(!dev.cvp_hal_data);}
  assert(!live_allocs && !main_irq && !wd_irq);
 }
 struct iris_hfi_device *dev=calloc(1,sizeof(*dev));live_allocs++;current=dev;fault_step=0;step=0;
 assert(!msm_cvp_vm_init_reg_and_irq(dev,&res));dev->cvp_workq=1;dev->iris_pm_workq=2;
 dev->response_pkt=calloc(1,4);dev->raw_packet=calloc(1,4);live_allocs+=2;
 cvp_iris_hfi_delete_device(dev);assert(!live_allocs && !main_irq && !wd_irq && lock_destroyed==1 && queues_destroyed==2);
 cvp_iris_hfi_delete_device(NULL);
 return 0;
}

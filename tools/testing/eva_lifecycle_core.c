/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
typedef uint32_t u32;
#define GFP_KERNEL 0
#define CVP_POWER_TURBO 1
#define IRIS_STATE_INIT 1
#define IRIS_STATE_DEINIT 0
#define CVP_MMAP_ADDR 1
#define CVP_VERSION_INFO 2
#define TZ_SUBSYS_STATE_SUSPEND 0
#define DEV_PM_QOS_RESUME_LATENCY 0
#define dprintk(...) ((void)0)
#define CVPKERNEL_ATRACE_BEGIN(...) ((void)0)
#define CVPKERNEL_ATRACE_END(...) ((void)0)
#define cvp_register_va_md_region() ((void)0)
#define add_va_node_to_list(...) ((void)0)
#define add_queue_header_to_va_md_list(...) ((void)0)
#define add_hfi_queue_to_va_md_list(...) ((void)0)
#define call_hfi_pkt_op(d,op,...) packet_##op()
#define list_for_each_entry_safe(s,n,h,m) for((s)=(h)->first;(s) && ((n)=NULL,1);(s)=(n))
struct cvp_hal_session { int list; void *device; };
struct device { struct device *parent; };
struct platform_device { struct device dev; };
struct dev_pm_qos_request { int dummy; };
struct resources {
 struct platform_device *pdev;
 bool use_non_secure_pil;
 unsigned long firmware_base;
 u32 ipcc_reg_base_iova;
 struct { struct dev_pm_qos_request *pm_qos_hdls; u32 silver_count; u32 *silver_cores; } pm_qos;
};
struct cvp_bus_vote_data { int power_mode; };
struct iris_hfi_device {
 struct resources *res;
 struct { struct { int cookie; } fw; } resources;
 struct { struct cvp_bus_vote_data *data; int data_count; } bus_vote;
 struct { struct cvp_hal_session *first; } sess_head;
 bool resources_initialized,power_enabled,reg_dumped,lifetime_ref;
 unsigned hwfence_mapped,version,global_pm_qos_latency_us;
 int lock,state;
 void *mmrm_cvp;
};
struct cvp_hfi_cmd_sys_init_packet { int dummy; };
struct cvp_hfi_cmd_sys_get_property_packet { int dummy; };
static int fault,pas_error,dsp_error,mmrm_error,resume_error,refs,ref_error,queue_error;
#define THIS_MODULE 0
static bool try_module_get(int module) {if(ref_error)return false;refs++;return true;}
static void module_put(int module) {assert(refs==1);refs--;}
static int awake,pas_calls,poweroffs,deinits,queue_releases,unmaps,sends,deregisters,cancelled;
static int iris_hfi_pm_work,msm_cvp_fw_debug;
static bool msm_cvp_mmrm_enabled=true;
static struct iris_hfi_device *current_dev;
static void *kzalloc(size_t n,int flags) { return calloc(1,n); }
static void *kcalloc(size_t n,size_t s,int flags) { return calloc(n,s); }
static void kfree(void *p) { free(p); }
static void pm_stay_awake(struct device *d) { ++awake; }
static void pm_relax(struct device *d) { --awake;assert(!awake); }
static void mutex_lock(int *m) { assert(!*m);*m=1; }
static void mutex_unlock(int *m) { assert(*m);*m=0; }
static int __hwfence_regs_map(struct iris_hfi_device *d) { if(fault==1)return -EIO;d->hwfence_mapped=15;return 0; }
static int __hwfence_regs_unmap(struct iris_hfi_device *d) { assert(!d->resources.fw.cookie);d->hwfence_mapped=0;++unmaps;return 0; }
static int __power_on_init(struct iris_hfi_device *d) { if(fault==2)return -EIO;d->resources_initialized=true;d->power_enabled=true;return 0; }
static int cvp_synx_recover(void) { return fault==3?-EIO:0; }
static int msm_cvp_mmrm_register(struct iris_hfi_device *d) { if(fault==4)return -EIO;d->mmrm_cvp=(void *)1;return 0; }
static int msm_cvp_mmrm_deregister(struct iris_hfi_device *d) { assert(d->resources_initialized);++deregisters;if(mmrm_error)return mmrm_error;d->mmrm_cvp=NULL;return 0; }
static void __set_state(struct iris_hfi_device *d,int state) { d->state=state; }
static int __interface_queues_init(struct iris_hfi_device *d) { return fault==5?-ENOMEM:0; }
static int msm_cvp_map_ipcc_regs(u32 *addr) { if(fault==6)return -EIO;*addr=0x1000;current_dev->res->ipcc_reg_base_iova=*addr;return 0; }
static int msm_cvp_unmap_ipcc_regs(u32 addr) { assert(addr==current_dev->res->ipcc_reg_base_iova);assert(!current_dev->resources.fw.cookie);current_dev->res->ipcc_reg_base_iova=0;return 0; }
static void __write_register(struct iris_hfi_device *d,int reg,u32 value) { assert(d->power_enabled); }
static int __read_register(struct iris_hfi_device *d,int reg) { assert(d->power_enabled);return 1; }
static int load_cvp_fw_impl(struct iris_hfi_device *d) { if(fault==7)return -ENOENT;d->resources.fw.cookie=18;return 0; }
static int unload_cvp_fw_impl(struct iris_hfi_device *d) { assert(d->lock);if(!d->resources.fw.cookie)return 0;++pas_calls;if(pas_error)return pas_error;d->resources.fw.cookie=0;return 0; }
static int __boot_firmware(struct iris_hfi_device *d) { return fault==8?-EIO:0; }
static int packet_sys_init(void) { return fault==9?-EIO:0; }
static int packet_sys_image_version(void) { return 0; }
static int __iface_cmdq_write(struct iris_hfi_device *d,void *p) { return fault==10?-EIO:0; }
static void __sys_set_debug(struct iris_hfi_device *d,int debug) {}
static void __enable_subcaches(struct iris_hfi_device *d) {}
static void __set_subcaches(struct iris_hfi_device *d) {}
static void __set_ubwc_config(struct iris_hfi_device *d) {}
static void __sys_set_idle_indicator(struct iris_hfi_device *d,bool on) {}
static bool cpu_possible(u32 cpu) { return true; }
static void *get_cpu_device(u32 cpu) { return NULL; }
static int dev_pm_qos_add_request(void *d,struct dev_pm_qos_request *q,int type,u32 latency) { return 0; }
static bool dev_pm_qos_request_active(struct dev_pm_qos_request *q) { return true; }
static void dev_pm_qos_remove_request(struct dev_pm_qos_request *q) {}
static void cvp_dsp_send_hfi_queue(void) { ++sends; }
static void cancel_delayed_work(int *work) { ++cancelled; }
static int __interface_queues_release(struct iris_hfi_device *d) { assert(!d->resources.fw.cookie);++queue_releases;return queue_error; }
static void __disable_subcaches(struct iris_hfi_device *d) { assert(!d->resources.fw.cookie); }
static void power_off_iris2(struct iris_hfi_device *d) { assert(!d->resources.fw.cookie);d->power_enabled=false;++poweroffs; }
static void __deinit_resources(struct iris_hfi_device *d) { assert(!d->power_enabled && !d->mmrm_cvp);free(d->bus_vote.data);d->bus_vote.data=NULL;d->resources_initialized=false;++deinits; }
static int __resume(struct iris_hfi_device *d) { assert(d->resources.fw.cookie);return resume_error; }
static int __tzbsp_set_cvp_state(int state) { return 0; }
static int __dsp_shutdown(struct iris_hfi_device *d) { return dsp_error; }
static void list_del(int *list) {}
/* PRODUCTION FUNCTIONS */
static void reset(struct iris_hfi_device *d,struct resources *res) {
 assert(!d->bus_vote.data && !refs && !d->lifetime_ref);
 *d=(struct iris_hfi_device){.res=res};res->ipcc_reg_base_iova=0;current_dev=d;
 pas_error=dsp_error=mmrm_error=resume_error=queue_error=ref_error=0;
 pas_calls=poweroffs=deinits=queue_releases=unmaps=sends=deregisters=cancelled=0;
}
int main(void) {
 struct platform_device p={};struct resources res={.pdev=&p};
 struct iris_hfi_device d={};current_dev=&d;
 for(fault=1;fault<=10;fault++) {
  reset(&d,&res);
  assert(iris_hfi_core_init(&d)<0);
  assert(!refs && !d.lifetime_ref && !awake && !d.lock && !d.resources_initialized && !d.power_enabled && !d.resources.fw.cookie && !d.hwfence_mapped && !res.ipcc_reg_base_iova && !d.bus_vote.data && !d.mmrm_cvp && !sends);
 }
 reset(&d,&res);fault=8;pas_error=-EIO;
 assert(iris_hfi_core_init(&d)==-EIO && d.resources.fw.cookie==18);
 assert(d.resources_initialized && d.power_enabled && d.hwfence_mapped && res.ipcc_reg_base_iova && d.mmrm_cvp);
 assert(refs==1 && d.lifetime_ref && !poweroffs && !deinits && !queue_releases && !unmaps);
 assert(iris_hfi_core_init(&d)==-EBUSY && pas_calls==1);
 pas_error=0;fault=0;
 assert(!iris_hfi_core_release(&d) && !d.resources.fw.cookie && !d.resources_initialized && !d.power_enabled && !d.mmrm_cvp && !d.hwfence_mapped && !res.ipcc_reg_base_iova);
 reset(&d,&res);assert(!iris_hfi_core_init(&d));
 dsp_error=-ETIMEDOUT;
 assert(iris_hfi_core_release(&d)==-ETIMEDOUT && !pas_calls && !poweroffs && !deinits && !unmaps);
 dsp_error=0;mmrm_error=-EBUSY;
 assert(iris_hfi_core_release(&d)==-EBUSY && !d.resources.fw.cookie && !d.power_enabled && d.resources_initialized && d.mmrm_cvp && !deinits && !unmaps);
 mmrm_error=0;
 assert(!iris_hfi_core_release(&d) && !d.resources_initialized && !d.mmrm_cvp && !d.hwfence_mapped && !res.ipcc_reg_base_iova);
 assert(!iris_hfi_core_release(&d));
 reset(&d,&res);assert(!iris_hfi_core_init(&d));
 resume_error=-EIO;
 assert(iris_hfi_core_release(&d)==-EIO && !pas_calls && d.resources_initialized && d.state==IRIS_STATE_INIT);
 resume_error=0;assert(!iris_hfi_core_release(&d));
 reset(&d,&res);ref_error=1;assert(iris_hfi_core_init(&d)==-ENODEV && !refs);
 reset(&d,&res);assert(!iris_hfi_core_init(&d));queue_error=-EIO;
 assert(iris_hfi_core_release(&d)==-EIO && refs==1 && d.lifetime_ref && d.resources_initialized);
 queue_error=0;assert(!iris_hfi_core_release(&d) && !refs);
}

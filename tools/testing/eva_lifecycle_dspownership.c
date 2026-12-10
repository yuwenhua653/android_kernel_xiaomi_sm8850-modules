/* Exercise real DSP assignment/shutdown/publication with injected failures. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define BIT(n) (1ULL << (n))
#define VMID_HLOS 3
#define VMID_CDSP_Q6 30
#define PERM_READ 1
#define PERM_WRITE 2
#define PERM_EXEC 4
#define DSP_VM_NUM 2
#define HLOS_VM_NUM 1
#define dprintk(...) ((void)0)
typedef uint64_t phys_addr_t;
enum {DSP_INVALID, DSP_UNINIT, DSP_PROBED, DSP_READY, DSP_SUSPEND, DSP_INACTIVE};
enum {CPU2DSP_SUCCESS, CPU2DSP_EFAIL, CPU2DSP_EFATAL, CPU2DSP_EUNAVAILABLE,
      CPU2DSP_EINVALSTATE, CPU2DSP_EUNSUPPORTED};
enum {CPU2DSP_SHUTDOWN=3, IRIS_STATE_DEINIT=0, IRIS_STATE_INIT=1};
struct mutex {int held;};
static void mutex_lock(struct mutex *m) {assert(!m->held);m->held=1;}
static void mutex_unlock(struct mutex *m) {assert(m->held);m->held=0;}
struct qcom_scm_vmperm {int vmid,perm;};
struct cvp_dsp_apps {struct mutex tx_lock;int state;bool hyp_assigned,initialized;uint64_t addr;uint32_t size;};
struct cvp_dsp_cmd_msg {int type;uint32_t reserved[6];};
struct cvp_dsp_rsp_msg {int type,ret,dsp_state;};
struct iris_hfi_device {
 struct mutex lock;int state;phys_addr_t dsp_queue_phys;
 struct {void *align_virtual_addr;struct {uint64_t dma_handle;uint32_t size;} mem_data;} dsp_iface_q_table;
};
struct ops {struct iris_hfi_device *hfi_device_data;};
struct msm_cvp_core {struct ops *dev_ops;};
static struct {struct msm_cvp_core *cvp_core;} driver;
static typeof(driver) *cvp_driver=&driver;
static struct cvp_dsp_apps gfa_cv;
static int assign_calls,reclaim_calls,assign_error,reclaim_error,send_calls,send_error,response,headers;
static int qcom_scm_assign_mem(uint64_t addr,uint32_t size,uint64_t *owners,
 struct qcom_scm_vmperm *perms,int n)
{
 assert(gfa_cv.tx_lock.held && addr && size);
 assert(perms[0].vmid==VMID_HLOS && perms[0].perm==7);
 if(n==2) {assert(*owners==BIT(VMID_HLOS));assert(perms[1].vmid==VMID_CDSP_Q6 && perms[1].perm==7);assign_calls++;return assign_error;}
 assert(n==1 && *owners==(BIT(VMID_HLOS)|BIT(VMID_CDSP_Q6)));
 assert(addr==gfa_cv.addr && size==gfa_cv.size);reclaim_calls++;return reclaim_error;
}
static int cvp_dsp_send_cmd_sync(struct cvp_dsp_cmd_msg *cmd,uint32_t size,struct cvp_dsp_rsp_msg *rsp)
{
 assert(gfa_cv.tx_lock.held && cmd->type==CPU2DSP_SHUTDOWN && size==sizeof(*cmd));
 for(unsigned i=0;i<6;i++)assert(cmd->reserved[i]==0);
 send_calls++;rsp->ret=response;return send_error;
}
static int cvp_dsp_send_cmd_hfi_queue(phys_addr_t *addr,uint32_t size,struct cvp_dsp_rsp_msg *rsp)
{assert(gfa_cv.tx_lock.held && (uintptr_t)addr==gfa_cv.addr && size==gfa_cv.size);send_calls++;rsp->ret=response;return send_error;}
static int cvp_reinit_dsp(void) {return -EIO;}
static void cvp_dsp_init_hfi_queue_hdr(struct iris_hfi_device *d) {assert(d->lock.held);headers++;}
/* PRODUCTION FUNCTIONS */
static void reset(int state,bool owned)
{
 memset(&gfa_cv,0,sizeof(gfa_cv));gfa_cv.initialized=true;gfa_cv.state=state;gfa_cv.hyp_assigned=owned;
 if(owned){gfa_cv.addr=0x400000;gfa_cv.size=0x100000;}
 assign_calls=reclaim_calls=assign_error=reclaim_error=send_calls=send_error=response=headers=0;
}
int main(void)
{
 reset(DSP_READY,true);send_error=-ETIMEDOUT;
 assert(cvp_dsp_shutdown()==-ETIMEDOUT && gfa_cv.state==DSP_READY && gfa_cv.hyp_assigned && !reclaim_calls);
 send_error=0;response=CPU2DSP_EFAIL;
 assert(cvp_dsp_shutdown()==-EIO && gfa_cv.state==DSP_READY && gfa_cv.hyp_assigned && !reclaim_calls);
 response=0;reclaim_error=-EBUSY;
 assert(cvp_dsp_shutdown()==-EBUSY && gfa_cv.state==DSP_INACTIVE && gfa_cv.hyp_assigned);
 int sent=send_calls;reclaim_error=0;
 assert(!cvp_dsp_shutdown() && !gfa_cv.hyp_assigned && !gfa_cv.addr && !gfa_cv.size && send_calls==sent);
 assert(!cvp_dsp_shutdown() && reclaim_calls==2 && send_calls==sent);
 reset(DSP_INVALID,true);assert(cvp_dsp_shutdown()==-EIO && !reclaim_calls && !send_calls);
 reset(DSP_INVALID,false);assert(!cvp_dsp_shutdown() && !send_calls);
 reset(DSP_UNINIT,true);assert(!cvp_dsp_shutdown() && reclaim_calls==1 && !send_calls);
 reset(DSP_PROBED,false);assert(!cvp_dsp_shutdown() && gfa_cv.state==DSP_INACTIVE && !send_calls);
 reset(DSP_PROBED,false);mutex_lock(&gfa_cv.tx_lock);
 assert(cvp_hyp_assign_to_dsp(0,4096)==-EINVAL && cvp_hyp_assign_to_dsp(4096,0)==-EINVAL && !assign_calls);
 assign_error=-EACCES;assert(cvp_hyp_assign_to_dsp(0x400000,0x100000)==-EACCES && !gfa_cv.hyp_assigned);
 assign_error=0;assert(!cvp_hyp_assign_to_dsp(0x400000,0x100000));
 assert(!cvp_hyp_assign_to_dsp(0x400000,0x100000) && assign_calls==2);
 assert(cvp_hyp_assign_to_dsp(0x800000,0x100000)==-EBUSY && assign_calls==2);
 assert(cvp_hyp_assign_to_dsp(0x400000,0x200000)==-EBUSY && assign_calls==2);
 mutex_unlock(&gfa_cv.tx_lock);
 struct iris_hfi_device dev={.state=IRIS_STATE_DEINIT,.dsp_queue_phys=0x400000,.dsp_iface_q_table={.align_virtual_addr=&dev,.mem_data={0x400000,0x100000}}};
 struct ops ops={&dev};struct msm_cvp_core core={&ops};driver.cvp_core=&core;
 reset(DSP_PROBED,false);cvp_dsp_send_hfi_queue();assert(!assign_calls && !send_calls && !headers && gfa_cv.state==DSP_PROBED);
 dev.state=IRIS_STATE_INIT;response=CPU2DSP_EFAIL;cvp_dsp_send_hfi_queue();assert(assign_calls==1 && send_calls==1 && gfa_cv.state!=DSP_READY);
 response=0;cvp_dsp_send_hfi_queue();assert(assign_calls==1 && send_calls==2 && gfa_cv.state==DSP_READY);
 assert(!cvp_dsp_shutdown());dev.state=IRIS_STATE_DEINIT;sent=send_calls;
 cvp_dsp_send_hfi_queue();assert(send_calls==sent && !gfa_cv.hyp_assigned);
 return 0;
}

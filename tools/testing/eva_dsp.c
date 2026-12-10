/* Fault-injection providers for the extracted production DSP functions. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define CPU2DSP_MAX_CMD 8
#define CVP_DSP_MAX_CMD 32
#define CVP_INVALID_RPMSG_TYPE 0xBADDFACEU
#define CVP_FASTRPC_DRIVER_NAME_SIZE 16
#define MAX_FASTRPC_DRIVER_NUM 8
#define CVP_DSP_RESPONSE_TIMEOUT 600
#define DRIVER_NAME_AVAILABLE 1
#define DSP_INVALID 0
#define DSP_UNINIT 1
#define DSP_PROBED 2
#define CVP_DBG_DUMP 0
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define IS_ERR(p) ((uintptr_t)(p) > (uintptr_t)-4096)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define dprintk(...) ((void)0)
typedef uint32_t u32;
struct mutex { int live; };
struct completion { int done; };
struct task_struct { int refs, stopped; };
struct rpmsg_device { int unused; };
struct cvp_dsp_cmd_header { uint32_t type,ver,len; } __attribute__((packed));
struct cvp_dsp_rsp_msg { uint32_t type; int32_t ret; uint32_t dsp_state,reserved[4]; } __attribute__((packed));
/* Payloads differ intentionally; the tests exercise type/version/size routing. */
struct cvp_dsp2cpu_cmd { uint32_t type,ver,len,payload[20]; } __attribute__((packed));
struct cvp_dsp2cpu_cmd_v2 { struct cvp_dsp_cmd_header header;uint32_t payload[40]; } __attribute__((packed));
struct cvp_dsp_cmd_msg { uint32_t type; };
struct cvp_dsp_apps {
 struct mutex tx_lock,rx_lock,driver_name_lock;
 struct { struct mutex lock; } fastrpc_driver_list;
 struct {int status;char name[16];} cvp_fastrpc_name[8];
 struct completion completions[9];
 struct cvp_dsp_cmd_header pending_dsp2cpu_cmd_header;
 struct cvp_dsp2cpu_cmd pending_dsp2cpu_cmd;
 struct cvp_dsp2cpu_cmd_v2 pending_dsp2cpu_cmd_v2;
 struct cvp_dsp_rsp_msg pending_dsp2cpu_rsp;
 struct task_struct *dsp_thread;
 struct rpmsg_device *chan;
 int state;bool hyp_assigned,initialized,stopping;
};
static struct cvp_dsp_apps gfa_cv;
static struct task_struct task;
static int cvp_dsp_rpmsg_client, fail_create,fail_register,registered,stops,wakes,task_puts;
static bool shutdown_during_wait;
static int sent;
static void mutex_init(struct mutex *m) {assert(!m->live);m->live=1;}
static void mutex_lock(struct mutex *m) {assert(m->live);}
static void mutex_unlock(struct mutex *m) {assert(m->live);}
static void mutex_destroy(struct mutex *m) {assert(m->live && !registered);m->live=0;}
#define INIT_MSM_CVP_LIST(p) mutex_init(&(p)->lock)
#define DEINIT_MSM_CVP_LIST(p) mutex_destroy(&(p)->lock)
static void init_completion(struct completion *c) {c->done=0;}
static void complete(struct completion *c) {c->done++;}
static void complete_all(struct completion *c) {assert(gfa_cv.stopping);c->done=100;}
static void add_va_node_to_list(int a,void *b,size_t c,const char *d,bool e) {(void)a;(void)b;(void)c;(void)d;(void)e;}
static int cvp_dsp_thread(void *p) {(void)p;return 0;}
static struct task_struct *kthread_create(int (*fn)(void *),void *p,const char *name)
{assert(fn==cvp_dsp_thread && p==&gfa_cv && !strcmp(name,"cvp-dsp-thread"));return fail_create?(void *)(intptr_t)-ENOMEM:&task;}
static void get_task_struct(struct task_struct *t) {assert(t==&task && !t->refs);t->refs++;}
static void put_task_struct(struct task_struct *t) {assert(t==&task && t->refs==1 && t->stopped);t->refs--;task_puts++;}
static int kthread_stop(struct task_struct *t) {
 assert(t==&task && t->refs==1 && gfa_cv.tx_lock.live);
 if(gfa_cv.initialized) {assert(registered && gfa_cv.stopping);for(int i=0;i<9;i++)assert(gfa_cv.completions[i].done==100);}
 t->stopped=1;stops++;return 0;
}
static int register_rpmsg_driver(int *d) {
 assert(d==&cvp_dsp_rpmsg_client && task.refs==1 && !wakes && gfa_cv.state==DSP_UNINIT);
 static const char *const expected[] = {
  "qcom,fastcv0", "qcom,fastcv1", "qcom,fastcv2", "qcom,fastcv3",
  "qcom,fastcv4", "qcom,fastcv5", "qcom,fastcv6", "qcom,fastcv7"
 };
 for (int i=0;i<MAX_FASTRPC_DRIVER_NUM;i++) {
  assert(gfa_cv.cvp_fastrpc_name[i].status==DRIVER_NAME_AVAILABLE);
  assert(!strcmp(gfa_cv.cvp_fastrpc_name[i].name,expected[i]));
 }

 if(fail_register)return -ENODEV;
 registered=1;gfa_cv.state=DSP_PROBED;complete(&gfa_cv.completions[8]);return 0;
}
static void unregister_rpmsg_driver(int *d) {
 assert(d==&cvp_dsp_rpmsg_client && registered && task.stopped && !task.refs);
 assert(gfa_cv.tx_lock.live && gfa_cv.rx_lock.live && gfa_cv.fastrpc_driver_list.lock.live);
 assert(gfa_cv.pending_dsp2cpu_cmd_header.type==CVP_INVALID_RPMSG_TYPE);registered=0;
}
static void wake_up_process(struct task_struct *t) {assert(t==&task && registered && gfa_cv.initialized && gfa_cv.state==DSP_PROBED);wakes++;}
static int cvp_dsp_send_cmd(struct cvp_dsp_cmd_msg *cmd,uint32_t len) {(void)cmd;(void)len;sent++;return 0;}
static int msecs_to_jiffies(int n) {return n;}
static int wait_for_completion_timeout(struct completion *c,int timeout) {(void)c;(void)timeout;if(shutdown_during_wait)gfa_cv.stopping=true;return 1;}
/* PRODUCTION FUNCTIONS */
static void reset(void) {memset(&gfa_cv,0,sizeof(gfa_cv));memset(&task,0,sizeof(task));registered=stops=wakes=task_puts=fail_create=fail_register=sent=0;shutdown_during_wait=false;}
static void clean(void) {assert(!registered && !task.refs && !gfa_cv.dsp_thread && !gfa_cv.initialized);assert(!gfa_cv.tx_lock.live && !gfa_cv.rx_lock.live && !gfa_cv.driver_name_lock.live && !gfa_cv.fastrpc_driver_list.lock.live);}
int main(void)
{
 reset();cvp_dsp_device_exit();clean();
 fail_create=1;assert(cvp_dsp_device_init()==-ENOMEM);clean();assert(!stops && !task_puts);
 reset();fail_register=1;assert(cvp_dsp_device_init()==-ENODEV);clean();assert(stops==1 && task_puts==1);
 reset();assert(!cvp_dsp_device_init());assert(wakes==1 && task.refs==1);assert(cvp_dsp_device_init()==-EBUSY);
 cvp_dsp_device_quiesce();assert(!registered && !task.refs && gfa_cv.tx_lock.live && gfa_cv.rx_lock.live && gfa_cv.initialized);
 cvp_dsp_device_quiesce();assert(stops==1);
 cvp_dsp_device_exit();clean();assert(stops==1 && task_puts==1);cvp_dsp_device_exit();assert(stops==1);
 reset();assert(!cvp_dsp_device_init());cvp_dsp_device_exit();clean();

 reset();gfa_cv.pending_dsp2cpu_cmd_header.type=CVP_INVALID_RPMSG_TYPE;
 long page=sysconf(_SC_PAGESIZE);char *mem=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(mem!=MAP_FAILED);assert(!mprotect(mem+page,page,PROT_NONE));
 assert(cvp_dsp_rpmsg_callback(NULL,mem+page,-1,NULL,0)==-EINVAL);
 for(int n=0;n<12;n++)assert(cvp_dsp_rpmsg_callback(NULL,mem+page-n,n,NULL,0)==-EINVAL);
 assert(cvp_dsp_rpmsg_callback(NULL,NULL,100,NULL,0)==-EINVAL);munmap(mem,2*page);
 struct cvp_dsp2cpu_cmd bad={.type=11,.ver=9};
 assert(cvp_dsp_rpmsg_callback(NULL,&bad,sizeof(bad),NULL,0)==-EINVAL);
 assert(gfa_cv.pending_dsp2cpu_cmd_header.type==CVP_INVALID_RPMSG_TYPE && !gfa_cv.completions[8].done);
 bad.ver=0;assert(!cvp_dsp_rpmsg_callback(NULL,&bad,sizeof(bad),NULL,0));assert(gfa_cv.pending_dsp2cpu_cmd_header.type==11 && gfa_cv.completions[8].done==1);
 gfa_cv.pending_dsp2cpu_cmd_header.type=CVP_INVALID_RPMSG_TYPE;
 struct cvp_dsp2cpu_cmd_v2 v2={.header={.type=12,.ver=1}};
 assert(!cvp_dsp_rpmsg_callback(NULL,&v2,sizeof(v2),NULL,0));assert(gfa_cv.pending_dsp2cpu_cmd_header.type==12 && gfa_cv.completions[8].done==2);
 struct cvp_dsp_rsp_msg rsp={.type=2,.ret=-7};gfa_cv.pending_dsp2cpu_rsp.type=2;
 assert(!cvp_dsp_rpmsg_callback(NULL,&rsp,sizeof(rsp),NULL,0));assert(gfa_cv.pending_dsp2cpu_rsp.ret==-7 && gfa_cv.completions[2].done==1);
 gfa_cv.stopping=true;assert(cvp_dsp_rpmsg_callback(NULL,&rsp,sizeof(rsp),NULL,0)==-ESHUTDOWN);
 struct cvp_dsp_cmd_msg cmd={.type=1};
 assert(cvp_dsp_send_cmd_sync(&cmd,sizeof(cmd),&rsp)==-ESHUTDOWN && !sent);
 gfa_cv.stopping=false;shutdown_during_wait=true;
 assert(cvp_dsp_send_cmd_sync(&cmd,sizeof(cmd),&rsp)==-ESHUTDOWN && sent==1);
 return 0;
}

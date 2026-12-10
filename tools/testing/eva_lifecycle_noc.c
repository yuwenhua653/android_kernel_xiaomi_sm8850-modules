#include <assert.h>
#include <stdint.h>
#define CONFIG_EVA_CANOE 1
#define dprintk(...) ((void)0)
#define call_iris_op(...) ((void)0)
typedef uint32_t u32;
enum {CVP_CC_MVS0_GDSCR,CVP_NOC_RESET_ACK,CVP_WRAPPER_CORE_CLOCK_CONFIG,CVP_SS_IDLE_STATUS,CVP_NOC_RESET_REQ,CVP_NOC_RESET_SYNCRST,CVP_AHB_BRIDGE_SYNC_RESET,POWER_OFF_CORE};
struct iris_hfi_device {int unused;};
static int msm_cvp_fw_low_power_mode,phase,assert_reads,clear_reads,sleeps,mode,gdsc_off,clk_off;
static u32 __read_register(struct iris_hfi_device *d,int reg) {
 switch(reg) {
 case CVP_CC_MVS0_GDSCR:return 0x80000002;
 case CVP_WRAPPER_CORE_CLOCK_CONFIG:return 0;
 case CVP_SS_IDLE_STATUS:return 0x400000;
 case CVP_NOC_RESET_ACK:
  if(phase==1){assert_reads++;return mode==2?1:assert_reads==1?1:0x5fbf;}
  assert(phase==2);clear_reads++;return mode==1 && clear_reads==1?0x1:0;
 default:assert(0);return 0;
 }
}
static void __write_register(struct iris_hfi_device *d,int reg,u32 value) {
 if(reg==CVP_NOC_RESET_REQ){if(value==0xffff5fbf)phase=1;else if(phase==1 && value==0xffff0000)phase=2;}
}
static void usleep_range(int a,int b) {sleeps++;}
static void __enter_core_noc_lpi(struct iris_hfi_device *d,int type) {assert(type==POWER_OFF_CORE);}
static void __disable_gdsc(struct iris_hfi_device *d,const char *name) {gdsc_off++;}
static void msm_cvp_disable_unprepare_clk(struct iris_hfi_device *d,const char *name) {clk_off++;}
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct iris_hfi_device d={0};
 assert(!__power_off_core_kaanapali(&d));assert(assert_reads==2 && clear_reads==1 && sleeps==1 && gdsc_off==1 && clk_off==1);
 phase=assert_reads=clear_reads=sleeps=0;mode=1;
 assert(!__power_off_core_kaanapali(&d));assert(assert_reads==2 && clear_reads==2 && sleeps==2);
 phase=assert_reads=clear_reads=sleeps=0;mode=2;
 assert(!__power_off_core_kaanapali(&d));assert(assert_reads==10 && clear_reads==1 && sleeps==10);
 return 0;
}

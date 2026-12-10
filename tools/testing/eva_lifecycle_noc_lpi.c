#include <assert.h>
#include <stdint.h>
#define BIT(n) (1U << (n))
#define dprintk(...) ((void)0)
#define call_iris_op(...) ((void)0)
typedef uint32_t u32;
enum enter_noc_lpi_caller {POWER_OFF_CORE};
enum {CVP_NOC_CORE_ERR_ERRCLR_LOW_OFFS,CVP_AON_WRAPPER_CVP_NOC_LPI_CONTROL,CVP_AON_WRAPPER_CVP_NOC_LPI_STATUS,CVP_NOC_CORE_ERR_MAINCTL_LOW_OFFS};
struct iris_hfi_device {int unused;};
static int reads,sleeps,mode;
static u32 __read_register(struct iris_hfi_device *d,int reg) {
 assert(reg==CVP_AON_WRAPPER_CVP_NOC_LPI_STATUS);reads++;
 if(reads==1)return 1;
 return mode==2?2:mode==1 && reads==2?2:0;
}
static void __write_register(struct iris_hfi_device *d,int reg,u32 value) {}
static void usleep_range(int a,int b) {sleeps++;}
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct iris_hfi_device d={0};
 __enter_core_noc_lpi(&d,POWER_OFF_CORE);assert(reads==2 && !sleeps);
 reads=sleeps=0;mode=1;__enter_core_noc_lpi(&d,POWER_OFF_CORE);assert(reads==3 && sleeps==1);
 reads=sleeps=0;mode=2;__enter_core_noc_lpi(&d,POWER_OFF_CORE);assert(reads==11 && sleeps==10);
 return 0;
}

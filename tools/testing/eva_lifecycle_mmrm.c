/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stddef.h>
#define dprintk(...) ((void)0)
struct clock_info { bool has_scaling; void *clk; const char *name; };
struct iris_hfi_device { void *mmrm_cvp; struct clock_info clocks[2]; };
#define iris_hfi_for_each_clock(d,c) for((c)=(d)->clocks;(c)<(d)->clocks+2;(c)++)
static int error,calls,votes;
static bool __clk_is_enabled(void *clk) { assert(clk);return clk==(void *)1; }
static int msm_cvp_mmrm_set_value_in_range(struct iris_hfi_device *d,unsigned low,unsigned high) { assert(!low && !high);++votes;return 0; }
static int __mmrm_client_deregister(void *client) { assert(client==(void *)3);++calls;return error; }
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct iris_hfi_device d={.mmrm_cvp=(void *)3,.clocks={{true,(void *)1,"active"},{true,(void *)2,"idle"}}};
 error=-EBUSY;
 assert(msm_cvp_mmrm_deregister(&d)==-EBUSY && d.mmrm_cvp==(void *)3 && calls==1 && votes==1);
 error=0;
 assert(!msm_cvp_mmrm_deregister(&d) && !d.mmrm_cvp && calls==2 && votes==2);
 assert(!msm_cvp_mmrm_deregister(&d) && calls==2 && votes==2);
 assert(msm_cvp_mmrm_deregister(NULL)==-EINVAL);
}

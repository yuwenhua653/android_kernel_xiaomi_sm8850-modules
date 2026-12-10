/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#define dprintk(...) ((void)0)
#define CVPKERNEL_ATRACE_BEGIN(...) ((void)0)
#define CVPKERNEL_ATRACE_END(...) ((void)0)
#define CVP_MAX_SESSIONS 8
#define GFP_KERNEL 0
struct msm_cvp_capability { int dummy; };
struct msm_cvp_platform_resources { struct { int count; } reset_set; };
struct iris_hfi_device { struct msm_cvp_platform_resources *res; struct msm_cvp_capability *sys_init_capabilities; bool resources_initialized; };
static struct msm_cvp_capability caps;
static int fault,regs,clocks,bus,caches,freed;
static int __init_regulators(struct iris_hfi_device *d) { if(fault==1)return -ENODEV;regs=1;return 0; }
static void __deinit_regulators(struct iris_hfi_device *d) { assert(regs);regs=0; }
static int msm_cvp_init_clocks(struct iris_hfi_device *d) { if(fault==2)return -EIO;clocks=1;return 0; }
static void msm_cvp_deinit_clocks(struct iris_hfi_device *d) { assert(clocks);clocks=0; }
static int __init_reset_clk(struct msm_cvp_platform_resources *r,int i) { return fault==3?-EIO:0; }
static int __init_bus(struct iris_hfi_device *d) { if(fault==4)return -EBUSY;bus=1;return 0; }
static void __deinit_bus(struct iris_hfi_device *d) { assert(bus);bus=0; }
static int __init_subcaches(struct iris_hfi_device *d) { if(fault==5)return -ENODEV;caches=1;return 0; }
static void __deinit_subcaches(struct iris_hfi_device *d) { assert(caches);caches=0; }
static void *kzalloc(size_t size,int flags) { return fault==6?NULL:&caps; }
static void kfree(void *p) { assert(p==&caps);++freed; }
/* PRODUCTION FUNCTIONS */
int main(void) {
 struct msm_cvp_platform_resources res={.reset_set.count=2};
 for(fault=1;fault<=6;fault++) {
  struct iris_hfi_device d={.res=&res};
  assert(__init_resources(&d,&res)<0);
  assert(!regs && !clocks && !bus && !caches && !d.resources_initialized && !d.sys_init_capabilities);
  __deinit_resources(&d);assert(!freed);
 }
 fault=0;
 struct iris_hfi_device d={.res=&res};
 assert(!__init_resources(&d,&res) && regs && clocks && bus && caches && d.resources_initialized);
 __deinit_resources(&d);
 assert(!regs && !clocks && !bus && !caches && !d.resources_initialized && !d.sys_init_capabilities && freed==1);
 __deinit_resources(&d);assert(freed==1);
}

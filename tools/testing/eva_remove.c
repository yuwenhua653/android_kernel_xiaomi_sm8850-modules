#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#define KERNEL_VERSION(a,b,c) (((a)<<16)|((b)<<8)|(c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6,18,0)
#define CVP_ERR 0
#define dprintk(...) ((void)0)
struct device_node { bool main; };
struct device { struct device_node *of_node;struct device *parent;void *data;int kobj; };
struct platform_device { struct device dev; };
struct msm_cvp_core { void *capabilities; struct { struct { void *log; } kmd_debug_log; } kmd_trace;int hfi_type,dev_ops,resources,cdev,dev_num,sess_idr,idr_lock,lock,clk_lock;struct device *dev;void *class; };
static struct {int lock;struct msm_cvp_core *cvp_core;} driver;
static __typeof__(driver) *cvp_driver=&driver;
static int msm_cvp_core_attr_group;
static struct platform_device *parent,*child;
static int depopulated,hfi_freed,core_freed,attrs_removed,classes_removed,devices_removed,regions_removed,cdevs_removed,observers_stopped,dsp_stopped;
static void msm_cvp_remove(struct platform_device *pdev);
static bool of_device_is_compatible(struct device_node *n,const char *s) {(void)s;return n->main;}
static void *dev_get_drvdata(struct device *d) {return d->data;}
static void dev_set_drvdata(struct device *d,void *p) {d->data=p;}
static void sysfs_remove_group(int *kobj,int *attrs) {assert(attrs==&msm_cvp_core_attr_group && kobj==&driver.cvp_core->dev->kobj);attrs_removed++;}
static void cdev_del(int *p) {(void)p;cdevs_removed++;}
static void cvp_stop_fault_observers(struct msm_cvp_core *core) {assert(core==driver.cvp_core && !hfi_freed);observers_stopped++;}
static void cvp_dsp_device_quiesce(void) {assert(!hfi_freed && observers_stopped==1);dsp_stopped++;}
static void cvp_dsp_device_exit(void) {assert(hfi_freed && dsp_stopped==1);}
static void of_platform_depopulate(struct device *d) {assert(d==&parent->dev && !core_freed && hfi_freed==1);msm_cvp_remove(child);assert(!core_freed);depopulated++;}
static void cvp_hfi_deinitialize(int type,int ops) {(void)type;(void)ops;assert(!depopulated && !core_freed && observers_stopped==1 && dsp_stopped==1);hfi_freed++;}
static void vfree(void *p) {assert(p && hfi_freed==1);}
static void msm_cvp_free_platform_resources(int *p) {(void)p;assert(hfi_freed==1);}
static void device_destroy(void *cls,int n) {(void)cls;(void)n;devices_removed++;}
static void class_destroy(void *cls) {(void)cls;classes_removed++;}
static void unregister_chrdev_region(int n,int count) {(void)n;assert(count==1);regions_removed++;}
static void mutex_lock(int *p) {(void)p;}
static void mutex_unlock(int *p) {(void)p;}
static void mutex_destroy(int *p) {(void)p;}
static void idr_destroy(int *p) {(void)p;}
static void kfree(void *p) {if(!p)return;assert( !driver.cvp_core && !parent->dev.data);core_freed++;}
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct device_node main={true},sub={false};struct device char_dev={0};struct msm_cvp_core core={.dev=&char_dev};
 struct platform_device p={.dev={.of_node=&main,.data=&core}},c={.dev={.of_node=&sub,.parent=&p.dev}};
 parent=&p;child=&c;core.kmd_trace.kmd_debug_log.log=&core;driver.cvp_core=&core;
 msm_cvp_remove(&c);assert(!core_freed && !hfi_freed && !attrs_removed && driver.cvp_core==&core);
 msm_cvp_remove(&p);assert(core_freed==1 && hfi_freed==1 && attrs_removed==1 && depopulated==1);
 assert(classes_removed==1 && devices_removed==1 && regions_removed==1 && cdevs_removed==1);
 msm_cvp_remove(&p);assert(core_freed==1);
}

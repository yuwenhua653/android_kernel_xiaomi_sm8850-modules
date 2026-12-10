#include <assert.h>
#include <errno.h>
#include <stddef.h>
#define dprintk(...) ((void)0)
struct device_node {int refs;};
struct device {struct device_node *of_node;};
struct msm_cvp_platform_resources {struct {struct device *dev;} mem_cdsp;};
static struct device_node pool={.refs=1},consumer={.refs=1};
static int present,init_error,init_calls;
static struct device_node *of_parse_phandle(struct device_node *node,const char *name,int index)
{assert(node==&consumer && index==0);if(!present)return NULL;pool.refs++;return &pool;}
static int of_reserved_mem_device_init_by_idx(struct device *d,struct device_node *node,int index)
{assert(node==&consumer && d->of_node==node && index==0 && pool.refs==2);init_calls++;return init_error;}
static void of_node_put(struct device_node *node) {assert(node==&pool);node->refs--;}
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct device dev={&consumer};struct msm_cvp_platform_resources res={0};
 assert(!msm_cvp_populate_mem_cdsp(&dev,&res) && res.mem_cdsp.dev==&dev && !init_calls);
 res.mem_cdsp.dev=NULL;present=1;init_error=-517;
 assert(msm_cvp_populate_mem_cdsp(&dev,&res)==-517 && !res.mem_cdsp.dev && pool.refs==1 && consumer.refs==1);
 init_error=0;assert(!msm_cvp_populate_mem_cdsp(&dev,&res) && res.mem_cdsp.dev==&dev && pool.refs==1 && consumer.refs==1);
 return 0;
}

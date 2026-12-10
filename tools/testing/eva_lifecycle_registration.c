#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <stdbool.h>
#define __init
#define GFP_KERNEL 0
#define KMEM_CACHE(type,flags) cache_create()
struct kmem_cache {int id;};
struct drv {int lock;struct {struct kmem_cache *cache;} msg_cache,frame_cache,buf_cache,smem_cache;};
static struct drv *cvp_driver;
static struct {int lock;} wncc_buf_pool;
static int msm_cvp_driver,fault,step,live,registered,reg_error;
static void *kzalloc(size_t n,int f) {if(fault==++step)return NULL;return calloc(1,n);}
static void kfree(void *p) {assert(!live && !registered);free(p);}
static void mutex_init(int *m) {assert(!*m);*m=1;}
static void mutex_destroy(int *m) {assert(*m);*m=0;}
static struct kmem_cache *cache_create(void) {if(fault==++step)return NULL;struct kmem_cache *c=malloc(sizeof(*c));c->id=++live;return c;}
static void kmem_cache_destroy(struct kmem_cache *c) {assert(c && c->id==live && !registered);live--;free(c);}
static int platform_driver_register(int *d) {
 assert(d==&msm_cvp_driver && live==4 && cvp_driver->lock && wncc_buf_pool.lock);
 assert(cvp_driver->msg_cache.cache && cvp_driver->frame_cache.cache && cvp_driver->buf_cache.cache && cvp_driver->smem_cache.cache);
 if(reg_error)return reg_error;
 registered=1;return 0;
}
/* PRODUCTION FUNCTIONS */
int main(void) {
 for(fault=1;fault<=5;fault++){step=0;assert(msm_cvp_init()==-ENOMEM && !cvp_driver && !live && !registered && !wncc_buf_pool.lock);}
 fault=0;step=0;reg_error=-EBUSY;assert(msm_cvp_init()==-EBUSY && !cvp_driver && !live && !wncc_buf_pool.lock);
 step=0;reg_error=0;assert(!msm_cvp_init() && registered && live==4);
 registered=0;kmem_cache_destroy(cvp_driver->smem_cache.cache);kmem_cache_destroy(cvp_driver->buf_cache.cache);kmem_cache_destroy(cvp_driver->frame_cache.cache);kmem_cache_destroy(cvp_driver->msg_cache.cache);
 mutex_destroy(&cvp_driver->lock);mutex_destroy(&wncc_buf_pool.lock);kfree(cvp_driver);return 0;
}

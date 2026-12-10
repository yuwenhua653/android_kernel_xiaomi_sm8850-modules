#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#define MAX_FIRMWARE_NAME_SIZE 128
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define scnprintf snprintf
#define MEMREMAP_WC 0
#define EVAFW_IMAGE_SIZE 64
#define CVP_ERR 0
#define CVP_CORE 0
#define dprintk(...) ((void)0)
typedef uint64_t phys_addr_t;
struct device_node { int dummy; } node;
struct device { struct device_node *of_node; };
struct platform_device { struct device dev; };
struct resource { phys_addr_t start; size_t size; };
struct firmware { int dummy; } firmware;
struct resources { struct platform_device *pdev; const char *fw_name; };
struct iris_hfi_device { struct { struct { int cookie; } fw; } resources; struct resources *res; };
static int pas_value=18, shutdown_error, shutdowns;
static int fault, node_gets,node_puts,fw_gets,fw_puts,maps,unmaps,auths;
static char memory[4096];
static int of_property_read_u32(struct device_node *n,const char *p,int *v) { (void)n;(void)p;*v=pas_value;return fault==1?-EINVAL:0; }
static struct device_node *of_parse_phandle(struct device_node *n,const char *p,int index) { (void)n;(void)p;(void)index;if(fault==2)return NULL;node_gets++;return &node; }
static int of_address_to_resource(struct device_node *n,int index,struct resource *r) { (void)n;(void)index;r->start=0x10000;r->size=sizeof(memory);return fault==3?-EINVAL:0; }
static void of_node_put(struct device_node *n) { assert(n==&node);node_puts++; }
static size_t resource_size(struct resource *r) {return r->size;}
static int request_firmware(const struct firmware **f,const char *n,struct device *d) { (void)n;(void)d;if(fault==4)return -ENOENT;*f=&firmware;fw_gets++;return 0; }
static void release_firmware(const struct firmware *f) { assert(f==&firmware);fw_puts++; }
static ssize_t qcom_mdt_get_size(const struct firmware *f) { assert(f);return fault==5?-EINVAL:fault==6?8192:64; }
static void *memremap(phys_addr_t p,size_t size,int mode) { (void)p;(void)size;(void)mode;if(fault==7)return NULL;maps++;return memory; }
static void memunmap(void *p) { assert(p==memory);unmaps++; }
static int qcom_mdt_load(struct device *d,const struct firmware *f,const char *n,int pas,void *v,phys_addr_t p,size_t s,void *unused) { (void)d;(void)f;(void)n;(void)pas;(void)v;(void)p;(void)s;(void)unused;return fault==8?-EIO:0; }
static int qcom_scm_pas_auth_and_reset(int pas) { assert(pas==18);auths++;return fault==9?-EPERM:0; }
static int md_eva_dump(const char *n,uintptr_t v,phys_addr_t p,size_t size) { (void)n;(void)v;(void)p;(void)size;return 0; }
static int qcom_scm_pas_shutdown(int pas) { assert(pas==18);shutdowns++;return shutdown_error; }
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct platform_device p={.dev.of_node=&node};struct resources res={&p,"eva"};
 for(fault=0;fault<=9;fault++) {
  node_gets=node_puts=fw_gets=fw_puts=maps=unmaps=auths=0;
  struct iris_hfi_device d={.res=&res};
  int rc=load_cvp_fw_impl(&d);
  assert(node_gets==node_puts && fw_gets==fw_puts && maps==unmaps);
  if(!fault){assert(!rc && d.resources.fw.cookie==18);assert(!load_cvp_fw_impl(&d));assert(auths==1);}
  else {assert(rc<0 && !d.resources.fw.cookie);if(fault==4)assert(rc==-ENOENT);if(fault==8)assert(rc==-EIO);if(fault==9)assert(rc==-EPERM);}
 }
 fault=0;
 struct iris_hfi_device d={.res=&res};
 pas_value=0;auths=0;
 assert(load_cvp_fw_impl(&d)==-EINVAL && !auths && !d.resources.fw.cookie);
 pas_value=-1;
 assert(load_cvp_fw_impl(&d)==-EINVAL && !auths);
 pas_value=18;
 assert(!load_cvp_fw_impl(&d));
 shutdown_error=-EIO;
 assert(unload_cvp_fw_impl(&d)==-EIO && d.resources.fw.cookie==18);
 assert(!load_cvp_fw_impl(&d) && auths==1);
 shutdown_error=0;
 assert(!unload_cvp_fw_impl(&d) && !d.resources.fw.cookie && shutdowns==2);
 assert(!unload_cvp_fw_impl(&d) && shutdowns==2);

}

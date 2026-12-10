/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define KERNEL_VERSION(a,b,c) (((a)<<16)|((b)<<8)|(c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6,18,0)
struct dma_buf { unsigned long size; };
enum smem_cache_ops { SMEM_CACHE_CLEAN,SMEM_CACHE_CLEAN_INVALIDATE,SMEM_CACHE_INVALIDATE };
enum dma_data_direction { DMA_BIDIRECTIONAL,DMA_TO_DEVICE,DMA_FROM_DEVICE };
struct iosys_map { void *vaddr; bool is_iomem; };
struct cvp_dma_buf_vmap { struct iosys_map map; void *vaddr; };
static int begin_error,end_error,map_error,begins,ends,maps,unmaps;
static enum dma_data_direction last_direction;
static bool iomem;
static void *unmapped;
static int dma_buf_begin_cpu_access(struct dma_buf *b,enum dma_data_direction d) { ++begins; last_direction=d; return begin_error; }
static int dma_buf_end_cpu_access(struct dma_buf *b,enum dma_data_direction d) { ++ends; assert(d==last_direction); return end_error; }
static int dma_buf_vmap_unlocked(struct dma_buf *b,struct iosys_map *map) { ++maps; if(map_error)return map_error; map->vaddr=(void *)0x1234;map->is_iomem=iomem;return 0; }
static void dma_buf_vunmap_unlocked(struct dma_buf *b,struct iosys_map *map) { ++unmaps;unmapped=map->vaddr;assert(unmapped==(void *)0x1234); }
static void iosys_map_clear(struct iosys_map *map) { *map=(struct iosys_map){}; }
static bool iosys_map_is_null(struct iosys_map *map) { return !map->vaddr; }
static void iosys_map_set_vaddr(struct iosys_map *map,void *p) { map->vaddr=p;map->is_iomem=false; }
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct dma_buf buf={4096};
 for(int op=0;op<3;op++) {
  assert(!msm_cvp_smem_cache_operations(&buf,op,1,4095));
  assert(last_direction==(op==SMEM_CACHE_INVALIDATE?DMA_FROM_DEVICE:DMA_BIDIRECTIONAL));
 }
 assert(begins==3 && ends==3);
 begin_error=-EACCES;
 assert(msm_cvp_smem_cache_operations(&buf,SMEM_CACHE_CLEAN,0,4096)==-EACCES && ends==3);
 begin_error=0;end_error=-EIO;
 assert(msm_cvp_smem_cache_operations(&buf,SMEM_CACHE_CLEAN,0,4096)==-EIO && ends==4);
 int before=begins;
 assert(msm_cvp_smem_cache_operations(&buf,SMEM_CACHE_CLEAN,4097,0)==-EINVAL);
 assert(msm_cvp_smem_cache_operations(&buf,SMEM_CACHE_CLEAN,1,~0UL)==-EINVAL);
 assert(msm_cvp_smem_cache_operations(&buf,99,0,4096)==-EINVAL);
 assert(msm_cvp_smem_cache_operations(NULL,SMEM_CACHE_CLEAN,0,1)==-EINVAL && begins==before);
 struct cvp_dma_buf_vmap v={};
 assert(!msm_cvp_dma_buf_vmap(&buf,&v) && v.vaddr==(void *)0x1234);
 /* Existing consumers retain only the pointer, so reconstruct the descriptor. */
 v=(struct cvp_dma_buf_vmap){.vaddr=v.vaddr};
 msm_cvp_dma_buf_vunmap(&buf,&v);
 assert(unmaps==1);
 iomem=true;v=(struct cvp_dma_buf_vmap){};
 assert(msm_cvp_dma_buf_vmap(&buf,&v)==-EOPNOTSUPP && !v.vaddr && unmaps==2);
 iomem=false;map_error=-ENOMEM;
 assert(msm_cvp_dma_buf_vmap(&buf,&v)==-ENOMEM && !v.vaddr && unmaps==2);
}

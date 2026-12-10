/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64, dma_addr_t;
#define U32_MAX UINT32_MAX
#define is_power_of_2(x) ((x) && !((x)&((x)-1)))
#define IS_ALIGNED(x,a) (!((x)&((a)-1)))
struct scatterlist { u64 addr, len; };
struct sg_table { struct scatterlist *sgl; unsigned nents; };
#define sg_dma_address(s) ((s)->addr)
#define sg_dma_len(s) ((s)->len)
#define for_each_sgtable_dma_sg(t,s,i) for ((i)=0; (i)<(t)->nents && ((s)=&(t)->sgl[i]); (i)++)
/* PRODUCTION FUNCTIONS */
int main(void)
{
 struct scatterlist sg[2]={{0x1000,0x1000},{0x2000,0x1000}};
 struct sg_table t={sg,2};
 dma_addr_t out=0x55;
 assert(!cvp_validate_dma_span(&t,0x2000,0x1000,&out) && out==0x1000);
 out=0x55; sg[1].addr=0x3000;
 assert(cvp_validate_dma_span(&t,0x2000,0x1000,&out)==-ERANGE && out==0x55);
 sg[1].addr=0x2000;
 assert(cvp_validate_dma_span(&t,0x2001,1,&out)==-ERANGE);
 assert(cvp_validate_dma_span(&t,0,1,&out)==-EINVAL);
 assert(cvp_validate_dma_span(&t,1,3,&out)==-EINVAL);
 assert(cvp_validate_dma_span(&t,1,0x2000,&out)==-ERANGE);
 assert(cvp_validate_dma_span(&t,1,0,&out)==-EINVAL);
 assert(cvp_validate_dma_span(&t,1ULL<<32,1,&out)==-EINVAL);
 assert(cvp_validate_dma_span(NULL,1,1,&out)==-EINVAL);
 t.nents=1; sg[0].addr=0xfffff000;
 assert(!cvp_validate_dma_span(&t,0x1000,0x1000,&out));
 sg[0].len=0x1001;
 assert(cvp_validate_dma_span(&t,1,1,&out)==-ERANGE);
 sg[0].addr=1ULL<<32; sg[0].len=1;
 assert(cvp_validate_dma_span(&t,1,1,&out)==-ERANGE);
 sg[0].addr=0;
 assert(cvp_validate_dma_span(&t,1,1,&out)==-ERANGE);
 sg[0].addr=0x1000; sg[0].len=0;
 assert(cvp_validate_dma_span(&t,1,1,&out)==-ERANGE);
 t.nents=0;
 assert(cvp_validate_dma_span(&t,1,1,&out)==-EINVAL);
}

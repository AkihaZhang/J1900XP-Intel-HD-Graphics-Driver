/* Host backing, no system or GPU memory. The independent 32-page bitmap
 * below never inspects allocator bookkeeping to decide where to place a page. */
#include "j19_pool.h"
#include "../tests/model_pt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"pool:%d %s\n",__LINE__,#x); exit(1); } } while (0)
typedef unsigned U;
typedef j19_gtt_handle H;
enum { P=4096, N=32, W=P/4, EPOCH=73 };
_Alignas(P) static U storage[(N+2)*W];
static j19_pool pool;
static j19_gtt_arena a;
static j19_page_table table;
static j19_pt_model pt;
static U live=EPOCH;
static int held(void *cookie,U epoch)
{
    return cookie==&live && epoch==live;
}
static j19_dma_grant grant={storage+W,PT_SCRATCH&~4095u,0,N*P,EPOCH,
                             J19_MAP_REQUIRED,&live,held};
static void setup(void)
{
    memset(storage,0xaa,sizeof storage);
    CHECK(!j19_gtt_init(&a,EPOCH,PT_BASE,PT_LIMIT-PT_BASE));
    CHECK(!j19_gtt_reserve(&a,PT_BASE,2*P));
    for (U i=0;i<14;i++) {
        j19_dma_grant m=grant;
        switch (i) {
        case 0: m.low++; break;
        case 1: m.low=0xfffff000; break;
        case 2: m.high=1; break;
        case 3: m.cpu++; break;
        case 4: m.bytes--; break;
        case 5: m.bytes=0; break;
        case 6: m.epoch++; break;
        case 7: m.held=NULL; break;
        case 8: m.cookie=NULL; break;
        case 9: m.cpu=NULL; break;
        default: m.flags^=1u<<(i-10); break;
        }
        CHECK(!j19_pool_open(&pool,&a,&m) && !pool.state);
    }
    H h;
    CHECK(!j19_gtt_alloc(&a,P,P,&h));
    CHECK(!j19_pool_open(&pool,&a,&grant) && !j19_gtt_release(&a,h));
    CHECK(j19_pool_open(&pool,&a,&grant) && !j19_pool_open(&pool,&a,&grant));
    for (U i=0;i<(N+2)*W;i++) CHECK(storage[i]==0xaaaaaaaa);
}
static void residency(void)
{
    H scratch,color,state;
    CHECK(j19_pool_new(&pool,J19_DMA_SCRATCH,P,&scratch));
    CHECK(!j19_pool_new(&pool,J19_DMA_BATCH,P,&state));
    CHECK(!j19_pool_new(&pool,J19_DMA_DEPTH,2*P-4,&state));
    CHECK(!j19_pool_new(&pool,J19_DMA_RING,0,&state));
    CHECK(!j19_pool_new(&pool,J19_DMA_COLOR,UINT_MAX,&state));
    CHECK(j19_pool_new(&pool,J19_DMA_COLOR,4100,&color));
    CHECK(j19_pool_new(&pool,J19_DMA_BATCH,3*P,&state));
    CHECK(pool.count==3 && pool.used==6*P && !j19_pool_close(&pool));
    pt_init(&pt,EPOCH);
    CHECK(!j19_pt_open(&table,&a,scratch,&pt_ops,&pt));
    CHECK(!j19_pt_install(&table,color) && !j19_pt_install(&table,state));
    CHECK(!j19_pt_verify_all(&table) && !pt.bad);
    CHECK(!j19_pool_free(&pool,scratch,J19_DMA_SCRATCH));
    volatile U *p=j19_pool_view(&pool,color,J19_DMA_COLOR,0,4100);
    CHECK(p==storage+2*W && !p[1024]);
    CHECK(j19_pool_view(&pool,color,J19_DMA_COLOR,4096,4)==p+1024);
    CHECK(!j19_pool_view(&pool,color,J19_DMA_COLOR,4096,8));
    CHECK(!j19_pool_view(&pool,color,J19_DMA_COLOR,UINT_MAX-3,4));
    CHECK(!j19_pool_view(&pool,color,J19_DMA_COLOR,1,4));
    CHECK(!j19_pool_view(&pool,color,J19_DMA_COLOR,0,0));
    CHECK(!j19_pool_view(&pool,color,J19_DMA_HWSP,0,4));
    p[1024]=0xe5;
    CHECK(!j19_pool_free(&pool,color,J19_DMA_COLOR) && p[1024]==0xe5);
    CHECK(!j19_pt_remove(&table,color));
    CHECK(!j19_gtt_retain(&a,color));
    CHECK(!j19_pool_free(&pool,color,J19_DMA_COLOR));
    CHECK(!j19_gtt_release(&a,color));
    live++;
    CHECK(!j19_pool_view(&pool,color,J19_DMA_COLOR,0,4));
    CHECK(!j19_pool_free(&pool,color,J19_DMA_COLOR) && p[1024]==0xe5);
    CHECK(!j19_pool_new(&pool,J19_DMA_RING,P,&scratch));
    live--;
    CHECK(j19_pool_free(&pool,color,J19_DMA_COLOR) && !p[1024]);
    CHECK(!j19_pool_free(&pool,color,J19_DMA_COLOR));
    CHECK(!j19_pt_drain(&table));
    CHECK(j19_pool_free(&pool,state,J19_DMA_BATCH));
    CHECK(j19_pool_free(&pool,scratch,J19_DMA_SCRATCH));
    CHECK(!pool.used && !pool.count);
}
static U seed=0x81ba7;
static U random_u(void)
{
    seed=seed*1664525u+1013904223u;
    return seed>>8;
}
static void stress(void)
{
    U bitmap[N]={0},width[N]={0},marker[N]={0},reserved=0,count=0;
    U types[N]={0},sizes[N]={0},allocs=0,full=0;
    H handles[N];
    for (U round=0;round<20000+N;round++) {
        U i=round<20000?random_u()%N:round-20000;
        if (width[i]) {
            U first=0;
            while (first<N && bitmap[first]!=i+1) ++first;
            CHECK(first<N && first+width[i]<=N);
            for (U j=0;j<width[i];j++) {
                CHECK(bitmap[first+j]==i+1);
                bitmap[first+j]=0;
            }
            U *p=storage+(1+first)*W;
            CHECK(p[0]==marker[i] && p[sizes[i]/4-1]==marker[i]);
            CHECK(j19_pool_free(&pool,handles[i],types[i]));
            CHECK(!j19_pool_view(&pool,handles[i],types[i],0,4));
            for (U j=0;j<width[i]*W;j++) CHECK(!p[j]);
            reserved-=width[i]; --count; width[i]=0;
        } else if (round<20000) {
            U n=1+random_u()%6,first=0;
            for (;first+n<=N;first++) {
                U j=0;
                while (j<n && !bitmap[first+j]) ++j;
                if (j==n) break;
            }
            U bytes=n*P-4*(random_u()%W);
            U role=round%3==0?J19_DMA_READBACK:round&1?J19_DMA_COLOR:J19_DMA_UPLOAD;
            H h={9,10,11};
            int ok=j19_pool_new(&pool,role,bytes,&h);
            if (first+n>N) {
                CHECK(!ok && h.epoch==9 && h.slot==10 && h.generation==11);
                ++full;
            } else {
                CHECK(ok);
                volatile U *p=j19_pool_view(&pool,h,role,0,bytes);
                CHECK(p==storage+(first+1)*W);
                for (U k=0;k<n*W;k++) CHECK(!storage[(first+1)*W+k]);
                for (U j=0;j<n;j++) bitmap[first+j]=i+1;
                j19_gtt_entry entry;
                CHECK(!j19_gtt_plan(&a,h,n-1,1,&entry,1));
                CHECK(entry.pte==PT_SCRATCH+(first+n-1)*P+2*(role!=J19_DMA_UPLOAD));
                p[0]=p[bytes/4-1]=marker[i]=round+1;
                width[i]=n; types[i]=role; sizes[i]=bytes; handles[i]=h;
                ++allocs; ++count; reserved+=n;
            }
        }
        CHECK(pool.count==count && pool.used==reserved*P);
    }
    CHECK(!count && !reserved && allocs>4000 && full>1000);
    for (U k=0;k<W;k++)
        CHECK(storage[k]==0xaaaaaaaa && storage[(N+1)*W+k]==0xaaaaaaaa);
    CHECK(j19_pool_close(&pool) && !j19_pool_open(&pool,&a,&grant));
    printf("PASS: 20000 DMA allocator operations, %u grants, %u pressure rejections, full-page scrubbing\n",
           allocs,full);
}
int main(void)
{
    setup(); residency(); stress();
    return 0;
}

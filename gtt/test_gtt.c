#include "j19_gtt.h"
#ifndef J19_GTT_EMU
#include <stdio.h>
#endif
#define P J19_GTT_PAGE
#define OK J19_GTT_OK
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
typedef j19_gtt_u32 U;
typedef j19_gtt_handle H;
static j19_gtt_arena a;
static U seed = 424242u;
static U rng(void)
{
    U x = seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return seed = x;
}

static int codec(void)
{
    U i, word, pfn, flags;
    j19_gtt_page d;
    CHECK(j19_gtt_pte_encode(0xabcdef0u,1,1,&word)==OK && word==0xcdef0abbu);
    CHECK(j19_gtt_pte_encode(0x10000000u,1,1,&word)==J19_GTT_RANGE);
    CHECK(j19_gtt_pte_encode(0,2,0,&word)==J19_GTT_RANGE);
    CHECK(j19_gtt_pte_encode(0,0,2,&word)==J19_GTT_RANGE);
    CHECK(word==0xcdef0abbu);
    CHECK(j19_gtt_pte_encode(0,0,0,0)==J19_GTT_ARGUMENT);
    CHECK(j19_gtt_pte_decode(1,0)==J19_GTT_ARGUMENT);
    CHECK(j19_gtt_pte_decode(0, &d)==J19_GTT_BAD_PTE);
    CHECK(j19_gtt_pte_decode(5, &d)==J19_GTT_BAD_PTE);
    CHECK(j19_gtt_pte_encode(0,0,0,&word)==OK && word==1);
    CHECK(j19_gtt_pte_encode(0xfffffffu,1,1,&word)==OK && word==0xfffffffbu);
    for (i=0;i<16384;++i) {
        pfn = rng() & 0xfffffffu;
        flags = i & 3;
        CHECK(!j19_gtt_pte_encode(pfn,flags&1,flags>>1,&word));
        CHECK(!j19_gtt_pte_decode(word,&d));
        CHECK(d.pfn==pfn && d.writable==(flags&1) && d.gfdt==(flags>>1));
        CHECK(j19_gtt_pte_decode(word | 4u,&d)==J19_GTT_BAD_PTE);
        CHECK(j19_gtt_pte_decode(word & ~1u,&d)==J19_GTT_BAD_PTE);
        CHECK(d.pfn==pfn && d.writable==(flags&1) && d.gfdt==(flags>>1));
    }
    return 0;
}

static int lifecycle(void)
{
    H h, old, h2;
    j19_gtt_region r;
    j19_gtt_entry out[4];
    U i;
    CHECK(j19_gtt_init(0,1,P,8*P)==J19_GTT_ARGUMENT);
    CHECK(j19_gtt_init(&a,0,P,8*P)==J19_GTT_ARGUMENT);
    CHECK(j19_gtt_init(&a,1,P,0)==J19_GTT_RANGE);
    CHECK(j19_gtt_init(&a,1,P+1,P)==J19_GTT_RANGE);
    CHECK(j19_gtt_init(&a,1,P,UINT_MAX)==J19_GTT_RANGE);
    CHECK(j19_gtt_init(&a,1,0x7ffff000u,2*P)==J19_GTT_RANGE);
    CHECK(!j19_gtt_init(&a,1,2*P,14*P));
    CHECK(!j19_gtt_reserve(&a,2*P,2*P));
    CHECK(j19_gtt_reserve(&a,P,P)==J19_GTT_RANGE);
    CHECK(j19_gtt_reserve(&a,4*P,13*P)==J19_GTT_RANGE);
    CHECK(j19_gtt_reserve(&a,3*P,P)==J19_GTT_OVERLAP);
    CHECK(j19_gtt_reserve(&a,4*P,UINT_MAX)==J19_GTT_RANGE);
    CHECK(j19_gtt_alloc(&a,1,3*P,&h)==J19_GTT_RANGE);
    CHECK(j19_gtt_alloc(&a,1,P/2,&h)==J19_GTT_RANGE);
    CHECK(j19_gtt_alloc(&a,0,P,&h)==J19_GTT_RANGE);
    CHECK(j19_gtt_alloc(&a,UINT_MAX,P,&h)==J19_GTT_RANGE);
    CHECK(j19_gtt_alloc(&a,1,P,0)==J19_GTT_ARGUMENT);
    CHECK(!j19_gtt_alloc(&a,P+1,P,&h));
    CHECK(j19_gtt_reserve(&a,4*P,P)==J19_GTT_OVERLAP);
    CHECK(j19_gtt_reserve(&a,7*P,P)==J19_GTT_OVERLAP);
    CHECK(!j19_gtt_reserve(&a,8*P,P));
    CHECK(!j19_gtt_alloc(&a,2*P,4*P,&h2));
    CHECK(j19_gtt_pin(&a,h)==J19_GTT_STATE);
    CHECK(j19_gtt_unbind(&a,h)==J19_GTT_STATE);
    CHECK(j19_gtt_bind(&a,h,1,1,0)==J19_GTT_RANGE);
    CHECK(j19_gtt_bind(&a,h,0,2,0)==J19_GTT_RANGE);
    CHECK(j19_gtt_bind(&a,h,0xfffff,2,0)==J19_GTT_RANGE);
    CHECK(j19_gtt_bind(&a,h,0xfffffff0u,2,0)==J19_GTT_RANGE);
    CHECK(j19_gtt_bind(&a,h,1,2,2)==J19_GTT_RANGE);
    CHECK(!j19_gtt_bind(&a,h,0xffffe,2,1));
    CHECK(j19_gtt_bind(&a,h2,0xffffd,2,0)==J19_GTT_OVERLAP);
    CHECK(!j19_gtt_bind(&a,h2,0xffffc,2,0));
    CHECK(!j19_gtt_pin(&a,h2));
    CHECK(!j19_gtt_describe(&a,h2,&r));
    CHECK(r.gpu_base==12*P && !r.writable);
    CHECK(!j19_gtt_plan(&a,h2,1,1,out,1));
    CHECK(out[0].index==13 && out[0].pte==0xffffd001u);
    CHECK(!j19_gtt_unpin(&a,h2) && !j19_gtt_unbind(&a,h2) && !j19_gtt_release(&a,h2));
    CHECK(j19_gtt_describe(&a,h,&r)==J19_GTT_STATE && r.gpu_base==12*P);
    CHECK(j19_gtt_plan(&a,h,0,1,out,1)==J19_GTT_STATE);
    CHECK(!j19_gtt_pin(&a,h) && !j19_gtt_pin(&a,h));
    CHECK(!j19_gtt_retain(&a,h) && !j19_gtt_release(&a,h));
    CHECK(j19_gtt_release(&a,h)==J19_GTT_BUSY);
    CHECK(j19_gtt_unbind(&a,h)==J19_GTT_BUSY);
    CHECK(j19_gtt_bind(&a,h,77,2,1)==J19_GTT_BUSY);
    CHECK(!j19_gtt_describe(&a,h,&r));
    CHECK(r.gpu_base==5*P && r.mapped_bytes==2*P && r.requested_bytes==P+1);
    CHECK(r.writable==1 && r.gtt_bytes==16*P);
    for (i=0;i<4;++i) out[i].index=out[i].pte=123;
    CHECK(j19_gtt_plan(&a,h,0,2,out+1,1)==J19_GTT_CAPACITY);
    CHECK(j19_gtt_plan(&a,h,0,0,out+1,2)==J19_GTT_RANGE);
    CHECK(j19_gtt_plan(&a,h,1,2,out+1,2)==J19_GTT_RANGE);
    CHECK(j19_gtt_plan(&a,h,UINT_MAX,2,out+1,2)==J19_GTT_RANGE);
    CHECK(j19_gtt_plan(&a,h,1,UINT_MAX,out+1,2)==J19_GTT_RANGE);
    for (i=0;i<4;++i) CHECK(out[i].index==123 && out[i].pte==123);
    CHECK(!j19_gtt_plan(&a,h,0,2,out+1,2));
    CHECK(out[1].index==5 && out[1].pte==0xffffe003u);
    CHECK(out[2].index==6 && out[2].pte==0xfffff003u);
    CHECK(out[0].index==123 && out[3].index==123);
    CHECK(!j19_gtt_unpin(&a,h) && j19_gtt_unbind(&a,h)==J19_GTT_BUSY);
    CHECK(!j19_gtt_unpin(&a,h) && j19_gtt_unpin(&a,h)==J19_GTT_STATE);
    CHECK(j19_gtt_release(&a,h)==J19_GTT_BUSY);
    CHECK(!j19_gtt_unbind(&a,h) && !j19_gtt_release(&a,h));
    CHECK(j19_gtt_release(&a,h)==J19_GTT_STALE);
    old=h;
    CHECK(!j19_gtt_alloc(&a,1,P,&h));
    CHECK(old.slot==h.slot && old.generation!=h.generation);
    CHECK(j19_gtt_retain(&a,old)==J19_GTT_STALE);
    CHECK(j19_gtt_plan(&a,old,0,1,out,1)==J19_GTT_STALE);
    CHECK(j19_gtt_describe(&a,old,&r)==J19_GTT_STALE);
    CHECK(!j19_gtt_release(&a,h));
    CHECK(!j19_gtt_init(&a,2,0,J19_GTT_LIMIT));
    CHECK(j19_gtt_alloc(&a,J19_GTT_LIMIT,P,&h)==J19_GTT_NO_SPACE);
    CHECK(j19_gtt_alloc(&a,1,J19_GTT_LIMIT,&h)==J19_GTT_NO_SPACE);
    CHECK(!j19_gtt_alloc(&a,J19_GTT_LIMIT-2*P,P,&h));
    CHECK(j19_gtt_alloc(&a,1,P,&h2)==J19_GTT_NO_SPACE);
    CHECK(!j19_gtt_release(&a,h));
    old=h;
    CHECK(!j19_gtt_init(&a,3,0,J19_GTT_LIMIT));
    CHECK(!j19_gtt_alloc(&a,1,P,&h));
    CHECK(old.slot==h.slot && old.generation==h.generation);
    CHECK(j19_gtt_release(&a,old)==J19_GTT_STALE);
    /* Inject saturated counters to exercise failure without 2^32 calls. */
    a.slots[h.slot].refs=UINT_MAX;
    CHECK(j19_gtt_retain(&a,h)==J19_GTT_OVERFLOW);
    a.slots[h.slot].refs=1;
    CHECK(!j19_gtt_bind(&a,h,1,1,0));
    a.slots[h.slot].pins=UINT_MAX;
    CHECK(j19_gtt_pin(&a,h)==J19_GTT_OVERFLOW);
    a.slots[h.slot].pins=0;
    CHECK(!j19_gtt_unbind(&a,h));
    a.slots[h.slot].generation=h.generation=UINT_MAX;
    CHECK(!j19_gtt_release(&a,h));
    CHECK(!j19_gtt_alloc(&a,1,P,&h2));
    CHECK(h2.slot!=h.slot && !j19_gtt_release(&a,h2));
    for (i=0;i<J19_GTT_MAX_SLOTS-1;++i) CHECK(!j19_gtt_reserve(&a,i*P,P));
    CHECK(j19_gtt_alloc(&a,P,P,&h)==J19_GTT_NO_SPACE);
    return 0;
}

/* Independent page bitmap oracle. Compare every first-fit decision,
 * including fragmented holes, hard reservations and both guards. */
static int fragmented(void)
{
    static U busy[97], base[32], pages[32];
    static H handles[32];
    U i,k,x,p,n,align,round;
    j19_gtt_region r;
    CHECK(!j19_gtt_init(&a,4,0,97*P));
    CHECK(!j19_gtt_reserve(&a,17*P,3*P));
    for (i=17;i<20;++i) busy[i]=1;
    for (round=0;round<5000;++round) {
        k=rng()%32u;
        if (pages[k]) {
            H h=handles[k];
            CHECK(!j19_gtt_unpin(&a,h) && !j19_gtt_unbind(&a,h) && !j19_gtt_release(&a,h));
            for (i=base[k]-1;i<=base[k]+pages[k];++i) busy[i]=0;
            pages[k]=0;
            continue;
        }
        n=1+rng()%7u;
        align=1u<<(rng()%4u);
        for (p=1;p+n<97;++p) {
            if (p%align) continue;
            for (x=p-1;x<=p+n && !busy[x];++x) {}
            if (x>p+n) break;
        }
        if (p+n>=97) {
            CHECK(j19_gtt_alloc(&a,n*P-7,align*P,&handles[k])==J19_GTT_NO_SPACE);
            continue;
        }
        CHECK(!j19_gtt_alloc(&a,n*P-7,align*P,&handles[k]));
        CHECK(!j19_gtt_bind(&a,handles[k],1+8*k,n,1));
        CHECK(!j19_gtt_pin(&a,handles[k]));
        CHECK(!j19_gtt_describe(&a,handles[k],&r));
        CHECK(r.gpu_base==p*P && r.mapped_bytes==n*P && r.requested_bytes==n*P-7);
        base[k]=p; pages[k]=n;
        for (i=p-1;i<=p+n;++i) busy[i]=1;
    }
    return 0;
}

#ifdef J19_GTT_EMU
int __stdcall gtt_test(void)
#else
int main(void)
#endif
{
    int rc=codec();
    if (!rc) rc=lifecycle();
    if (!rc) rc=fragmented();
#ifndef J19_GTT_EMU
    if (rc) fprintf(stderr,"GGTT FAIL at test_gtt.c:%d\n",rc);
    else puts("GGTT PASS: 16384 PTE vectors, lifetime/bounds, 5000 bitmap comparisons");
    return rc!=0;
#else
    return rc;
#endif
}

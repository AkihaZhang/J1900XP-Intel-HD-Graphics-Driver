/* No MMIO. Check every table access against a synthetic, bounded lease. */
#include "../tests/model_pt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"PT check %d: %s\n",__LINE__,#expr); exit(1); } } while (0)
typedef unsigned U;
typedef j19_gtt_handle H;
static j19_pt_model m;
static j19_page_table pt;
static j19_gtt_arena a;
static H scratch,h[2];
static U epochs;
static H alloc(U pages,U pfn,U writable)
{
    H handle;
    CHECK(!j19_gtt_alloc(&a,pages*4096,4096,&handle));
    CHECK(!j19_gtt_bind(&a,handle,pfn,pages,writable));
    CHECK(!j19_gtt_pin(&a,handle));
    return handle;
}
static U index_of(H handle)
{
    j19_gtt_region g;
    CHECK(!j19_gtt_describe(&a,handle,&g));
    return (g.gpu_base-PT_BASE)>>12;
}
static void setup(void)
{
    CHECK(!j19_gtt_init(&a,++epochs,PT_BASE,PT_LIMIT-PT_BASE));
    CHECK(!j19_gtt_reserve(&a,PT_BASE,4096));
    scratch=alloc(1,PT_SCRATCH>>12,0);
    h[0]=alloc(3,0x12345,1);
    h[1]=alloc(2,0xffffe,0);
    memset(&pt,0,sizeof pt);
    pt_init(&m,epochs);
    CHECK(j19_pt_open(&pt,&a,h[0],&pt_ops,&m)==J19_PT_BAD);
    CHECK(j19_pt_open(&pt,&a,h[1],&pt_ops,&m)==J19_PT_BAD);
    CHECK(!j19_pt_open(&pt,&a,scratch,&pt_ops,&m));
    CHECK(a.slots[scratch.slot].pins==2);
    CHECK(j19_pt_open(&pt,&a,scratch,&pt_ops,&m)==J19_PT_BAD);
}
static void cleared(void)
{
    CHECK(pt.state==J19_PT_CLOSED && !pt.count && !m.bad && !m.posted && !m.dirty);
    for (U i=0;i<PT_ENTRIES;i++) CHECK(m.cpu[i]==PT_SCRATCH && m.gpu[i]==PT_SCRATCH);
    CHECK(a.slots[scratch.slot].pins==1);
    for (U i=0;i<2;i++) {
        CHECK(a.slots[h[i].slot].pins==1);
        CHECK(!j19_gtt_unpin(&a,h[i]) && !j19_gtt_unbind(&a,h[i]) && !j19_gtt_release(&a,h[i]));
    }
    CHECK(j19_pt_drain(&pt)==J19_PT_BAD);
}
static void lifecycle(void)
{
    setup();
    H stale=h[0]; ++stale.generation;
    CHECK(j19_pt_install(&pt,scratch)==J19_PT_BAD);
    CHECK(j19_pt_install(&pt,stale)==J19_PT_BAD);
    m.idle=0;
    CHECK(j19_pt_install(&pt,h[0])==J19_PT_BUSY && !m.stores);
    m.idle=1;
    CHECK(!j19_pt_install(&pt,h[0]) && !j19_pt_install(&pt,h[1]));
    CHECK(j19_pt_install(&pt,h[0])==J19_PT_BAD);
    CHECK(!j19_pt_verify(&pt,h[1]) && j19_pt_remove(&pt,stale)==J19_PT_BAD);
    CHECK(!j19_pt_verify_all(&pt) && j19_pt_bound(&pt,h[0]) && !j19_pt_bound(&pt,stale));
    CHECK(pt.count==2 && m.stores==5 && m.flushes==2);
    U x=index_of(h[0]),y=index_of(h[1]);
    for (U i=0;i<PT_ENTRIES;i++) {
        U want=i>=x && i<x+3 ? 0x12345003+4096*(i-x):
               i>=y && i<y+2 ? 0xffffe001+4096*(i-y):PT_SCRATCH;
        CHECK(m.cpu[i]==want && m.gpu[i]==want);
    }
    m.epoch++;
    CHECK(j19_pt_remove(&pt,h[0])==J19_PT_BUSY && j19_pt_drain(&pt)==J19_PT_BUSY);
    CHECK(m.stores==5 && a.slots[h[0].slot].pins==2);
    m.epoch--;
    CHECK(!j19_pt_remove(&pt,h[0]) && pt.count==1);
    CHECK(j19_pt_verify(&pt,h[0])==J19_PT_BAD);
    CHECK(!j19_pt_install(&pt,h[0]));
    CHECK(!j19_pt_drain(&pt) && m.flushes==5);
    cleared();
}
static void foreign(void)
{
    for (U i=0;i<5;i++) {
        setup();
        U ix=index_of(h[0])+i-1;
        m.cpu[ix]=0x12345003; /* even a plausible translation is not ours */
        CHECK(j19_pt_install(&pt,h[0])==J19_PT_CONFLICT && !m.stores);
        CHECK(pt.state==J19_PT_FROZEN && !pt.count);
        CHECK(!j19_pt_drain(&pt) && m.cpu[ix]==0x12345003);
        m.cpu[ix]=PT_SCRATCH;
        cleared();
    }
    for (U i=0;i<4;i++) {
        setup();
        CHECK(!j19_pt_install(&pt,h[0]) && !j19_pt_install(&pt,h[1]));
        U ix=index_of(h[1])+i-1,old=m.cpu[ix];
        m.cpu[ix]=0xcafe0003;
        CHECK(j19_pt_verify(&pt,h[1])==J19_PT_CONFLICT);
        CHECK(j19_pt_drain(&pt)==J19_PT_CONFLICT && m.stores==5);
        CHECK(a.slots[h[0].slot].pins==2 && a.slots[h[1].slot].pins==2);
        m.cpu[ix]=old;
        CHECK(!j19_pt_drain(&pt));
        cleared();
    }
}
static U inject(U operation,U fail,U before)
{
    setup();
    CHECK(!j19_pt_install(&pt,h[1]));
    if (operation) CHECK(!j19_pt_install(&pt,h[0]));
    m.steps=0; m.fail=fail; m.before=before;
    int rc=!operation?j19_pt_install(&pt,h[0]):operation==1?j19_pt_remove(&pt,h[0]):
           operation==2?j19_pt_verify(&pt,h[0]):operation==3?j19_pt_verify_all(&pt):j19_pt_drain(&pt);
    U steps=m.steps;
    if (fail) {
        CHECK(rc && steps==fail);
        CHECK(pt.state==J19_PT_FROZEN || (rc==J19_PT_BUSY && fail==1));
        for (U i=0;i<2;i++) {
            CHECK(a.slots[h[i].slot].pins==1+!!pt.span[h[i].slot].pages);
            CHECK(j19_gtt_unbind(&a,h[i])==J19_GTT_BUSY);
        }
        if (pt.state==J19_PT_FROZEN) {
            CHECK(j19_pt_verify(&pt,h[1])==J19_PT_BAD);
            CHECK(j19_pt_install(&pt,h[0])==J19_PT_BAD && steps==m.steps);
        }
        m.fail=0;
    } else CHECK(!rc);
    if (pt.state!=J19_PT_CLOSED) CHECK(!j19_pt_drain(&pt));
    cleared();
    return steps;
}
int main(void)
{
    lifecycle();
    foreign();
    U n=0;
    for (U action=0;action<5;action++) {
        U steps=inject(action,0,0);
        for (U i=1;i<=steps;i++) for (U when=0;when<=1;when++) {
            inject(action,i,when); ++n;
        }
    }
    printf("PASS: GGTT install/verify/remove/drain, guard and ownership checks, %u injected failures\n",n);
    return 0;
}

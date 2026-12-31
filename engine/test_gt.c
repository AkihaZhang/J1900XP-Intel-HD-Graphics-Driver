/* Forcewake handshakes and the shared VLV FIFO, using a fake UC BAR. */
#include "j19_gt.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
typedef unsigned U;
enum { R=0x1300b0/4,A=R+1,M=R+2,B=R+3, W=0x130090/4,S=W+1,
       FIFO=0x120008/4,DBG=FIFO-2, SET=0x10001,CLR=0x10000 };
_Alignas(4096) static U bar[J19_BAR0_BYTES/4];
static j19_forcewake g;
static U waits,hold,delay,freeze,lost,refuse,credits;
static int claim(void *p,U epoch,U why)
{
    return p==&g && epoch==3 && why==J19_GT_POWER && hold;
}
static int sync_bar(void *p,U how) { return p==&g && how; }
static int tick(void *p)
{
    assert(p==&g && hold);
    ++waits;
    if (refuse) return 0;
    if (waits==lost) { hold=0; return 1; }
    if (waits<delay) return 1;
    if (!(freeze&1)) bar[A]=(bar[A]&~1u)|(bar[R]&1);
    if (!(freeze&2)) bar[B]=(bar[B]&~1u)|(bar[M]&1);
    if (credits) bar[FIFO]=credits;
    return 1;
}
static const j19_aperture m={bar,sizeof bar,0x0f318086,3,J19_WINDOW_REQUIRED,
                            0x100000,0x200000,&g,claim,sync_bar,tick,&g};
static void reset(void)
{
    memset(&g,0,sizeof g);
    memset(bar,0,sizeof bar);
    waits=delay=freeze=lost=refuse=credits=0;
    hold=1;
    bar[W]=bar[S]=1;
    bar[A]=2; bar[B]=8; /* unrelated ACK bits do not grant kernel access */
    bar[FIFO]=21;
}
static void finish(void)
{
    freeze=refuse=lost=delay=0; hold=1;
    assert(j19_gt_end(&g) && j19_gt_end(&g));
    assert(!g.requested && !j19_gt_live(&m));
}
int main(void)
{
    for (U i=0;i<19;i++) {
        reset();
        j19_aperture bad=m;
        if (i==0) bad.pci_id=0x01628086;
        if (i==1) bad.bytes>>=1;
        if (i==2) ++bad.mmio;
        if (i==3) bad.flags^=1;
        if (i==4) bad.epoch=0;
        if (i==5) bad.pause=NULL;
        if (i==6) bad.confirm=NULL;
        if (i==7) bad.barrier=NULL;
        if (i==8) bad.wake=NULL;
        if (i==9) bar[W]=0;
        if (i==10) bar[S]=0;
        if (i==11) bar[S]=3;
        if (i==12) bar[W]=UINT_MAX;
        if (i==13) bar[S]=UINT_MAX;
        if (i==14) bar[DBG]=8;
        if (i==15) bar[A]=UINT_MAX;
        if (i==16) bar[A]|=1,freeze=1;
        if (i==17) hold=0;
        if (i==18) bar[R]=1;
        assert(!j19_gt_begin(&bad) && !g.requested && !bar[M]);
        assert(bar[R]==(i==18) && waits==(i==16?50u:0u));
        finish();
    }
    reset();
    bar[M]=1;
    assert(!j19_gt_begin(&m) && g.requested==1 && bar[R]==SET && bar[M]==1);
    finish();
    assert(bar[R]==CLR && bar[M]==1); /* no clear of a pre-existing request */
    reset();
    freeze=2;
    assert(!j19_gt_begin(&m) && g.requested==3 && waits==51);
    finish();
    reset();
    lost=1;
    assert(!j19_gt_begin(&m) && !j19_gt_end(&g) && g.requested==3);
    assert(bar[R]==SET && bar[M]==SET);
    finish();
    reset();
    delay=50;
    assert(j19_gt_begin(&m) && waits==50 && !j19_gt_begin(&m));
    assert(j19_gt_live(&m) && bar[R]==SET && bar[M]==SET);
    assert(bar[A]==3 && bar[B]==9);
    for (U i=0;i<128;i++) {
        waits=0;
        bar[FIFO]=0xa0000000|i;
        assert(j19_gt_fifo(&m,1)==(i>20));
        assert(waits==(i>20?0u:10u));
    }
    bar[FIFO]=UINT_MAX;
    assert(!j19_gt_fifo(&m,1));
    waits=0; credits=21; delay=10; bar[FIFO]=20;
    assert(!j19_gt_fifo(&m,0) && !waits);
    assert(j19_gt_fifo(&m,1) && waits==10);
    waits=0; refuse=1; bar[FIFO]=0;
    assert(!j19_gt_fifo(&m,1) && waits==1);
    refuse=delay=0;
    bar[DBG]=4;
    assert(!j19_gt_fifo(&m,1) && bar[DBG]==4);
    bar[DBG]=0;
    bar[B]=UINT_MAX;
    assert(!j19_gt_live(&m));
    bar[B]=9;
    j19_aperture copy=m;
    copy.epoch++;
    assert(!j19_gt_live(&copy));
    g.window=&g;
    assert(!j19_gt_end(&g));
    g.window=NULL;
    freeze=1;
    assert(!j19_gt_end(&g) && g.requested==1 && !j19_gt_live(&m));
    assert(bar[M]==CLR && bar[B]==8);
    finish();
    assert(bar[R]==CLR && bar[A]==2);
    for (U i=0;i<sizeof bar/4;i++) if (i!=R && i!=M && i!=A && i!=B &&
        i!=W && i!=S && i!=FIFO) assert(!bar[i]);
    puts("PASS: VLV two-domain forcewake, masked release retry, 128 FIFO levels and bounded waits");
}

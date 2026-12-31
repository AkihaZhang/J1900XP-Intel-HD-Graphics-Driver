/* TEST IMAGE ONLY: private fake BAR, DMA, process and clock. Completion is
 * modeled from the packet bytes, never from a production "complete" hook. */
#include "../hal/j19_owner.h"
typedef unsigned U;
typedef unsigned char Byte;
enum { PAGE=4096, DMA=0x100000, USER=0x11000000, PHYS=0x3000000,
       EPOCH=1, GPU=0x1000000, RANGE=0x200000, PTE=J19_GTTADR/4+GPU/PAGE };
_Alignas(PAGE) static U mmio[J19_BAR0_BYTES/4];
_Alignas(PAGE) static Byte backing[DMA],stage[DMA];
static j19_owner o;
static j19_forcewake wake;
static j19_pool pool;
static j19_gtt_arena arena;
static j19_link link;
static j19_gtt_handle scratch;
static U fault,pid,now,stopped,bad,waits,commits,maps,limit,checks;
static U aliases[DMA/PAGE],clients[DMA/PAGE];
static U lengths[4],issuers[4];
static Byte snaps[4][65536],sys_copy[DMA];
static Byte answers[65536];
static U room=65536,writes;
static U copied,delivered;
enum { SYSTEM=0x12000000 };

static int held(void *p,U epoch) { return p==&o && epoch==EPOCH && fault!=7; }
static int confirm(void *p,U epoch,U what)
{
    if (!held(p,epoch)) return 0;
    if (what==J19_GT_POWER) return 1;
    if (what==J19_GT_ACCESS) return !stopped && fault!=8;
    if (what==J19_GT_IDLE) return !o.window.port.busy;
    return what==J19_GT_STOPPED && stopped && fault!=9;
}
static int pause_gt(void *p)
{
    if (!held(p,EPOCH)) return 0;
    mmio[0x1300b4/4]=mmio[0x1300b0/4]&1;
    if (fault!=27) mmio[0x1300bc/4]=mmio[0x1300b8/4]&1;
    return 1;
}
static int barrier(void *p,U how)
{
    ++checks;
    return held(p,EPOCH) && (how==J19_RELEASE || how==J19_ACQUIRE) &&
        !(fault==6 && how==J19_RELEASE) && !(fault==10 && how==J19_ACQUIRE) &&
        !(fault==11 && checks==4);
}
static BOOL stop(void *p,U epoch)
{
    if (!held(p,epoch) || fault==5) return FALSE;
    stopped=1;
    return TRUE;
}
static U process(void *p) { return p==&o?pid:0; }
static U ticks(void *p) { return p==&o?now:0; }
static ULONG_PTR expose(void *p,U who,ULONG_PTR base,U at,U n,DWORD flags)
{
    (void)flags;
    if (fault==1 || who!=process(p) || base!=USER || !n || n>DMA ||
        at>DMA-n || ((at|n)&4095) || aliases[at/PAGE]) return 0;
    aliases[at/PAGE]=n;
    clients[at/PAGE]=who;
    ++maps;
    /* The modeled process has its own bytes. A stale pointer after hide
     * cannot change the kernel copy, even if this test writes through it. */
    j19_copy((Byte *)base+at,stage+at,n);
    return base+at+(fault==2?4:0);
}
static BOOL hide(void *p,U who,U at,U n)
{
    if (fault==3) return FALSE;
    if (p!=&o || !maps || at>=DMA || aliases[at/PAGE]!=n || clients[at/PAGE]!=who) {
        ++bad;
        return FALSE;
    }
    aliases[at/PAGE]=0;
    --maps;
    j19_copy(stage+at,(Byte *)USER+at,n);
    return TRUE;
}
static const Byte *capture(void *p,U who,U kind,const void *token,U off,U n)
{
    U i=kind-1;
    if (i>=4 || (U)token!=0x90000000u+kind || who!=process(p) ||
        who!=issuers[i] || off>lengths[i] || n>lengths[i]-off) return NULL;
    return snaps[i]+off;
}
/* Separate live command surface. Model capacity independently of the
 * submitted length and leave canaries around each returned record. */
static U reply(void *p,U who,const void *token,U off,const void *data,U n)
{
    if (p!=&o || (U)token!=0x90000001 || who!=pid || who!=issuers[0] ||
        off>room || n>room-off || fault==25) return 0;
    if (!data) return room-off;
    if (fault==26) return 0;
    ++writes;
    j19_copy(answers+off,data,n);
    return n;
}
/* Only in the fixture. The mock OS owns one bounded user range and
 * verifies the live association before making the packed private copy. */
static BOOL system_valid(void *p,const j19_system *s)
{
    if (s->owner!=process(p) || s->token<SYSTEM || s->token>=SYSTEM+DMA ||
        s->pitch*s->height>SYSTEM+DMA-s->token) return FALSE;
    DD_SURFACE_LOCAL *l=(DD_SURFACE_LOCAL *)s->local;
    DD_SURFACE_GLOBAL *g=l->lpGbl;
    return g && (!s->id || (l->lpSurfMore && l->lpSurfMore->dwSurfaceHandle==s->id)) &&
        (U)g==s->global && g->fpVidMem==s->token && g->wWidth==s->width &&
        g->wHeight==s->height && (U)g->lPitch==s->pitch &&
        s->caps==l->ddsCaps.dwCaps && j19_native_format(&o.device,&g->ddpfSurface,s->alpha);
}
static const Byte *snapshot(void *p,const j19_system *s,const j19_dp2_rect *r)
{
    if (!system_valid(p,s) || fault==21 || (fault==22 && copied)) return NULL;
    U bpp=o.device.bpp,stride=(r->right-r->left)*bpp;
    for (U y=r->top;y<r->bottom;y++)
        j19_copy(sys_copy+(y-r->top)*stride,(Byte *)s->token+y*s->pitch+r->left*bpp,stride);
    ++copied;
    return sys_copy;
}
static BOOL store(void *p,const j19_system *s,const j19_dp2_rect *r,const Byte *src)
{
    if (!system_valid(p,s) || fault==23) return FALSE;
    if (o.window.port.busy || o.device.writing || o.device.flow.count ||
        !commits || src<stage || src>=stage+DMA) { ++bad; return FALSE; }
    U bpp=o.device.bpp,stride=(r->right-r->left)*bpp;
    for (U y=r->top;y<r->bottom;y++)
        j19_copy((Byte *)s->token+y*s->pitch+r->left*bpp,src+(y-r->top)*stride,stride);
    ++delivered;
    return TRUE;
}
/* Read the modeled GGTT, independently of the pool allocator. */
static U *translate(U gpu,U mask)
{
    if (gpu<GPU || gpu>=GPU+RANGE || (gpu&3)) return NULL;
    U entry=mmio[PTE+(gpu-GPU)/PAGE];
    if ((entry&4095)!=mask || entry<PHYS+PAGE || entry>=PHYS+DMA) return NULL;
    return (U *)(backing+((entry&~4095u)-PHYS)+(gpu&4095));
}
static int complete(U engine)
{
    if (engine<1 || engine>2 || engine!=o.window.port.busy || stopped) return 0;
    U *reg=mmio+(engine==1?0x2030:0x22030)/4;
    U head=reg[1]&4095,tail=reg[0];
    U *ring=translate(reg[2],1),addr,serial,epoch;
    if (!ring || head==tail || tail>4095 || (tail&7)) return 0;
    if (engine==1) {
        if (ring[head/4]!=0x18800000) return 0;
        U *batch=translate(ring[head/4+1],1);
        if (!batch) return 0;
        U i;
        for (i=5;i<J19_BATCH_WORDS;i++) if (batch[i]==0x05000000 &&
             batch[i-5]==0x7a000003 && batch[i-4]==0x11450a1) break;
        if (i==J19_BATCH_WORDS) return 0;
        addr=batch[i-3]; serial=batch[i-2]; epoch=batch[i-1];
    } else {
        U *flush=ring+((tail-16)&4095)/4;
        if (flush[0]!=0x13004002 || !(flush[1]&4)) return 0;
        addr=flush[1]&~4u; serial=flush[2]; epoch=flush[3];
    }
    U *done=translate(addr,3);
    if (!done || epoch!=EPOCH || serial!=commits+1 ||
        addr!=o.device.flow.address+(engine-1)*64) return 0;
    done[0]=serial; done[1]=epoch;
    reg[1]=((reg[1]&0xffe00000u)+((tail<head)<<21))|tail;
    ++commits;
    return 1;
}
static BOOL wait(void *p,U engine,U left)
{
    limit=left;
    ++waits;
    if (p!=&o || !left || left>50 || fault==4) return FALSE;
    if (fault==12) { now+=left; return TRUE; }
    if (fault==13) return TRUE;
    if (complete(engine)) return TRUE;
    ++bad;
    return FALSE;
}
static int start(U arg,U *out)
{
    j19_config cfg={800,600,3200,4,524288,50,J19_CONSTANT_ABSOLUTE,16};
    j19_dma_grant g={(U *)backing,PHYS,0,DMA,EPOCH,J19_MAP_REQUIRED,&o,held};
    j19_aperture m={mmio,sizeof mmio,0x0f318086,EPOCH,J19_WINDOW_REQUIRED,
                    GPU,GPU+RANGE,&o,confirm,barrier,pause_gt,&wake};
    j19_platform host={&o,stage,DMA,process,ticks,expose,hide,capture,snapshot,store,wait,stop,reply};
    j19_layout layout;
    if (arg==2 || arg==16) {
        cfg.pitch=1600; cfg.bpp=2; host.capture=NULL;
        if (arg==16) cfg.urb_kb=0;
    }
    else if (arg==33) cfg.constant_mode=J19_CONSTANT_RELATIVE;
    else if (arg!=32) return 0;
    pid=77;
    if (j19_gtt_init(&arena,EPOCH,GPU,RANGE) || !j19_pool_open(&pool,&arena,&g) ||
        !j19_pool_new(&pool,J19_DMA_SCRATCH,PAGE,&scratch)) return 0;
    for (U i=0;i<RANGE/PAGE;i++) mmio[PTE+i]=PHYS|1;
    if (fault==14) host.stage=backing;
    if (fault==15) host.stage=(Byte *)mmio;
    if (fault==16) cfg.budget=DMA;
    if (fault==17) cfg.urb_kb=15;
    if (fault==18) host.wait=NULL;
    if (fault==19) m.bytes/=2;
    mmio[0x130090/4]=mmio[0x130094/4]=1;
    mmio[0x120008/4]=21;
    mmio[0x209c/4]=1u<<14;
    mmio[0x20c0/4]=arg==33?0x80:0xc0;
    if (fault==28) mmio[0x20c0/4]^=0x40;
    if (fault==29) mmio[0x2229c/4]=1u<<9;
    if (fault==30) mmio[0x229c/4]=1u<<9;
    if (!j19_gt_begin(&m)) return 0;
    if (!j19_owner_prepare(&o,&pool,&m,scratch,&host,&cfg,&layout)) return 0;
    if (layout.epoch!=EPOCH || link.device || j19_owner_prepare(&o,&pool,&m,scratch,&host,&cfg,&layout)) return 0;
    for (U i=0;i<2;i++) {
        U *reg=mmio+(i?0x22030:0x2030)/4;
        reg[2]=layout.ring[i];
        reg[3]=1;
        mmio[(i?0x4280:0x4080)/4]=layout.hwsp[i];
    }
    if (fault==20) mmio[0x22038/4]^=4096;
    if (!j19_owner_connect(&o,&link) || j19_owner_connect(&o,&link)) return 0;
    out[0]=(U)&link; out[1]=(U)DrvGetDirectDrawInfo;
    out[2]=(U)DrvEnableDirectDraw; out[3]=(U)DrvDisableDirectDraw; out[4]=USER;
    return 1;
}
static int close_owner(void)
{
    if (!j19_owner_close(&o) || !j19_owner_close(&o)) return 0;
    if (pool.state==J19_POOL_CLOSED) return 1;
    if (pool.count!=1 || maps || link.device || bad) return 0;
    for (U i=0;i<RANGE/PAGE;i++) {
        if (mmio[PTE+i]!=(PHYS|1)) return 0;
        mmio[PTE+i]=0;
    }
    return j19_gt_end(&wake) && j19_pool_free(&pool,scratch,J19_DMA_SCRATCH) &&
           j19_pool_close(&pool);
}
DWORD APIENTRY fixture_owner(U action,U arg,U *out)
{
    j19_device *d=&o.device;
    j19_render *r=&o.render;
    switch (action) {
    case 0: return start(arg,out);
    case 1: now+=arg; return j19_ready(d,NULL,TRUE);
    case 2:
        out[0]=pool.count-o.count-(pool.state==J19_POOL_OPEN);
        out[1]=maps; out[2]=commits; out[3]=d->used;
        out[4]=d->lost; out[5]=d->enabled; out[6]=bad; out[7]=pool.count;
        return 1;
    case 3: pid=arg; return 1;
    case 4: fault=arg; return 1;
    case 5: {
        U n=out[0];
        if (!arg || arg>4 || n>65536) return 0;
        j19_copy(snaps[arg-1],out+1,n);
        if (arg==1) {
            for (U i=0;i<128;i++) answers[i]=0xcc;
            j19_copy(answers,out+1,n);
        }
        lengths[arg-1]=n; issuers[arg-1]=pid;
        return 0x90000000u+arg;
    }
    case 6: out[0]=d->submitted; out[1]=r->pages; out[2]=r->count; out[3]=bad; return 1;
    case 7: return arg<r->count?(U)&r->plan[arg]:0;
    case 8: return arg<r->count?(U)&r->plan[arg].job:0;
    case 9: {
        if (arg>=r->count || r->plan[arg].kind!=J19_DP2_DRAW) return 0;
        U addr=r->plan[arg].job.ring[1]-PAGE;
        for (U i=0;i<3;i++) {
            U *p=translate(addr+i*PAGE,1);
            if (!p) return 0;
            j19_copy(out+i*1024,p,PAGE);
        }
        return 1;
    }
    case 10:
        out[0]=waits; out[1]=limit; out[2]=d->flow.count; out[3]=o.window.port.busy;
        out[4]=d->flow.fault; out[5]=stopped; out[6]=pool.count; out[7]=link.device!=NULL;
        out[8]=o.window.table.count; out[9]=o.window.state;
        return 1;
    case 11: return close_owner();
    case 12: return complete(o.window.port.busy);
    case 13: return (U)backing;
    case 14: return (U)mmio;
    case 15: now=arg; return 1;
    case 16: return (U)stage;
    case 17: out[0]=copied; out[1]=r->uploads; out[2]=pool.used; out[3]=delivered; return 1;
    case 18:
        if (arg>sizeof answers) return 0;
        room=arg;
        out[0]=writes;
        out[1]=(U)snaps[0];
        return (U)answers;
    default: return 0;
    }
}

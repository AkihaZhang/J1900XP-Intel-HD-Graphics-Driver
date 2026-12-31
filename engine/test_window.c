/* UC mappings, grants, HEAD and DMA completions are simulated here. */
#include "j19_window.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"window %d: %s\n",__LINE__,#x); exit(1); } } while (0)
typedef unsigned U;
typedef j19_gtt_handle H;
enum { PAGE=4096, PHYS=0x7150000, GPU=0x100000, RANGE=0x100000, EPOCH=81,
       PTE0=J19_GTTADR/4+GPU/PAGE, ENTRIES=RANGE/PAGE };
_Alignas(PAGE) static U mmio[J19_BAR0_BYTES/4];
_Alignas(PAGE) static U mem[64*1024];
static j19_pool pool;
static j19_window w;
static j19_forcewake wake;
static j19_flow q;
static j19_gtt_arena a;
static j19_channel channels[2];
static j19_dd_surface dst,src,z;
static j19_dp2_group group;
static j19_batch batch;
static j19_job jobs[3];
static H scratch,done,storage,up,down;
static U idle,stopped,held,power,fail_barrier,corrupt,barriers,deny;
static volatile U *receipts,*mapped;
static const U head[]={0x2034/4,0x22034/4};
static int own(void *cookie,U epoch) { return cookie==&a && epoch==EPOCH && held; }
static int confirm(void *cookie,U epoch,U what)
{
    if (!own(cookie,epoch) || !power || what==deny) return 0;
    if (what==J19_GT_POWER) return 1;
    if (what==J19_GT_ACCESS) return !stopped;
    if (what==J19_GT_IDLE) return idle;
    CHECK(what==J19_GT_STOPPED);
    return stopped;
}
static int pause_gt(void *cookie)
{
    if (!own(cookie,EPOCH)) return 0;
    mmio[0x1300b4/4]=mmio[0x1300b0/4]&1;
    mmio[0x1300bc/4]=mmio[0x1300b8/4]&1;
    return 1;
}
static int barrier(void *cookie,U direction)
{
    CHECK(own(cookie,EPOCH) && (direction==J19_RELEASE || direction==J19_ACQUIRE));
    if (corrupt && direction==J19_RELEASE) {
        mapped[corrupt]^=1;
        corrupt=0;
    }
    return ++barriers!=fail_barrier;
}
static H alloc(U role,U bytes)
{
    H h;
    CHECK(j19_pool_new(&pool,role,bytes,&h));
    CHECK(!j19_pt_install(&w.table,h));
    return h;
}
static U gpu(H h)
{
    j19_gtt_region r;
    CHECK(!j19_gtt_describe(&a,h,&r));
    return r.gpu_base;
}
static void start(void)
{
    memset(&pool,0,sizeof pool);
    memset(&w,0,sizeof w);
    memset(&wake,0,sizeof wake);
    memset(mmio,0,sizeof mmio);
    memset(mem,0xcc,sizeof mem);
    up.epoch=down.epoch=0;
    idle=power=held=1;
    stopped=corrupt=fail_barrier=barriers=deny=0;
    CHECK(!j19_gtt_init(&a,EPOCH,GPU,RANGE));
    j19_dma_grant g={mem,PHYS,0,sizeof mem,EPOCH,J19_MAP_REQUIRED,&a,own};
    j19_aperture m={mmio,sizeof mmio,0x0f318086,EPOCH,J19_WINDOW_REQUIRED,
                    GPU,GPU+RANGE,&a,confirm,barrier,pause_gt,&wake};
    mmio[0x130090/4]=mmio[0x130094/4]=1;
    mmio[0x120008/4]=21;
    mmio[0x209c/4]=1u<<14;
    mmio[0x20c0/4]=0xc0;
    CHECK(j19_pool_open(&pool,&a,&g));
    CHECK(j19_pool_new(&pool,J19_DMA_SCRATCH,PAGE,&scratch));
    for (U i=0;i<ENTRIES;i++) mmio[PTE0+i]=PHYS|1;
    CHECK(!j19_window_open(&w,&m,&pool,scratch) && !w.state);
    CHECK(j19_gt_begin(&m) && j19_gt_live(&m));
    for (U i=0;i<11;i++) {
        j19_aperture x=m;
        if (i==0) x.bytes/=2;
        if (i==1) x.mmio=mem;
        if (i==2) x.mmio++;
        if (i==3) x.pci_id=0x01628086;
        if (i==4) x.flags&=~J19_PTE_PROTECTED;
        if (i==5) x.flags&=~J19_VLV_B0_PLUS;
        if (i==6) x.barrier=NULL;
        if (i==7) x.confirm=NULL;
        if (i==8) x.start+=PAGE;
        if (i==9) x.end+=PAGE;
        if (i==10) ++x.epoch;
        CHECK(!j19_window_open(&w,&x,&pool,scratch) && !w.state);
    }
    CHECK(j19_window_open(&w,&m,&pool,scratch));
    CHECK(!j19_gt_end(&wake) && wake.window==&w);
    done=alloc(J19_DMA_RECEIPTS,PAGE);
    CHECK(!j19_flow_init(&q,&a,done,4088,4080,50));
    for (U i=0;i<2;i++) {
        channels[i].ring=alloc(J19_DMA_RING,PAGE);
        channels[i].hwsp=alloc(J19_DMA_HWSP,PAGE);
        U n=head[i];
        mmio[n+1]=gpu(channels[i].ring);
        mmio[n]=mmio[n-1]=q.tail[i];
        mmio[n+2]=1;
        mmio[(i?0x4280:0x4080)/4]=gpu(channels[i].hwsp);
    }
    storage=alloc(J19_DMA_BATCH,J19_DRAW_STORAGE);
    dst=(j19_dd_surface){alloc(J19_DMA_COLOR,64*256+64),64,64,256,J19_BLT_LINEAR_XRGB8888};
    src=(j19_dd_surface){alloc(J19_DMA_COLOR,6*64+64),8,6,64,J19_BLT_LINEAR_XRGB8888};
    z=(j19_dd_surface){alloc(J19_DMA_DEPTH,8192),64,64,128,J19_D16_Y};
    receipts=j19_pool_view(&pool,done,J19_DMA_RECEIPTS,0,PAGE);
    mapped=j19_pool_view(&pool,storage,J19_DMA_BATCH,0,J19_DRAW_STORAGE);
    CHECK(receipts && mapped && !j19_pt_verify_all(&w.table));
}
static void attach(void)
{
    start();
    CHECK(j19_window_engines(&w,done,channels,&q));
    CHECK(w.port.state==J19_PORT_READY && !w.port.busy);
}
static void close_window(void)
{
    CHECK(!j19_window_close(&w));
    stopped=idle=1;
    CHECK(j19_window_stop(&w) && j19_window_close(&w));
    CHECK(w.table.state==J19_PT_CLOSED && !w.table.count);
    for (U i=0;i<ENTRIES;i++) CHECK(mmio[PTE0+i]==(PHYS|1));
    CHECK(!mmio[PTE0-1] && !mmio[PTE0+ENTRIES]);
    CHECK(j19_pool_free(&pool,src.handle,J19_DMA_COLOR));
    CHECK(j19_pool_free(&pool,dst.handle,J19_DMA_COLOR));
    if (up.epoch) CHECK(j19_pool_free(&pool,up,J19_DMA_UPLOAD));
    if (down.epoch) CHECK(j19_pool_free(&pool,down,J19_DMA_READBACK));
    CHECK(j19_pool_free(&pool,z.handle,J19_DMA_DEPTH));
    CHECK(j19_pool_free(&pool,storage,J19_DMA_BATCH));
    for (U i=0;i<2;i++) {
        CHECK(j19_pool_free(&pool,channels[i].ring,J19_DMA_RING));
        CHECK(j19_pool_free(&pool,channels[i].hwsp,J19_DMA_HWSP));
    }
    CHECK(j19_pool_free(&pool,done,J19_DMA_RECEIPTS));
    /* The simulated external owner releases its scratch translations last. */
    for (U i=0;i<ENTRIES;i++) mmio[PTE0+i]=0;
    CHECK(j19_pool_free(&pool,scratch,J19_DMA_SCRATCH));
    CHECK(j19_pool_close(&pool));
    CHECK(j19_gt_end(&wake) && j19_gt_end(&wake));
    CHECK(mmio[0x1300b0/4]==65536 && mmio[0x1300b8/4]==65536);
}
static void prepare(U depth)
{
    U n=q.next;
    j19_dd_rect whole={0,0,64,64},r={4,2,12,8},source={0,0,8,6};
    CHECK(j19_engine_blt(&a,&dst,&whole,NULL,NULL,0xff201b14,done,n,&jobs[0]));
    j19_texture t={src,0};
    if (!depth) CHECK(j19_engine_stretch(&group,&dst,&whole,&src,&source,0));
    else {
        memset(&group,0,sizeof group);
        group.first.kind=J19_DP2_CLEAR;
        group.first.data.clear=(j19_dp2_clear){0xffff0000,{0,0,64,64},3,0x3f800000};
        CHECK(j19_engine_depth_clear(&group));
    }
    CHECK(j19_engine_group(&a,&dst,storage,done,2,16,n+1,&group,depth?NULL:&t,
                           depth?&z:NULL,&batch,&jobs[1]));
    CHECK(j19_engine_blt_op(&a,J19_DD_KEY,&dst,&r,&src,&source,0xff,done,n+2,&jobs[2]));
}
static void constants(void)
{
    attach();
    prepare(0);
    U i=0;
    while (i<batch.count && batch.dw[i]!=0x78150005) ++i;
    CHECK(i+7<=batch.count && batch.pipe.dw[25]==0 && batch.pipe.dw[27]==1);
    CHECK(j19_window_upload(&w,storage,&batch,jobs+1));
    U base=batch.pipe.base|J19_MATRIX|1u;
    const U bad[][3]={{0,base,0},{2,J19_MATRIX|1u,0},{6,base+32,0},
                     {3,base,0},{2,base,base},{0x10002,base,0}};
    for (U n=0;n<sizeof bad/sizeof bad[0];n++) {
        /* Both command copies agree. Only the address check can catch it. */
        batch.pipe.dw[25]=batch.dw[i+1]=bad[n][0];
        batch.pipe.dw[27]=batch.dw[i+3]=bad[n][1];
        batch.pipe.dw[28]=batch.dw[i+4]=bad[n][2];
        CHECK(j19_engine_image(&a,storage,&batch,jobs+1,w.image,sizeof w.image));
        CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
        CHECK(!w.ready[storage.slot].serial && mapped[1024+i+3]==1);
    }
    close_window();
}
static void work(void)
{
    attach();
    j19_post post;
    j19_sample sample;
    U wraps[2]={0};
    const j19_job *list[]={jobs,jobs+1,jobs+2};
    for (U n=0;n<1024;n++) {
        prepare(n&1);
        CHECK(j19_window_upload(&w,storage,&batch,jobs+1));
        for (U i=0;i<3072;i++) CHECK(mapped[i]==w.image[i]);
        CHECK(!j19_pt_verify_all(&w.table));
        CHECK(!j19_flow_start(&q,list,3,n,&post));
        for (U i=0;i<3;i++) {
            U engine=post.engine,ix=engine-1,seq=q.next;
            U *r=mmio+head[ix];
            CHECK(j19_window_post(&w,&post));
            CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
            idle=0;
            volatile U *ring=j19_pool_view(&pool,channels[ix].ring,J19_DMA_RING,0,PAGE);
            CHECK(r[-1]==post.tail && (r[0]&4095)==post.start);
            for (U k=0;k<post.pad/4;k++) CHECK(!ring[post.start/4+k]);
            U off=post.pad?0:post.start/4;
            for (U k=0;k<post.count;k++) CHECK(ring[off+k]==jobs[i].ring[k]);
            CHECK(j19_window_sample(&w,engine,&sample));
            CHECK(j19_flow_advance(&q,&sample,n+1,&post)==J19_FLOW_WAIT && !post.count);
            if (r[-1]<(r[0]&4095)) ++wraps[ix];
            r[0]=wraps[ix]<<21|r[-1];
            CHECK(j19_window_sample(&w,engine,&sample));
            CHECK(j19_flow_advance(&q,&sample,n+1,&post)==J19_FLOW_WAIT && !post.count);
            receipts[ix*16]=seq; receipts[ix*16+1]=EPOCH;
            idle=1;
            CHECK(j19_window_sample(&w,engine,&sample));
            CHECK(j19_flow_advance(&q,&sample,n+1,&post)==(i==2?J19_FLOW_OK:J19_FLOW_WAIT));
        }
    }
    CHECK(q.next==3073 && wraps[0] && wraps[1]>20);
    printf("PASS: 3072 typed mapped posts, %u RCS and %u BCS wraps, D16 and texture images\n",
           wraps[0],wraps[1]);
    close_window();
}
static void faults(void)
{
    for (U i=0;i<5;i++) {
        start();
        U *reg=i==0?mmio+0x4280/4:i==1?mmio+0x203c/4:i==2?mmio+0x22038/4:
               i==3?mmio+0x2034/4:mmio+0x22030/4;
        *reg^=4;
        CHECK(!j19_window_engines(&w,done,channels,&q));
        CHECK(w.state==J19_W_FAILED);
        close_window();
    }
    attach();
    const j19_pt_ops *ops=w.table.ops;
    const j19_bus *bus=w.port.io;
    U u;
    CHECK(!ops->read32(&w,J19_GTTADR, &u) && !ops->read32(&w,PTE0*4+1,&u));
    CHECK(!ops->write32(&w,PTE0*4,PHYS|1)); /* unused guard */
    CHECK(!ops->write32(&w,(PTE0+ENTRIES)*4,PHYS|1));
    CHECK(!ops->write32(&w,J19_GFX_FLSH_CNTL,0));
    CHECK(!ops->write32(&w,J19_GTTADR+(gpu(done)>>10),PHYS|3));
    CHECK(!bus->read(&w,0x22080,&u) && !bus->tail(&w,0x2030,8));
    CHECK(!bus->put(&w,0,0,&u,2) && !bus->put(&w,1,4088,&u,4));
    CHECK(!bus->receipt(&w,8,&u,&u));
    CHECK(!mmio[0x22080/4] && !mmio[PTE0-1] && !mmio[PTE0+ENTRIES]);
    prepare(0);
    batch.pipe.page[16]=0x24000000; /* 565 RT and BGRX source */
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    batch.pipe.page[16]=0x23000000;
    batch.pipe.page[J19_TEXTURE/4]=0x24000000;
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    prepare(1);
    batch.pipe.page[16]=0x24000000; /* no D16 writes with a 565 target */
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    batch.pipe.page[16]=0x23000000;
    CHECK(!j19_window_upload(&w,dst.handle,&batch,jobs+1));
    batch.dw[22]^=1;
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    batch.dw[22]^=1;
    batch.pipe.page[17]=gpu(channels[1].ring);
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    batch.pipe.page[17]=gpu(dst.handle);
    corrupt=3040; /* simulated corruption in prefetch guard */
    CHECK(!j19_window_upload(&w,storage,&batch,jobs+1));
    CHECK(w.state==J19_W_FAILED && !w.ready[storage.slot].serial);
    close_window();

    for (U i=0;i<11;i++) {
        attach();
        prepare(0);
        j19_post p;
        const j19_job *list[]={jobs};
        if (i==0) jobs[0].ring[4]=gpu(done);
        if (i==1) jobs[0].ring[4]=gpu(channels[0].hwsp);
        if (i==2) jobs[0].ring[3]=0x7fff7fff;
        if (i==3) jobs[0].ring[1]^=1u<<16;
        if (i==4) {
            list[0]=jobs+1; /* no materialized batch */
            jobs[1].serial=1;
        }
        if (i==5) {
            CHECK(j19_window_upload(&w,storage,&batch,jobs+1));
            CHECK(!j19_pt_remove(&w.table,src.handle));
            CHECK(j19_pool_free(&pool,src.handle,J19_DMA_COLOR));
            src.handle=alloc(J19_DMA_COLOR,6*64+64);
            CHECK(jobs[1].serial==2 && q.next==1);
            list[0]=jobs+1;
            ++q.next; ++w.port.next;
        }
        CHECK(j19_flow_start(&q,list,1,0,&p)==J19_FLOW_OK);
        if (i==6) held=0;
        if (i==7) power=0;
        if (i==8) fail_barrier=barriers+1;
        if (i==9) p.words[3]++;
        if (i==10) deny=J19_GT_ACCESS;
        CHECK(!j19_window_post(&w,&p) && !j19_window_post(&w,&p));
        CHECK(w.state==J19_W_FAILED && mmio[head[0]-1]==4088 && mmio[head[1]-1]==4080);
        power=held=1; deny=0;
        CHECK(!j19_window_stop(&w) && !j19_pool_free(&pool,storage,J19_DMA_BATCH));
        close_window();
    }
    attach();
    prepare(0);
    const j19_job *list[]={jobs};
    j19_post post;
    j19_sample sample;
    CHECK(!j19_flow_start(&q,list,1,0,&post) && j19_window_post(&w,&post));
    CHECK(w.port.busy && !j19_window_stop(&w));
    CHECK(!j19_window_sample(&w,post.engine,&sample) && !j19_window_close(&w));
    CHECK(j19_pt_bound(&w.table,storage));
    stopped=1;
    CHECK(j19_window_stop(&w));
    U index=PTE0+(gpu(storage)-GPU)/PAGE,saved=mmio[index];
    mmio[index]=0x80860001;
    CHECK(!j19_window_close(&w) && mmio[index]==0x80860001);
    CHECK(!j19_pool_free(&pool,storage,J19_DMA_BATCH));
    mmio[index]=saved;
    fail_barrier=barriers+1;
    CHECK(!j19_window_close(&w) && w.table.count);
    CHECK(!j19_pool_free(&pool,storage,J19_DMA_BATCH));
    stopped=0;
    close_window();
    puts("PASS: reject wrong mappings, altered batches, stale sources, lost ownership and unsafe stop");
}
static void transfers(void)
{
    for (U i=0;i<8;i++) {
        attach();
        up=alloc(J19_DMA_UPLOAD,6*64);
        down=alloc(J19_DMA_READBACK,6*64);
        j19_dd_rect r={0,0,8,6};
        U op=i==0?J19_DD_FILL:i==1?J19_DD_KEY:J19_DD_COPY;
        j19_job *j=jobs;
        CHECK(j19_engine_blt_op(&a,op,&dst,&r,i?&src:NULL,i?&r:NULL,0,done,1,j));
        if (i<=2 || i==5 || i==6) { j->ring[4]=gpu(down); j->ring[1]=(j->ring[1]&~65535u)|64; }
        if (i==2 || i==7) j->ring[7]=gpu(up);
        if (i==3) j->ring[7]=gpu(down);
        if (i==4) j->ring[4]=gpu(up);
        if (i==5) j->ring[2]=1;
        const j19_job *list[]={j};
        j19_post p;
        CHECK(j19_flow_start(&q,list,1,0,&p)==J19_FLOW_OK);
        CHECK(!!j19_window_post(&w,&p)==(i>=6));
        CHECK((mmio[head[1]-1]!=4080)==(i>=6));
        close_window();
    }
    puts("PASS: reject invalid temporary page roles and offsets, accept two copy directions");
}
int main(void) { constants(); work(); faults(); transfers(); return 0; }

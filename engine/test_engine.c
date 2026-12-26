/* Pure C host stress tests for the serialized RCS/BCS owner. */
#include "j19_flow.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"engine %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define OK(x) CHECK((x)==J19_FLOW_OK)
typedef unsigned U;
static j19_gtt_arena a;
static j19_gtt_handle status,storage;
static j19_dd_surface rt;
static j19_batch batch;
static j19_job fill,draw;
static j19_flow q;
static j19_dp2_draw tri;
static U image[J19_DRAW_STORAGE/4+1];

static j19_gtt_handle allocate(U pages,U pfn,U rw)
{
    j19_gtt_handle h;
    CHECK(!j19_gtt_alloc(&a,4096*pages,4096,&h));
    CHECK(!j19_gtt_bind(&a,h,pfn,pages,rw));
    CHECK(!j19_gtt_pin(&a,h));
    return h;
}
static void init(void)
{
    CHECK(!j19_gtt_init(&a,77,0x100000,0x400000));
    status=allocate(1,0x3000,1);
    storage=allocate(3,0x4000,0);
    rt.handle=allocate(4,0x5000,1);
    rt.width=rt.height=64; rt.pitch=256; rt.format=J19_BLT_LINEAR_XRGB8888;
    tri.triangle.fvf=0x42;
    tri.triangle.state.known=31; tri.triangle.state.cullmode=1;
    tri.viewport.right=tri.viewport.bottom=64;
    for (U i=0;i<16;i+=5)
        tri.transforms.world[i]=tri.transforms.view[i]=tri.transforms.projection[i]=0x3f800000;
}
static void build(void)
{
    j19_dd_rect all={0,0,64,64};
    j19_gtt_handle small=allocate(2,0x6000,0);
    CHECK(!j19_engine_render(&a,&rt,small,status,1,16,1,&tri,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,storage,1,16,1,&tri,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,0,16,1,&tri,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,1,15,1,&tri,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,1,16,0,&tri,&batch,&draw));
    CHECK(!j19_engine_blt(&a,&rt,&all,NULL,NULL,0,rt.handle,1,&fill));
    CHECK(j19_engine_blt(&a,&rt,&all,NULL,NULL,0xff123456,status,1,&fill));
    CHECK(j19_engine_render(&a,&rt,storage,status,2,16,2,&tri,&batch,&draw));
    CHECK(fill.engine==J19_BCS && fill.address==0x101040 && fill.length==10);
    CHECK(fill.ring[6]==0x13004002 && fill.ring[7]==0x101044);
    CHECK(draw.engine==J19_RCS && draw.address==0x101000 && draw.length==2);
    CHECK(draw.ring[1]==0x105000 && batch.count==244);
    memset(image,0xa5,sizeof image);
    CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE-1));
    CHECK(image[0]==0xa5a5a5a5);
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    CHECK(!memcmp(image,batch.pipe.page,4096));
    for (U i=1024+batch.count;i<3072;i++) CHECK(!image[i]);
    CHECK(image[3072]==0xa5a5a5a5);
    U *dw=image+1024;
    CHECK(dw[0]==0x7a000003 && dw[1]==0x1010a1 && dw[6]==0x100c1e);
    CHECK(dw[10]==0x69040000 && dw[11]==0x61010008);
    CHECK(dw[12]==0x104111 && dw[15]==0x104101);
    CHECK(dw[13]==0x104101 && dw[14]==dw[13] && dw[16]==dw[13]);
    CHECK(dw[18]==0x105001 && dw[20]==dw[18]);
    CHECK(dw[231]==0x7b000005 && dw[239]==0x011050a1 && dw[240]==0x101000);
    CHECK(dw[241]==2 && dw[242]==77 && dw[243]==0x05000000);
    for (U i=0;i<4;i++) {
        batch.dw[243-i]^=1;
        CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
        batch.dw[243-i]^=1;
    }
}
static j19_sample sample(const j19_post *p,U n)
{
    return (j19_sample){p->engine,p->tail,n,77,n,77};
}
static void schedule(void)
{
    j19_post post;
    j19_job bad=draw;
    const j19_job *jobs[]={&fill,&bad};
    j19_sample s;
    CHECK(j19_flow_init(&q,&a,status,4,0,50)==J19_FLOW_BAD);
    CHECK(j19_flow_init(&q,&a,status,0,4096,50)==J19_FLOW_BAD);
    OK(j19_flow_init(&q,&a,status,4088,4080,50));
    for (U i=0;i<8;i++) {
        bad=draw;
        if (i==0) bad.serial=1;
        if (i==1) bad.epoch=76;
        if (i==2) bad.address+=64;
        if (i==3) bad.engine=J19_BCS;
        if (i==4) bad.ring[0]^=256;
        if (i==5) bad.ring[1]=q.address;
        if (i==6) bad.ring[1]++;
        if (i==7) bad.length=UINT_MAX;
        CHECK(j19_flow_start(&q,jobs,2,0,&post)==J19_FLOW_BAD);
        CHECK(!q.count && q.tail[1]==4080 && q.next==1);
    }
    jobs[1]=&draw;
    OK(j19_flow_start(&q,jobs,2,UINT_MAX-20,&post));
    CHECK(post.start==4080 && post.pad==16 && post.tail==40 && post.count==10);
    CHECK(j19_flow_start(&q,jobs,2,0,&post)==J19_FLOW_WAIT);
    j19_sample good=sample(&post,1);
    for (U i=0;i<6;i++) {
        s=good;
        if (i==0) s.engine=1;
        if (i==1) s.epoch=s.epoch_again=76;
        if (i==2) s.serial=s.serial_again=0;
        if (i==3) s.head=36;
        if (i==4) s.epoch_again=1;
        if (i==5) s.serial_again=2;
        CHECK(j19_flow_advance(&q,&s,i,&post)==J19_FLOW_WAIT);
        CHECK(!post.count && q.next==1 && q.index==0);
    }
    CHECK(j19_flow_advance(&q,&good,28,&post)==J19_FLOW_WAIT);
    CHECK(post.engine==1 && post.start==4088 && post.tail==0 && post.pad==0 && post.count==2);
    s=sample(&post,2);
    OK(j19_flow_advance(&q,&s,77,&post));
    CHECK(q.next==3 && !q.count);
    OK(j19_flow_init(&q,&a,status,0,0,50));
    OK(j19_flow_start(&q,jobs,2,UINT_MAX-20,&post));
    s=sample(&post,1);
    CHECK(j19_flow_advance(&q,&s,29,&post)==J19_FLOW_TIMEOUT);
    CHECK(j19_flow_advance(&q,&s,30,&post)==J19_FLOW_TIMEOUT);
    OK(j19_flow_init(&q,&a,status,0,0,50));
    OK(j19_flow_start(&q,jobs,2,5,&post));
    s=sample(&post,2);
    CHECK(j19_flow_advance(&q,&s,6,&post)==J19_FLOW_FAULT);
    CHECK(j19_flow_start(&q,jobs,2,7,&post)==J19_FLOW_FAULT);
}
static void stress(void)
{
    j19_post post;
    U wraps[2]={0}, tail[2]={0};
    OK(j19_flow_init(&q,&a,status,0,0,20));
    for (U i=1;i<=40000;i++) {
        j19_job v=i%3 ? fill : draw;
        v.serial=i;
        if (v.engine==J19_BCS) v.ring[8]=i;
        const j19_job *j=&v;
        U e=v.engine-1;
        OK(j19_flow_start(&q,&j,1,i,&post));
        CHECK(post.start==tail[e] && !(post.tail&7));
        if (post.tail<tail[e]) ++wraps[e];
        tail[e]=post.tail;
        CHECK(post.tail==(post.start+post.pad+4*post.count)%4096);
        j19_sample s=sample(&post,i);
        OK(j19_flow_advance(&q,&s,i+1,&post));
        CHECK(!post.count && q.next==i+1);
    }
    CHECK(wraps[0]>20 && wraps[1]>250);
    printf("PASS: 40000 BCS/RCS jobs, %u/%u wraps, split fences, stale reports and timeouts\n",
           wraps[1],wraps[0]);
}
int main(int argc,char **argv)
{
    init(); build(); schedule(); stress();
    if (argc==2) {
        FILE *f=fopen(argv[1],"wb");
        CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
    }
    return 0;
}

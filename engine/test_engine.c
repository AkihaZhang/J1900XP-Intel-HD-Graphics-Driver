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
    CHECK(!j19_engine_render(&a,&rt,small,status,1,16,1,&tri,NULL,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,storage,1,16,1,&tri,NULL,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,0,16,1,&tri,NULL,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,1,15,1,&tri,NULL,&batch,&draw));
    CHECK(!j19_engine_render(&a,&rt,storage,status,1,16,0,&tri,NULL,&batch,&draw));
    CHECK(!j19_engine_blt(&a,&rt,&all,NULL,NULL,0,rt.handle,1,&fill));
    CHECK(j19_engine_blt(&a,&rt,&all,NULL,NULL,0xff123456,status,1,&fill));
    CHECK(j19_engine_render(&a,&rt,storage,status,2,16,2,&tri,NULL,&batch,&draw));
    CHECK(fill.engine==J19_BCS && fill.address==0x101040 && fill.length==10);
    CHECK(fill.ring[6]==0x13004002 && fill.ring[7]==0x101044);
    CHECK(draw.engine==J19_RCS && draw.address==0x101000 && draw.length==2);
    CHECK(draw.ring[1]==0x105000 && batch.count==249);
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
    CHECK(dw[40]==0x79160000 && dw[42]==0x7a000003 && dw[43]==0x100002);
    CHECK(dw[47]==0x78300000 && dw[236]==0x7b000005 && dw[244]==0x011450a1);
    CHECK(dw[245]==0x101000 && dw[246]==2 && dw[247]==77 && dw[248]==0x05000000);
    for (U i=0;i<batch.count;i++) {
        batch.dw[i]^=1;
        CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
        batch.dw[i]^=1;
    }
    for (U i=0;i<batch.pipe.count;i++) {
        batch.pipe.dw[i]^=1u<<31;
        CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
        batch.pipe.dw[i]^=1u<<31;
    }
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
}
static void group_fixture(const char *path)
{
    static j19_dp2_group g;
    static j19_batch saved;
    g.first.kind=J19_DP2_DRAW;
    g.first.data.draw=tri;
#define BUILD_GROUP() j19_engine_group(&a,&rt,storage,status,2,16,2,&g,NULL,NULL,&batch,&draw)
    CHECK(!BUILD_GROUP());
    g.triangles=43; CHECK(!BUILD_GROUP());
    g.triangles=42;
    for (U i=1;i<42;i++) for (U j=0;j<3;j++) g.more[i-1].v[j].argb=0xff000000|(i*3+j);
    saved=batch;
    g.more[40].v[2].z=0x7fc00000;
    CHECK(!BUILD_GROUP() && !memcmp(&saved,&batch,sizeof saved));
    g.more[40].v[2].z=0;
    CHECK(BUILD_GROUP());
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    CHECK(image[1015]==0xff7d0000);
    for (U i=1016;i<1024;i++) CHECK(!image[i]);
    FILE *f=fopen(path,"wb");
    CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
#undef BUILD_GROUP
}
static void screen_fixture(const char *path,j19_dp2_draw v,const j19_texture *t)
{
    v.triangle.fvf=t?J19_XYZRHW_DIFFUSE_TEX1:J19_XYZRHW_DIFFUSE;
    for (U i=0;i<3;i++) v.triangle.v[i].rhw=0x3f000000u+(i<<23);
    v.triangle.state.known &= ~J19_HAS_LIGHTING;
    if (t) {
        v.extra.known=J19_HAS_ALPHATESTENABLE|J19_HAS_ALPHAFUNC|J19_HAS_ALPHAREF|J19_HAS_SCISSORTEST;
        v.extra.alphatestenable=v.extra.scissortest=1;
        v.extra.alphafunc=5; v.extra.alpharef=127;
        v.extra.scissor=(j19_dp2_rect){3,9,47,55};
    }
    CHECK(j19_engine_render(&a,&rt,storage,status,2,16,2,&v,t,&batch,&draw));
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    FILE *f=fopen(path,"wb");
    CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
}
static void textured(const char *path,const char *screen)
{
    j19_texture t={0};
    FILE *f;
    j19_dp2_draw v=tri;
    v.triangle.state.known=7;
    v.triangle.fvf=J19_XYZ_DIFFUSE_TEX1;
    v.texture=(j19_dp2_texture){77,4,2,1,4,2,1,3,2,2,1};
    for (U i=0;i<3;i++) {
        v.triangle.v[i].x=i==1?0x3f800000:0;
        v.triangle.v[i].y=i==2?0x3f800000:0;
        v.triangle.v[i].z=0x3f000000;
        v.triangle.v[i].argb=(0xffu<<(i*8))|0x80000000;
        v.uv[i][0]=v.triangle.v[i].x;
        v.uv[i][1]=v.triangle.v[i].y;
    }
    t.image=rt;
    t.alpha=1;
    t.image.width=15; t.image.height=63; t.image.pitch=64;
#define RUN_TEX() j19_engine_render(&a,&rt,storage,status,2,16,2,&v,&t,&batch,&draw)
    CHECK(!RUN_TEX()); /* target alias */
    t.image.handle=status; CHECK(!RUN_TEX());
    t.image.handle=storage; CHECK(!RUN_TEX());
    t.image.handle=allocate(1,0x7000,1);
    CHECK(!RUN_TEX()); /* 63 rows => 64 padded, then 64 more bytes */
    t.image.height=62; CHECK(RUN_TEX());
    t.image.height=63;
    t.image.handle=allocate(2,0x8000,1);
    U n=0;
    for (U i=0;i<11;i++) {
        j19_texture old=t;
        j19_dp2_draw saved=v;
        if (i==0) t.alpha=2;
        if (i==1) t.image.format=J19_BLT_LINEAR_RGB565;
        if (i==2) t.image.pitch=60;
        if (i==3) t.image.width=17;
        if (i==4) t.image.height=0;
        if (i==5) v.uv[2][1]=0x7f800000;
        if (i==6) v.uv[0][0]=0xffc00001;
        if (i==7) v.texture.address_u=0;
        if (i==8) v.texture.min_filter=3;
        if (i==9) v.texture.handle=0;
        if (i==10) v.texture.arg2=3; /* unsupported TFACTOR */
        CHECK(!RUN_TEX());
        t=old; v=saved;
    }
    CHECK(RUN_TEX());
    CHECK(draw.engine==J19_RCS && batch.count==251);
    CHECK(batch.pipe.dw[74]==0x14018 && batch.pipe.dw[76]==0x104647);
    CHECK(batch.pipe.dw[78]==0x78090005 && batch.pipe.dw[83]==0x02850010);
    CHECK(batch.pipe.dw[84]==0x11230000 && batch.pipe.dw[85]==0x7b000005);
    CHECK(batch.pipe.dw[35]==0x101000 && batch.pipe.dw[49]==0x800810);
    CHECK(batch.pipe.dw[67]==0x08080000 && batch.pipe.page[33]==J19_TEXTURE);
    CHECK(batch.pipe.page[J19_TEXTURE/4]==0x23000000);
    CHECK(batch.pipe.page[J19_SAMPLER/4]==0x20004000);
    CHECK(batch.pipe.page[J19_SAMPLER/4+3]==0x2a08a);
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    for (U i=0;i<batch.count;i++) if (batch.dw[i]==0x782f0000) {
        CHECK(batch.dw[i+1]==J19_SAMPLER); ++n;
    }
    CHECK(n==1);
    f=fopen(path,"wb");
    CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
    batch.pipe.count=UINT_MAX;
    CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    if (screen) screen_fixture(screen,v,&t);
    v.texture.alpha=2; t.alpha=0;
    CHECK(RUN_TEX() && batch.pipe.page[J19_TEXTURE/4]==0x23a40000);
    CHECK(!j19_gtt_unpin(&a,t.image.handle) && !RUN_TEX());
#undef RUN_TEX
}

static void depth_fixture(const char *path)
{
    static j19_dp2_group g;
    j19_dd_surface z={allocate(2,0x9000,1),64,64,128,J19_D16_Y};
    j19_gtt_handle h=z.handle;
    CHECK(j19_z16_size(0,1)==0 && j19_z16_size(1,0)==0 && !j19_z16_size(1,4097));
    CHECK(j19_z16_size(4096,4096)==33554432);
    for (U w=1;w<=4096;w++) for (U y=1;y<=4096;y+=31) {
        CHECK(j19_z16_pitch(w)==128*((w+63)/64));
        CHECK(j19_z16_size(w,y)==4096*((w+63)/64)*((y+31)/32));
    }
    g.first.kind=J19_DP2_CLEAR;
    g.first.data.clear=(j19_dp2_clear){0xff336699,{0,0,64,64},3,0x3f800001};
    CHECK(!j19_engine_depth_clear(&g));
    g.first.data.clear.depth=0x3f800000;
    CHECK(j19_engine_depth_clear(&g) && !j19_engine_depth_clear(&g));
#define ZPASS(zptr) j19_engine_group(&a,&rt,storage,status,2,16,2,&g,NULL,zptr,&batch,&draw)
    CHECK(!ZPASS(NULL));
    z.handle=rt.handle; CHECK(!ZPASS(&z));
    z.handle=storage; CHECK(!ZPASS(&z));
    z.handle=status; CHECK(!ZPASS(&z));
    z.handle=allocate(1,0xb000,1); CHECK(!ZPASS(&z)); /* short allocation */
    z.handle=allocate(2,0xc000,0); CHECK(!ZPASS(&z)); /* read-only */
    z.handle=h;
    z.pitch=127; CHECK(!ZPASS(&z)); z.pitch=128;
    z.width=63; CHECK(!ZPASS(&z)); z.width=64;
    z.format=J19_BLT_LINEAR_RGB565; CHECK(!ZPASS(&z)); z.format=J19_D16_Y;
    CHECK(ZPASS(&z));
    CHECK(batch.pipe.zbuffer[0]==0x3014007f && batch.pipe.zbuffer[2]==0x00fc03f0);
    CHECK(batch.pipe.page[J19_DEPTH/4+2]==0x84000000 && batch.pipe.dw[42]==0x5000);
    CHECK(j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
    FILE *f=fopen(path,"wb");
    CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
    for (U i=0;i<3;i++) {
        batch.pipe.zbuffer[i]^=1;
        CHECK(!j19_engine_image(&a,storage,&batch,&draw,image,J19_DRAW_STORAGE));
        batch.pipe.zbuffer[i]^=1;
    }
    CHECK(!j19_gtt_unpin(&a,h) && !ZPASS(&z));
#undef ZPASS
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
static U host_ratio(U n,U d)
{
    float value=(float)n/(float)d;
    U bits;
    memcpy(&bits,&value,sizeof bits);
    return bits;
}
static void coordinates(void)
{
    /* Independent host FP reference. RCS setup itself is integer-only. */
    j19_dp2_group g;
    j19_dd_surface src=rt,dst=rt;
    dst.width=dst.height=4096;
    src.handle=storage;
    j19_dd_rect to={4080,0,4096,16};
    U checks=0;
    for (U d=1;d<=4096;d++) {
        src.width=src.height=d;
        for (U n=0;n<d;n+=d<128?1:31) {
            j19_dd_rect from={n,0,n+1,d};
            CHECK(j19_engine_stretch(&g,&dst,&to,&src,&from,0));
            const j19_dp2_draw *v=&g.first.data.draw;
            CHECK(g.triangles==2 && v->uv[0][0]==host_ratio(n,d) &&
                  v->uv[1][0]==host_ratio(n+1,d) && !v->uv[0][1] &&
                  v->uv[2][1]==0x3f800000 && g.more[0].uv[2][0]==v->uv[1][0]);
            checks+=2;
        }
        j19_dd_rect full={0,0,d,d};
        CHECK(j19_engine_stretch(&g,&dst,&to,&src,&full,1));
        CHECK(g.first.data.draw.texture.min_filter==2);
        if (d>1) {
            full.left=1;
            CHECK(!j19_engine_stretch(&g,&dst,&to,&src,&full,1));
        }
    }
    CHECK(!j19_engine_stretch(&g,&dst,&to,&dst,&to,0));
    CHECK(!j19_engine_stretch(&g,&dst,&to,&src,&to,2));
    src.format=J19_BLT_LINEAR_RGB565;
    CHECK(!j19_engine_stretch(&g,&dst,&to,&src,&to,0));
    dst.format=src.format;
    CHECK(j19_engine_stretch(&g,&dst,&to,&src,&to,0));
    j19_dd_rect whole={0,0,4096,4096};
    CHECK(!j19_engine_stretch(&g,&dst,&to,&src,&whole,1));
    to.right++;
    CHECK(!j19_engine_stretch(&g,&dst,&to,&src,&to,0));
    printf("PASS: %u integer-encoded UV comparisons against host binary32\n",checks);
}
int main(int argc,char **argv)
{
    init(); build(); schedule(); stress(); coordinates();
    if (argc>=2) {
        FILE *f=fopen(argv[1],"wb");
        CHECK(f && fwrite(image,1,J19_DRAW_STORAGE,f)==J19_DRAW_STORAGE && !fclose(f));
    }
    if (argc>=4) screen_fixture(argv[3],tri,NULL);
    if (argc>=6) group_fixture(argv[5]);
    if (argc>=3) textured(argv[2],argc>=5?argv[4]:NULL);
    if (argc>=7) depth_fixture(argv[6]);
    return 0;
}

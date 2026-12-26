#include "j19_pipe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) {fprintf(stderr,"pipe %d: %s\n",__LINE__,#x);exit(1);} } while(0)
#define LE(n) (unsigned char)(n),(unsigned char)((n)>>8),(unsigned char)((n)>>16),(unsigned char)((n)>>24)
static j19_gtt_arena arena;
static j19_gtt_handle state;
static j19_dd_surface rt;
static j19_pipe_fragment out, before;
static j19_dp2_draw draw;

static void allocate(j19_gtt_handle *h,unsigned size,unsigned pfn,unsigned writable)
{
    CHECK(!j19_gtt_alloc(&arena,size,4096,h));
    CHECK(!j19_gtt_bind(&arena,*h,pfn,size/4096,writable));
    CHECK(!j19_gtt_pin(&arena,*h));
}
static int encode(unsigned mode,unsigned n)
{
    int result;
    memset(&out,0xad,sizeof out);
    before=out;
    result=j19_pipe_encode(&arena,&rt,state,mode,&draw,&out,n);
    if (!result) CHECK(!memcmp(&out,&before,sizeof out));
    return result;
}
int main(int argc,char **argv)
{
    static const unsigned char commands[]={
        8,0,8,0,LE(7),LE(0),LE(22),LE(1),LE(137),LE(0),LE(19),LE(5),LE(20),LE(6),
        LE(27),LE(1),LE(171),LE(1),LE(168),LE(15),
        25,0,2,0,LE(0x20000),LE(0), LE(0x10000),LE(2),
        18,0,1,0,0,0
    };
    static const unsigned char v[]={
        LE(0x3f000000),LE(0xbe800000),LE(0x3e000000),LE(0xffff0000u),
        LE(0xbf000000u),LE(0x3e800000),LE(0x3e800000),LE(0xff00ff00u),
        LE(0x3f000000),LE(0x3f000000),LE(0x3e000000),LE(0xff0000ffu)
    };
    j19_dp2_context context;
    j19_dp2_event e;
    unsigned n,at;
    CHECK(!j19_gtt_init(&arena,1,0x100000,0x400000));
    allocate(&rt.handle,16384,0x5000,1);
    allocate(&state,4096,0x6000,0);
    rt.width=rt.height=64; rt.pitch=256; rt.format=J19_BLT_LINEAR_XRGB8888;
    CHECK(!j19_dp2_init(&context,64,64));
    CHECK(!j19_dp2_decode_events(&context,commands,sizeof commands,v,sizeof v,0x42,&e,1,&n,&at));
    CHECK(n==1 && at==sizeof commands && e.kind==J19_DP2_DRAW);
    draw=e.data.draw;
    draw.transforms.known=7;
    draw.transforms.world[12]=0x3e800000;  /* x += 0.25 */
    draw.transforms.view[1]=0x3f000000;   /* y += 0.5*x */
    draw.transforms.projection[11]=0x3f800000; /* w += z */
    CHECK(encode(2,sizeof out));
    CHECK(out.base==0x107000 && out.dw[27]==0x107201);
    CHECK(out.page[J19_MATRIX/4+3]==0x3e800000 && out.page[J19_MATRIX/4+16+4]==0x3f000000);
    CHECK(out.page[J19_BLEND/4]==0x80000073u && out.page[J19_BLEND/4+1]==3);
    CHECK(out.dw[75]==0x107600 && out.dw[76]==0x10762f && out.dw[83]==0x7b000005);
    CHECK(out.dw[0]==0x790d0002 && out.dw[1]==16 && out.dw[35]==0x100800);
    CHECK(out.dw[49]==0x400810 && out.dw[69]==0x1f000401 && out.dw[70]==0x40000);
    CHECK(out.dw[19]==0x141 && out.dw[21]==0x181 && out.dw[23]==0x1c1);
    CHECK(out.page[17]==0x101000 && out.page[32]==0x40 && out.page[1023]==0);
    if (argc==2) {
        FILE *f=fopen(argv[1],"wb");
        CHECK(f && fwrite(&out,1,sizeof out,f)==sizeof out && !fclose(f));
    }
    for (unsigned mask=0;mask<16;mask++) {
        draw.extra.colorwriteenable=mask;
        CHECK(encode(1,sizeof out) && out.dw[27]==0x201);
        unsigned disabled=out.page[J19_BLEND/4+1]>>24;
        for (unsigned i=0;i<4;i++) {
            unsigned hw=i==3?3:2-i;
            CHECK(((disabled>>hw)&1)!=((mask>>i)&1));
        }
    }
    for (unsigned cull=1;cull<=3;cull++) {
        draw.triangle.state.cullmode=cull;
        CHECK(encode(2,sizeof out) && out.dw[38]>>16==cull && out.dw[43]>>29==cull);
    }
    draw.extra.known|=J19_HAS_SHADEMODE;
    draw.extra.shademode=1;
    CHECK(encode(2,sizeof out) && out.dw[59]==1);
    draw.extra.shademode=3;
    CHECK(!encode(2,sizeof out));
    draw=e.data.draw;
    for (unsigned i=0;i<12;i++) {
        if (i==0) draw.triangle.state.known=30;
        if (i==1) draw.triangle.state.zenable=1;
        if (i==2) draw.triangle.state.lighting=1;
        if (i==3) draw.triangle.state.cullmode=4;
        if (i==4) draw.extra.srcblend=0;
        if (i==5) draw.extra.destblend=11;
        if (i==6) draw.extra.blendop=6;
        if (i==7) draw.transforms.view[13]=0x7fc00001;
        if (i==8) draw.transforms.world[0]=0xff800000;
        if (i==9) draw.viewport.right=65;
        if (i==10) draw.triangle.v[1].z=0xff800000;
        if (i==11) draw.triangle.fvf=J19_XYZRHW_DIFFUSE;
        CHECK(!encode(2,sizeof out));
        draw=e.data.draw;
    }
    CHECK(!encode(0,sizeof out) && !encode(1,sizeof out-1));
    rt.format=J19_BLT_LINEAR_RGB565;
    CHECK(!encode(2,sizeof out));
    rt.format=J19_BLT_LINEAR_XRGB8888;
    CHECK(!j19_gtt_unpin(&arena,state) && !encode(2,sizeof out));
    CHECK(!j19_gtt_unbind(&arena,state) && !j19_gtt_release(&arena,state));
    CHECK(!j19_gtt_unpin(&arena,rt.handle) && !j19_gtt_unbind(&arena,rt.handle));
    CHECK(!j19_gtt_release(&arena,rt.handle));
    puts("PASS: DP2 -> VLV state, shader, constants, mask and draw fragment");
    return 0;
}

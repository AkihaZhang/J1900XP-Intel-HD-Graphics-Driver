/* Persistent streams, byte vs element addressing, and indexed topology. */
#include "j19_dp2.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
typedef unsigned U;
typedef unsigned char B;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"buffers %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define OP(code,n) ((code)|((n)<<16))
static j19_dp2_context ctx;
static j19_dp2_event out[8];
static B vb[256],ib[64];
static j19_dp2_buffer views[]={{41,J19_VERTEX_BUFFER,sizeof vb,vb},
                               {42,J19_INDEX_BUFFER,sizeof ib,ib}};
static U written,at,checks;
static j19_dp2_resources *resources;

static void store(B *b,U value,U width)
{
    for (U i=0;i<width;i++) b[i]=(B)(value>>(8*i));
}
static int run(const U *cmd,U n,U fvf,U capacity)
{
    j19_dp2_context saved=ctx;
    j19_dp2_event guard[8];
    B *bytes=malloc(n);
    CHECK(bytes && capacity<=8);
    for (U i=0;i<n;i++) bytes[i]=(B)(cmd[i/4]>>(8*(i%4)));
    memset(out,0xa5,sizeof out);
    memcpy(guard,out,sizeof guard);
    int rc=resources?
        j19_dp2_decode_resources(&ctx,bytes,n,0,0,fvf,resources,out,capacity,&written,&at):
        j19_dp2_decode_streams(&ctx,bytes,n,0,0,fvf,views,2,out,capacity,&written,&at);
    free(bytes);
    CHECK(at<=n && written<=capacity);
    if (rc) CHECK(!written && !memcmp(&ctx,&saved,sizeof ctx));
    else CHECK(at==n);
    CHECK(!memcmp(guard+written,out+written,(8-written)*sizeof out[0]));
    checks++;
    return rc;
}
static void cases(U size,U stride,U mode,U type)
{
    U fvf=stride==16?0x42:stride==24?0x142:stride==28?0x144:0x44;
    U bind[]={OP(80,1),0,41,12,stride,OP(51,1),42,size};
    U draw[]={OP(mode?60:53,1),type,mode?0u-2*stride:0u-2,2,6,mode?2*size:2,2};
    /* Nontrivial order, repeats, odd winding and nonzero stream offset.
     * Store values two above actual positions, then apply a negative base. */
    static const U src[]={3,0,2,5,2,0};
    static const U order[][6]={{3,0,2,5,2,0},{3,0,2,0,5,2},{0,2,3,2,5,3}};
    memset(ib,0xcc,sizeof ib);
    for (U i=0;i<6;i++) {
        store(ib+(i+2)*size,src[i]+2,size);
        store(vb+12+i*stride,0x12000000+i,4);
    }
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(!run(bind,sizeof bind,fvf,0) && !written);
    CHECK(ctx.stream_handle==41 && ctx.stream_offset==12 && ctx.index_handle==42);
    CHECK(!run(draw,sizeof draw,fvf,2) && written==2);
    for (U i=0;i<6;i++) {
        j19_dp2_draw *d=&out[i/3].data.draw;
        U want=order[type-4][i];
        CHECK(d->vertex_offsets[i%3]==12+want*stride);
        CHECK(d->triangle.v[i%3].x==0x12000000+want);
    }
    CHECK(run(draw,sizeof draw,fvf,1)==J19_DP2_CAPACITY);
    for (U i=1;i<sizeof draw;i++) CHECK(run(draw,i,fvf,2)==J19_DP2_TRUNCATED);
    views[1].bytes=(2+(type==4?6:4))*size-1;
    CHECK(run(draw,sizeof draw,fvf,2)==J19_DP2_VERTEX_RANGE);
    views[1].bytes=sizeof ib;
    views[0].bytes=12+6*stride-1;
    CHECK(run(draw,sizeof draw,fvf,2)==J19_DP2_VERTEX_RANGE);
    views[0].bytes=sizeof vb;
    for (U i=0;i<2;i++) {
        const B *save=views[i].data;
        views[i].data=NULL;
        CHECK(run(draw,sizeof draw,fvf,2)==J19_DP2_BUFFER_BUSY);
        views[i].data=save;
    }
    for (U i=0;i<2;i++) {
        store(ib+2*size,i?8:1,size);
        CHECK(run(draw,sizeof draw,fvf,2)==J19_DP2_VERTEX_RANGE);
    }
    store(ib+2*size,5,size);
    for (U k=2;k<7;k++) {
        U old=draw[k];
        draw[k]=k==2?0x80000000u:UINT_MAX;
        CHECK(run(draw,sizeof draw,fvf,2)!=J19_DP2_OK);
        draw[k]=old;
    }
    U unbind[]={OP(51,1),0,0,OP(49,1),0,0,0};
    CHECK(!run(unbind,sizeof unbind,fvf,0));
    CHECK(!ctx.index_handle && !ctx.index_stride && !ctx.stream_handle && !ctx.stream_stride);
    CHECK(run(draw,sizeof draw,fvf,2)==J19_DP2_STREAM);
}
static void signed_limits(void)
{
    U batch[]={OP(49,1),0,41,16,OP(51,1),42,4,OP(53,1),4,0x80000000u,0x80000000u,3,0,1};
    CHECK(!j19_dp2_init(&ctx,64,64));
    for (U i=0;i<3;i++) store(ib+i*4,0x80000000u+i,4);
    CHECK(!run(batch,sizeof batch,0x42,1) && written==1);
    CHECK(out[0].data.draw.vertex_offsets[2]==32);
    U nonindexed[]={OP(80,1),0,41,20,16,OP(52,1),4,2,1};
    CHECK(!run(nonindexed,sizeof nonindexed,0x42,1));
    CHECK(out[0].data.draw.vertex_offsets[0]==52);
    batch[9]=0;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_VERTEX_RANGE && at==28);
    batch[9]=0x80000000u; batch[10]=UINT_MAX;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_VERTEX_RANGE);
    batch[2]=42;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_NO_BUFFER && !at);
    views[0].handle=42;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_ARGUMENT);
    views[0].handle=41;
    batch[2]=41; batch[5]=41;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_NO_BUFFER && at==16);
    batch[5]=42; batch[6]=3;
    CHECK(run(batch,sizeof batch,0x42,1)==J19_DP2_STREAM && at==16);
}
static void destinations(void)
{
    j19_dp2_target targets[]={{7,17,19,0,0},{8,44,9,0,0}};
    j19_dp2_resources table={views,2,targets,2};
    U cmds[]={OP(41,1),7,0,OP(42,0),9,0xff0000,0,0,
              OP(85,1),0,8,OP(86,1),0,OP(42,0),9,0xff00,0,0};
    resources=&table;
    for (U n=1;n<sizeof cmds;n++) {
        CHECK(!j19_dp2_init(&ctx,64,64));
        int rc=run(cmds,n,0x42,2);
        CHECK(rc==((n==12 || n==32 || n==44 || n==52)?0:J19_DP2_TRUNCATED));
    }
    CHECK(run(cmds,sizeof cmds,0x42,1)==J19_DP2_CAPACITY && at==52);
    CHECK(!run(cmds,sizeof cmds,0x42,2) && written==2);
    CHECK(ctx.target_handle==8 && ctx.width==44 && ctx.height==9);
    CHECK(out[0].target_handle==7 && out[0].data.clear.rect.right==17);
    CHECK(out[1].target_handle==8 && out[1].data.clear.rect.bottom==9);
    targets[0].busy=1;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_BUFFER_BUSY && !at);
    targets[1].width++;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_NO_TARGET && !at);
    targets[0].handle=41;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_ARGUMENT);
    targets[0].handle=8;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_ARGUMENT);
    table.target_count=UINT_MAX;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_ARGUMENT);
    table.target_count=1; table.targets=NULL;
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_ARGUMENT);
    resources=NULL;
}
static void blits(void)
{
    j19_dp2_target targets[]={{7,17,19,0,J19_TARGET_RENDER},{8,44,9,0,J19_TARGET_IMAGE},
                              {9,17,19,0,J19_TARGET_DEPTH}};
    j19_dp2_resources table={views,2,targets,3};
    U cmds[]={OP(82,2),8,4,3,44,9,0x40808000, 7,0,0,17,19,0xffffffff,
              OP(81,1),8,1,2,33,8,0,7,2,5,17,19,0,1};
    resources=&table;
    CHECK(!j19_dp2_init(&ctx,64,64));
    j19_dp2_context initial=ctx;
    for (U n=1;n<sizeof cmds;n++) {
        int rc=run(cmds,n,0x42,3);
        CHECK(rc==(n==52?0:J19_DP2_TRUNCATED));
    }
    CHECK(!run(cmds,sizeof cmds,0x42,3) && written==3);
    CHECK(!memcmp(&initial,&ctx,sizeof ctx));
    CHECK(out[0].kind==J19_DP2_COLORFILL && out[0].target_handle==8 &&
          out[0].data.clear.argb==0x40808000 && out[0].data.clear.rect.right==44);
    CHECK(out[2].kind==J19_DP2_BLT && out[2].command_offset==52 && out[2].target_handle==7);
    CHECK(out[2].data.blt.source==8 && out[2].data.blt.from.top==2 && out[2].data.blt.to.left==2);
    CHECK(run(cmds,sizeof cmds,0x42,2)==J19_DP2_CAPACITY && at==52);
    for (U i=0;i<sizeof cmds/4;i++) {
        U saved=cmds[i];
        cmds[i]=UINT_MAX;
        int rc=run(cmds,sizeof cmds,0x42,3);
        CHECK((i==6 || i==12)?!rc:rc!=0);
        cmds[i]=saved;
    }
    cmds[14]=9;
    CHECK(run(cmds,sizeof cmds,0x42,3)==J19_DP2_NO_TARGET && at==52);
    cmds[14]=8;
    targets[1].busy=1;
    CHECK(run(cmds,sizeof cmds,0x42,3)==J19_DP2_BUFFER_BUSY && !at);
    targets[1].busy=0;
    U illegal[]={OP(85,1),0,8};
    CHECK(run(illegal,sizeof illegal,0x42,1)==J19_DP2_NO_TARGET);
    illegal[0]=OP(86,1); illegal[1]=8;
    CHECK(run(illegal,8,0x42,1)==J19_DP2_NO_TARGET);
    resources=NULL;
}
static void uploads(void)
{
    j19_dp2_target t[]={{1,18,14,0,J19_TARGET_RENDER},{2,21,17,0,J19_TARGET_SYSTEM},
                         {3,21,17,0,J19_TARGET_IMAGE},{4,21,17,0,J19_TARGET_DEPTH}};
    j19_dp2_resources table={views,2,t,4};
    U cmd[]={OP(96,2),2,3,2,12,9,0,1,6,1,15,8,0,0,
             2,0,1,21,17,0,3,0,0,21,16,0,0,
             OP(38,2),3,2,0,0,1,1,21,17,0, 1,3,0,1,1,1,19,14,0};
    resources=&table;
    CHECK(!j19_dp2_init(&ctx,64,64));
    j19_dp2_context original=ctx;
    for (U n=1;n<sizeof cmd;n++) {
        int rc=run(cmd,n,0x42,4);
        CHECK(rc==(n==108?0:J19_DP2_TRUNCATED));
    }
    CHECK(!run(cmd,sizeof cmd,0x42,4) && written==4 && !memcmp(&ctx,&original,sizeof ctx));
    CHECK(out[0].kind==J19_DP2_SURFACEBLT && out[1].kind==J19_DP2_SURFACEBLT);
    CHECK(out[2].kind==J19_DP2_TEXBLT && out[3].kind==J19_DP2_TEXBLT);
    CHECK(out[2].data.blt.from.left==1 && out[2].data.blt.to.right==20 &&
          out[3].target_handle==1 && out[3].data.blt.to.bottom==14);
    CHECK(run(cmd,sizeof cmd,0x42,3)==J19_DP2_CAPACITY && at==108);
    for (U i=0;i<sizeof cmd/4;i++) {
        U saved=cmd[i];
        cmd[i]=UINT_MAX;
        CHECK(run(cmd,sizeof cmd,0x42,4));
        cmd[i]=saved;
    }
    t[1].busy=1;
    CHECK(run(cmd,sizeof cmd,0x42,4)==J19_DP2_BUFFER_BUSY);
    t[1].busy=0;
    t[1].role=J19_TARGET_DEPTH;
    CHECK(run(cmd,sizeof cmd,0x42,4)==J19_DP2_NO_TARGET);
    t[1].role=J19_TARGET_IMAGE;
    CHECK(run(cmd,sizeof cmd,0x42,4)==J19_DP2_NO_TARGET);
    t[1].role=J19_TARGET_SYSTEM;
    t[2].role=J19_TARGET_SYSTEM;
    CHECK(run(cmd,sizeof cmd,0x42,4)==J19_DP2_NO_TARGET);
    resources=NULL;
}
static void declarations(void)
{
    U cmd[]={OP(71,2),3,2,0,2,12<<16,0x000a0004,
             5,4,0,0x00090003,16<<16,0x000a0004,20<<16,0x00050001,255,17,
             OP(73,2),3,5, OP(95,1),0,1, OP(76,1),0, OP(72,2),3,5};
    CHECK(!j19_dp2_init(&ctx,64,64));
    for (U n=1;n<sizeof cmd;n++) {
        CHECK(!j19_dp2_init(&ctx,64,64));
        int rc=run(cmd,n,0x144,0);
        CHECK(rc==((n==68 || n==80 || n==92 || n==100)?0:J19_DP2_TRUNCATED));
    }
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(!run(cmd,sizeof cmd,0x144,0) && !ctx.declaration && ctx.shader_fvf==UINT_MAX);
    for (U i=0;i<J19_DECL_LIMIT;i++) CHECK(!ctx.declarations[i].handle);
    for (U i=0;i<sizeof cmd/4;i++) for (U bit=0;bit<32;bit++) {
        CHECK(!j19_dp2_init(&ctx,64,64));
        cmd[i]^=1u<<bit;
        (void)run(cmd,sizeof cmd,0x144,0);
        cmd[i]^=1u<<bit;
    }
    CHECK(!j19_dp2_init(&ctx,64,64));
    CHECK(!run(cmd,80,0x144,0) && ctx.declaration==5 && ctx.shader_fvf==0x144);
    ctx.declarations[0].handle=5;
    CHECK(run(cmd+20,12,0x144,0)==J19_DP2_ARGUMENT);
}
int main(void)
{
    for (U size=2;size<=4;size+=2) for (U type=4;type<=6;type++) {
        cases(size,16,0,type);
        cases(size,24,0,type);
        cases(size,20,0,type);
        cases(size,20,1,type);
        cases(size,28,0,type);
        cases(size,28,1,type);
    }
    signed_limits();
    destinations();
    blits();
    uploads();
    declarations();
    printf("PASS: %u guarded DP2 resource decodes, 16/32-bit indices, signed bases, targets and transfers\n",checks);
    return 0;
}

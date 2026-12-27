#include "j19_dp2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned U;
typedef unsigned char B;
#define CHECK(t) do {if (!(t)) { fprintf(stderr,"PS check %u: %s\n",__LINE__,#t); abort(); }} while(0)
#define OP(op,n) ((op)|((n)<<16))
/* ps_2_0  dcl v0  dcl t0.xy  dcl_2d s0  texld r0,t0,s0
 * mul r11,r0,v0  sub_sat r1,v0,r11  add r0,r0,r1  mov oC0,r0 */
static const U ps[]={
    0xffff0200,0x0002fffe,0x0000ffff,0x12345678,
    0x0200001f,0x80000000,0x900f0000,
    0x0200001f,0x80000000,0xb0030000,
    0x0200001f,0x90000000,0xa00f0800,
    0x03000042,0x800f0000,0xb0e40000,0xa0e40800,
    0x03000005,0x800f000b,0x80e40000,0x90e40000,
    0x03000003,0x801f0001,0x90e40000,0x80e4000b,
    0x03000002,0x800f0000,0x80e40000,0x80e40001,
    0x02000001,0x800f0800,0x80e40000,0x0000ffff
};
static U cmd[128],count,offset;
static B verts[72];
static j19_dp2_context ctx,orig;
static j19_dp2_event out[3],before[3];
static int decode(const void *p,U n)
{
    orig=ctx;
    memset(out,0xab,sizeof out);
    memcpy(before,out,sizeof out);
    int rc=j19_dp2_decode_events(&ctx,p,n,verts,sizeof verts,0x142,out,3,&count,&offset);
    CHECK(offset<=n);
    if (rc) {
        CHECK(!count && !memcmp(&ctx,&orig,sizeof ctx) && !memcmp(before,out,sizeof out));
    } else {
        CHECK(offset==n);
        for (U i=0;i<count;i++) if (out[i].data.draw.pixel.count)
            CHECK(j19_ps_valid(&out[i].data.draw.pixel));
    }
    return rc;
}
int main(void)
{
    U len=sizeof ps/4;
    U seq[]={OP(56,1),19,OP(50,1),0,24,OP(52,1),4,0,1,
             OP(56,1),0,OP(55,1),19,OP(52,1),4,0,1};
    cmd[0]=OP(54,1); cmd[1]=19; cmd[2]=sizeof ps;
    memcpy(cmd+3,ps,sizeof ps);
    memcpy(cmd+3+len,seq,sizeof seq);
    U end=12+sizeof ps+sizeof seq;
    CHECK(!j19_dp2_init(&ctx,64,64));
    j19_dp2_context fresh=ctx;
    CHECK(!decode(cmd,end) && count==2 && !memcmp(ctx.shaders,fresh.shaders,sizeof ctx.shaders));
    const j19_ps *code=&out[0].data.draw.pixel;
    CHECK(code->count==4 && code->sample && code->diffuse && !out[1].data.draw.pixel.count);
    CHECK(j19_ps_size(code)==384);
    CHECK(code->alu[0].dst==11 && code->alu[1].op==(J19_PS_SUB|J19_PS_SAT));
    j19_ps bad=*code;
    bad.alu[0].a=11; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[2].dst=12; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.count=J19_PS_ALUS+1; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[3].op|=J19_PS_SAT; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].c=1; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].third=0xe4; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].op=J19_PS_MAD; bad.alu[0].c=255; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].op=J19_PS_LRP; bad.alu[0].third=0x90; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].neg=4; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[3].neg=1; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[3].lhs=0x55; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[3].rhs=0xe4; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].write=0; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].write=16; CHECK(!j19_ps_valid(&bad));
    bad=*code; bad.alu[0].write=7; CHECK(!j19_ps_valid(&bad)); /* r11.a read later */
    bad=*code; bad.alu[3].write=7; CHECK(!j19_ps_valid(&bad));
    for (U k=0;k<256;k++) {
        int allowed=k%85==0 || k==0xe4 || k==0x1b || k==0xc9 || k==0xd2;
        bad=*code; bad.alu[0].lhs=(B)k; CHECK(j19_ps_valid(&bad)==allowed);
        bad=*code; bad.alu[1].rhs=(B)k; CHECK(j19_ps_valid(&bad)==allowed);
    }
    for (U i=1;i<sizeof ps;i++) {
        ctx=fresh;
        cmd[2]=i;
        CHECK(decode(cmd,12+i));
        cmd[2]=sizeof ps;
        CHECK(decode(cmd,12+i)==J19_DP2_TRUNCATED);
    }
    B odd[sizeof cmd+1];
    memcpy(odd+1,cmd,end);
    CHECK(!decode(odd+1,end) && count==2);
    U ok=0;
    for (U i=0;i<sizeof ps*8;i++) {
        ctx=fresh;
        U flip=1u<<(i%32);
        cmd[3+i/32]^=flip;
        if (!decode(cmd,end)) ++ok;
        cmd[3+i/32]^=flip;
    }
    CHECK(ok>=64 && ok<sizeof ps*8/2);
    printf("PASS: ps_2_0 handles, snapshots, unaligned tokens, %u bit changes (%u accepted), truncated sizes\n",
           (U)sizeof ps*8,ok);
}

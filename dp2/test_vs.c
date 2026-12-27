#include "j19_vs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(t) do { if (!(t)) {fprintf(stderr,"VS line %d\n",__LINE__); abort();} } while (0)
typedef unsigned U;
typedef unsigned char B;
int main(void)
{
    static const U program[]={
        0xfffe0200,0x0001fffe,0xffff,0x0200001f,0x80000000,0x900f0000,
        0x0200001f,0x8000000a,0x900f0001,
        0x03000014,0xc00f0000,0x90e40000,0xa0e40000,
        0x02000001,0xd00f0000,0x90e40001,0xffff
    };
    B bytes[sizeof program+1],*p=bytes+1;
    memcpy(p,program,sizeof program);
    j19_vs vs,old;
    memset(&old,0xa5,sizeof old);
    vs=old;
    for (U k=0;k<sizeof program;k++) {
        CHECK(!j19_vs_compile(p,k,&vs) && !memcmp(&vs,&old,sizeof vs));
    }
    for (U k=0;k<256;k++) {
        p[12*4]=(B)k;
        vs=old;
        if (k>252) {
            CHECK(!j19_vs_compile(p,sizeof program,&vs) && !memcmp(&vs,&old,sizeof vs));
            continue;
        }
        CHECK(j19_vs_compile(p,sizeof program,&vs) && vs.mode==J19_VS_DP4);
        for (U j=0;j<4;j++) CHECK(vs.reg[j]==k+j);
    }
    p[12*4]=0;
    for (U i=0;i<sizeof program*8;i++) {
        vs=old;
        p[i/8]^=1u<<(i&7);
        if (j19_vs_compile(p,sizeof program,&vs)) {
            CHECK(vs.mode==J19_VS_DP4);
            for (U j=0;j<4;j++) CHECK(vs.reg[j]==vs.reg[0]+j);
        } else CHECK(!memcmp(&vs,&old,sizeof vs));
        p[i/8]^=1u<<(i&7);
    }
    puts("PASS: vs_2_0 truncations, 256 m4x4 bases, unaligned inputs, bit mutations");
}

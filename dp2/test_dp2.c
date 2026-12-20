#include "j19_dp2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char B;
typedef j19_u32 U;
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#e); exit(1); } } while (0)
#define D(x) (B)(x),(B)((x)>>8),(B)((x)>>16),(B)((x)>>24)
static j19_dp2_triangle out[3];
static U count, offset, checks;
static B v[160];

static int decode(const B *c, U n, U bytes, U fvf, U cap)
{
    int rc;
    j19_dp2_triangle saved[3];
    CHECK(cap <= 3 && bytes <= sizeof(v));
    memset(out, 0xa5, sizeof(out));
    memcpy(saved, out, sizeof(out));
    count = offset = 0xffffffffu;
    rc = j19_dp2_decode(c,n,v,bytes,fvf,out,cap,&count,&offset);
    if (rc) {
        CHECK(!count && offset <= n && memcmp(saved,out,sizeof(out)) == 0);
    } else {
        CHECK(count <= cap && offset == n);
        if (count < 3) CHECK(!memcmp(saved+count,out+count,(3-count)*sizeof(*out)));
    }
    ++checks;
    return rc;
}

int main(void)
{
    static const B legacy[] = {
        8,0xfe,3,0, D(7),D(0), D(22),D(1), D(137),D(0),
        25,0,2,0, D(0x20000),D(0), D(0x10000),D(2),
        18,0,2,0, 2,0,
        8,0,1,0, D(22),D(3),
        18,0,1,0, 0,0
    };
    static const B modern[] = {
        50,0,1,0, D(0),D(16),
        52,0,2,0, D(4),D(1),D(1), D(4),D(3),D(2)
    };
    static const B transformed[] = {
        50,0,1,0, D(0),D(20), 59,0,1,0, D(4),D(4),D(1)
    };
    B b[128];
    U i;
    for (i=0;i<sizeof(v);++i) v[i]=(B)i;
    CHECK(!decode(legacy,sizeof(legacy),128,0x42,3));
    CHECK(count==3 && out[0].vertex_offset==32 && out[1].vertex_offset==80);
    CHECK(out[0].state.known==31 && out[1].state.cullmode==1 && out[2].state.cullmode==3);
    CHECK(out[1].v[2].argb==0x7f7e7d7cu && out[1].v[2].rhw==0 && out[2].command_offset==66);
    CHECK(decode(legacy,sizeof(legacy),127,0x42,3)==J19_DP2_VERTEX_RANGE && offset==48);
    CHECK(decode(legacy,sizeof(legacy),128,0x42,2)==J19_DP2_CAPACITY && offset==66);
    CHECK(!decode(modern,sizeof(modern),144,0x42,3));
    CHECK(count==3 && out[0].v[0].x==0x13121110u && out[2].vertex_offset==96);
    CHECK(!decode(transformed,sizeof(transformed),64,0x44,1));
    CHECK(out[0].v[0].x==0x07060504u && out[0].v[0].rhw==0x13121110u);
    CHECK(out[0].v[2].argb==0x3f3e3d3cu && out[0].fvf==0x44);
    CHECK(decode(transformed,sizeof(transformed),63,0x44,1)==J19_DP2_VERTEX_RANGE);
    CHECK(decode(modern+12,sizeof(modern)-12,144,0x42,3)==J19_DP2_STREAM);
    CHECK(decode(modern,sizeof(modern),144,0x44,3)==J19_DP2_STREAM);
    CHECK(decode(modern,sizeof(modern),144,0x112,3)==J19_DP2_UNSUPPORTED);
    for (i=1;i<sizeof(modern);++i) {
        if (i==12) CHECK(!decode(modern,i,144,0x42,0) && !count);
        else CHECK(decode(modern,i,144,0x42,3)==J19_DP2_TRUNCATED);
    }
    for (i=1;i<sizeof(legacy);++i) {
        if (i==28 || i==48 || i==54 || i==66) continue;
        CHECK(decode(legacy,i,128,0x42,3)==J19_DP2_TRUNCATED);
    }
    memcpy(b+1,modern,sizeof(modern));
    CHECK(!decode(b+1,sizeof(modern),144,0x42,3));
    memcpy(b,modern,sizeof(modern));
    b[sizeof(modern)]=0xff;
    CHECK(decode(b,sizeof(modern)+1,144,0x42,3)==J19_DP2_TRUNCATED && offset==40);
    memset(b+36,255,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_VERTEX_RANGE);
    memset(b+36,0,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_BAD_COUNT);
    memset(b+20,255,4);
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_VERTEX_RANGE);
    b[16]=5;
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_UNSUPPORTED);
    b[4]=1;
    CHECK(decode(b,40,144,0x42,3)==J19_DP2_STREAM);
    memcpy(b,legacy,sizeof(legacy));
    b[62]=4;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_BAD_STATE && offset==54);
    b[54]=99;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_UNSUPPORTED && offset==54);
    b[2]=b[3]=255;
    CHECK(decode(b,72,128,0x42,3)==J19_DP2_TRUNCATED);
    CHECK(decode(NULL,1,0,0x42,0)==J19_DP2_ARGUMENT);
    CHECK(!decode(NULL,0,0,0x42,0));
    CHECK(j19_dp2_decode(legacy,72,NULL,128,0x42,out,3,&count,&offset)==J19_DP2_ARGUMENT);
    CHECK(j19_dp2_decode(legacy,72,v,128,0x42,out,UINT_MAX,&count,&offset)==J19_DP2_ARGUMENT);
    printf("DP2 PASS (%u guarded decodes + argument checks)\n", checks);
    return 0;
}

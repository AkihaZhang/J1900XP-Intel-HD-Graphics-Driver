/* Compare the compact decoder with the full per-triangle snapshots, including
 * group boundaries inside DP2 records. No device or runtime required. */
#include "j19_dp2.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) {fprintf(stderr,"groups %d: %s\n",__LINE__,#x);exit(1);} } while(0)
typedef j19_u32 U;
typedef unsigned char B;
enum { LIMIT=16, TOTAL=LIMIT*J19_GROUP_MAX };
static j19_dp2_event singles[TOTAL];
static struct { U pre; j19_dp2_group group[LIMIT]; U post; } box,saved;
static B vb[65536], ib[65536];
static U tests,vertices;
static U seed=87396;
static U next(void) { return seed=seed*1664525u+1013904223u; }

static void compare(U *cmd,U bytes,U fvf,U stride,U expect,U groups)
{
    j19_dp2_buffer b[2]={{1,J19_VERTEX_BUFFER,sizeof vb,vb},{2,J19_INDEX_BUFFER,sizeof ib,ib}};
    j19_dp2_resources list={b,2,0,0};
    j19_dp2_context a,c,orig;
    U n,k,count,end,i=0,cap=J19_GROUP_BYTES/(3*j19_fvf_stride(fvf|0x40));
    CHECK(stride==j19_input_stride(fvf));
    CHECK(!j19_dp2_init(&a,640,480));
    orig=c=a;
    memset(&box,0xa5,sizeof box);
    saved=box;
    CHECK(!j19_dp2_decode_resources(&a,(const B *)cmd,bytes,vb,sizeof vb,fvf,&list,singles,TOTAL,&n,&end));
    CHECK(n==expect && end==bytes);
    CHECK(j19_dp2_decode_groups(&c,(const B *)cmd,bytes,vb,sizeof vb,fvf,&list,box.group,groups-1,
                                 &count,&end)==J19_DP2_CAPACITY);
    CHECK(!count && end<bytes && !memcmp(&c,&orig,sizeof c) && !memcmp(&box,&saved,sizeof box));
    j19_dp2_context input=orig;
    CHECK(j19_dp2_plan(&input,&input,(const B *)cmd,bytes,vb,sizeof vb,fvf,&list,box.group,groups,
                        &count,&end)==J19_DP2_ARGUMENT);
    CHECK(!count && !end && !memcmp(&box,&saved,sizeof box));
    memset(&c,0x66,sizeof c);
    CHECK(!j19_dp2_plan(&input,&c,(const B *)cmd,bytes,vb,sizeof vb,fvf,&list,box.group,groups,
                                  &count,&end));
    CHECK(!memcmp(&input,&orig,sizeof input));
    CHECK(count==groups && end==bytes && !memcmp(&a,&c,sizeof a));
    CHECK(box.pre==saved.pre && box.post==saved.post);
    for (k=0;k<groups;k++) {
        const j19_dp2_group *g=box.group+k;
        CHECK(i<n && !memcmp(&g->first,&singles[i],sizeof g->first));
        if (g->first.kind==J19_DP2_CLEAR) { CHECK(!g->triangles); i++; continue; }
        CHECK(g->triangles && g->triangles<=cap);
        CHECK(g->first.data.draw.triangle.fvf==(fvf|0x40));
        if (!(fvf&0x40)) for (U j=0;j<g->triangles;j++) for (U lane=0;lane<3;lane++)
            CHECK(singles[i+j].data.draw.triangle.v[lane].argb==UINT_MAX);
        for (U j=1;j<g->triangles;j++) {
            const j19_dp2_payload *p=g->more+j-1;
            CHECK(i+j<n);
            const j19_dp2_event *e=singles+i+j;
            CHECK(e->kind==J19_DP2_DRAW && e->command_offset==g->first.command_offset);
            CHECK(!memcmp(e->data.draw.triangle.v,p->v,sizeof p->v));
            CHECK(!memcmp(e->data.draw.uv,p->uv,sizeof p->uv));
        }
        vertices+=3*g->triangles;
        i+=g->triangles;
    }
    CHECK(i==n);
    for (;k<LIMIT;k++) CHECK(!memcmp(box.group+k,saved.group+k,sizeof box.group[k]));
    tests++;
}
#define OP(id,count) ((id)|((count)<<16))
int main(void)
{
    const U formats[]={0x42,0x44,0x142,0x144,2,4,0x102,0x104};
    for (U j=0;j<sizeof vb;j++) vb[j]=(B)(next()>>21);
    for (U f=0;f<sizeof formats/sizeof *formats;f++) {
        U fvf=formats[f],stride=j19_input_stride(fvf),cap=J19_GROUP_BYTES/(3*j19_fvf_stride(fvf|0x40));
        for (U i=1;i<=16*cap;i++) {
            U cmd[]={OP(50,1),0,stride,OP(52,1),4,0,i};
            compare(cmd,sizeof cmd,fvf,stride,i,(i+cap-1)/cap);
        }
        for (U iter=0;iter<512;iter++) {
            U cmd[128],n=0,total=0;
            U width=(iter%2)?2:4;
            for (U i=0;i<1024;i++) {
                ib[i*width]=(B)(next()%100);
                for (U j=1;j<width;j++) ib[i*width+j]=0;
            }
            cmd[n++]=OP(49,1);cmd[n++]=0;cmd[n++]=1;cmd[n++]=stride;
            cmd[n++]=OP(51,1);cmd[n++]=2;cmd[n++]=width;
            U indexed=iter%4<2;
            U elements=1+next()%12;
            cmd[n++]=OP(indexed?53:52,elements);
            for (U j=0;j<elements;j++) {
                U tris=1+next()%cap;
                total+=tris;
                cmd[n++]=4+next()%3;
                if (indexed) {cmd[n++]=0;cmd[n++]=0;cmd[n++]=100;}
                cmd[n++]=next()%128;cmd[n++]=tris;
            }
            cmd[n++]=OP(42,0);cmd[n++]=9;cmd[n++]=7;cmd[n++]=0;cmd[n++]=0;
            cmd[n++]=OP(52,1);cmd[n++]=4;cmd[n++]=0;cmd[n++]=cap+1;
            compare(cmd,n*4,fvf,stride,total+cap+2,(total+cap-1)/cap+3);
        }
    }
    printf("PASS: compact DP2 vs per-triangle snapshots, %u transactions, %u vertices, capacity rollback\n",tests,vertices);
    return 0;
}

/* Events name preceding jobs, even where one DP2 packet splits into
 * multiple RCS groups. No runtime, hardware, or simulated completion. */
#include "j19_dp2.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>
typedef j19_u32 U;
typedef unsigned char B;
#define OP(a,b) ((a)|((b)<<16))
static j19_dp2_group groups[16],original[16];
static B vb[65536],raw[256];
static j19_dp2_context ctx,before,scratch;

static int plan(const B *cmd,U n,U limit,U *jobs,U *end)
{
    return j19_dp2_plan(&ctx,&scratch,cmd,n,vb,sizeof vb,0x42,NULL,
                        groups,limit,jobs,end);
}
int main(void)
{
    U per=J19_GROUP_BYTES/48,jobs,end;
    assert(!j19_dp2_init(&ctx,96,64));
    U cmd[]={OP(84,4),0,8,2,8,3,8,4,8, OP(91,1),0,1, OP(50,1),0,16,
             OP(52,1),4,0,1, OP(91,1),2,1, OP(42,0),9,7,0,0, OP(91,1),3,1,
             OP(52,1),4,0,1, OP(91,1),4,1};
    assert(plan((B *)cmd,sizeof cmd,16,&jobs,&end)==J19_DP2_UNSUPPORTED);
    ctx.queries.epoch=97;
    before=ctx;
    memset(original,0xca,sizeof original);
    for (U n=1;n<=per*13;n++) {
        U split=(n+per-1)/per;
        cmd[18]=n;
        /* All fields potentially unaligned, including the query IDs. */
        B *p=raw+(n&3);
        memcpy(p,cmd,sizeof cmd);
        memcpy(groups,original,sizeof groups);
        assert(plan(p,sizeof cmd,split+1,&jobs,&end)==J19_DP2_CAPACITY);
        assert(!jobs && !memcmp(groups,original,sizeof groups));
        assert(!plan(p,sizeof cmd,split+2,&jobs,&end));
        assert(!memcmp(&ctx,&before,sizeof ctx) && jobs==split+2 && end==sizeof cmd);
        assert(scratch.queries.count==4 && scratch.queries.epoch==97);
        U marks[]={0,split,split+1,split+2};
        for (U i=0;i<4;i++) {
            const j19_query *v=scratch.queries.slots+i;
            assert(v->id==(i?i+1:0) && v->state==J19_QUERY_NEW && v->serial==marks[i]);
        }
    }
    /* Reject corrupt or uncommitted live state without touching outputs. */
    for (U k=0;k<5;k++) {
        ctx=before;
        j19_queries *q=&ctx.queries;
        q->count=2;
        q->slots[0]=(j19_query){1,J19_QUERY_PENDING,8};
        q->slots[1]=(j19_query){2,J19_QUERY_PENDING,9};
        if (k==0) q->slots[1].id=1;
        if (k==1) q->slots[0].state=J19_QUERY_NEW;
        if (k==2) q->slots[1].serial=7;
        if (k==3) q->count=UINT_MAX;
        if (k==4) q->epoch=0;
        assert(plan(NULL,0,0,&jobs,&end)==J19_DP2_ARGUMENT);
        assert(j19_dp2_query_only(q,NULL,0,&end)==J19_DP2_ARGUMENT);
    }
    printf("PASS: DP2 EVENT boundaries across %u grouped triangle counts and four alignments\n",per*13);
    return 0;
}

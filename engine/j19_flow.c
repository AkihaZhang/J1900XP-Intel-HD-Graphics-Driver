#include "j19_flow.h"
typedef unsigned U;
#define RING 4096u

static int offset(U n) { return n<RING && !(n&7u); }
int j19_flow_init(j19_flow *q,const j19_gtt_arena *a,j19_gtt_handle h,
                  U rtail,U btail,U timeout)
{
    j19_gtt_region s;
    if (!q || !a || !offset(rtail) || !offset(btail) || !timeout || timeout>0x7fffffffu ||
        j19_gtt_describe(a,h,&s) || !s.writable || !s.gpu_base || s.requested_bytes<4096)
        return J19_FLOW_BAD;
    q->epoch=a->epoch; q->address=s.gpu_base; q->timeout=timeout;
    q->tail[0]=rtail; q->tail[1]=btail;
    q->next=1; q->count=q->index=q->fault=q->since=0;
    return J19_FLOW_OK;
}
static int valid(const j19_flow *q,const j19_job *j,U serial)
{
    /* Structural checks for private jobs, not a user command parser. */
    if (!j || j->epoch!=q->epoch || j->serial!=serial || !serial) return 0;
    if (j->engine==J19_RCS)
        return j->address==q->address && j->length==2 && j->ring[0]==0x18800000 &&
               !(j->ring[1]&4095) && j->ring[1]>=8192 && j->ring[1]<=0x7fffe000 &&
               (q->address<j->ring[1]-4096 || q->address>j->ring[1]+4096);
    if (j->engine!=J19_BCS || (j->length!=10 && j->length!=12 && j->length!=14) ||
        j->address!=q->address+64) return 0;
    U n=j->length-4;
    U header=n==6 ? 0x54000004 : n==8 ? 0x54c00006 : 0x5cc20008;
    if (n==10 && (j->ring[8]!=j->ring[9] ||
        j->ring[8]>(j->ring[0]==header?0xffffu:0xffffffu))) return 0;
    return (j->ring[0]==header || j->ring[0]==(header|0x300000)) &&
        j->ring[n]==0x13004002 && j->ring[n+1]==(j->address|4) &&
        j->ring[n+2]==serial && j->ring[n+3]==q->epoch;
}
static void prepare(j19_flow *q,U now,j19_post *out)
{
    const j19_job *j=q->jobs+q->index;
    U *tail=q->tail+j->engine-1, bytes=j->length*4;
    out->engine=j->engine;
    out->start=*tail;
    out->pad=bytes>RING-*tail ? RING-*tail : 0;
    out->count=j->length;
    for (U i=0;i<out->count;i++) out->words[i]=j->ring[i];
    out->tail=*tail=(*tail+out->pad+bytes)&(RING-1);
    q->since=now;
}
int j19_flow_start(j19_flow *q,const j19_job *const *jobs,U n,U now,j19_post *out)
{
    if (!q || !jobs || !out || !n || n>J19_FLOW_LIMIT || !q->epoch || !q->timeout ||
        !q->next || n-1>UINT_MAX-q->next ||
        !offset(q->tail[0]) || !offset(q->tail[1])) return J19_FLOW_BAD;
    if (q->fault) return q->fault;
    if (q->count) return J19_FLOW_WAIT;
    for (U i=0;i<n;i++) if (!valid(q,jobs[i],q->next+i)) return J19_FLOW_BAD;
    for (U i=0;i<n;i++) {
        const j19_job *s=jobs[i];
        j19_job *v=q->jobs+i;
        v->engine=s->engine; v->address=s->address;
        v->serial=s->serial; v->epoch=s->epoch; v->length=s->length;
        for (U k=0;k<s->length;k++) v->ring[k]=s->ring[k];
    }
    q->count=n; q->index=0;
    prepare(q,now,out);
    return J19_FLOW_OK;
}
int j19_flow_abort(j19_flow *q)
{
    if (!q) return J19_FLOW_BAD;
    if (!q->fault) q->fault=J19_FLOW_FAULT;
    return q->fault;
}
int j19_flow_advance(j19_flow *q,const j19_sample *sample,U now,j19_post *out)
{
    if (!q || !sample || !out) return J19_FLOW_BAD;
    out->count=0;
    if (q->fault) return q->fault;
    if (!q->count || q->index>=q->count || q->count>J19_FLOW_LIMIT)
        return J19_FLOW_BAD;
    const j19_job *j=q->jobs+q->index;
    if (!valid(q,j,q->next) || !offset(q->tail[0]) || !offset(q->tail[1]))
        return j19_flow_abort(q);
    if (now-q->since>=q->timeout) {
        q->fault=J19_FLOW_TIMEOUT;
        return q->fault;
    }
    if (sample->engine!=j->engine || sample->epoch!=q->epoch ||
        sample->epoch!=sample->epoch_again || sample->serial!=sample->serial_again ||
        sample->serial<q->next) return J19_FLOW_WAIT;
    if (sample->serial!=q->next || sample->head>=RING || (sample->head&3))
        return j19_flow_abort(q);
    if (sample->head!=q->tail[j->engine-1]) return J19_FLOW_WAIT;
    q->next++;
    if (++q->index==q->count) {
        q->index=q->count=0;
        return J19_FLOW_OK;
    }
    if (!valid(q,q->jobs+q->index,q->next)) return j19_flow_abort(q);
    prepare(q,now,out);
    return J19_FLOW_WAIT;
}

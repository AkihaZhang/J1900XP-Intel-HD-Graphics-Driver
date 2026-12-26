/* Valleyview PRM 2c pp.108,130,160,273-280. The only MMIO write the
 * transport can request is an engine TAIL. It does not initialize the GT. */
#include "j19_port.h"
typedef unsigned U;
enum { TAIL=0x30, HEAD=0x34, START=0x38, CTL=0x3c, VALID_4K=1, SIZE=4096 };
static const U mmio[]={0x2000,0x22000};
/* GAM/GAB HWSP, as selected by Gen7 i915. Do not write, probe the alternate
 * BCS_HWS_PGA (0x22080) or guess if the owner's binding does not match. */
static const U hwsp[]={0x4080,0x4280};

static int fail(j19_port *p,U reason)
{
    if (p && (!p->state || p->state==J19_PORT_READY)) p->state=reason;
    return 0;
}
static int page(const j19_port *p,j19_gtt_handle h,U writable,U *address)
{
    j19_gtt_region r;
    if (j19_gtt_describe(p->arena,h,&r) || r.writable!=writable ||
        r.requested_bytes!=SIZE || !r.gpu_base || (r.gpu_base&(SIZE-1))) return 0;
    *address=r.gpu_base;
    return 1;
}
static int check(j19_port *p,const j19_flow *q,U ix,U tail,U *head)
{
    const j19_cursor *r=p->cursor+ix;
    const j19_bus *io=p->io;
    U reg=mmio[ix],control,start,hw,actual,address;
    if (p->epoch!=q->epoch || p->epoch!=p->arena->epoch ||
        !page(p,p->receipts,1,&address) || address!=q->address ||
        !page(p,r->handles.ring,0,&address) || address!=r->start ||
        !page(p,r->handles.hwsp,1,&address) || address!=r->status ||
        !io->owned(p->cookie,p->epoch)) return fail(p,J19_PORT_REVOKED);
    if (!io->read(p->cookie,reg+CTL,&control) ||
        !io->read(p->cookie,reg+START,&start) ||
        !io->read(p->cookie,hwsp[ix],&hw) ||
        !io->read(p->cookie,reg+TAIL,&actual) ||
        !io->read(p->cookie,reg+HEAD,head)) return fail(p,J19_PORT_IO);
    /* Reject RBWait, semaphore wait and RCS condition wait. Our stream
     * never issues those operations. Bits 31:21 of HEAD are a wrap count. */
    if (control!=VALID_4K || start!=r->start || hw!=r->status || actual!=tail ||
        (*head & 0x001ff003u)) return fail(p,J19_PORT_CONFIG);
    return 1;
}
static int load(j19_port *p,U ix,U *serial,U *epoch)
{
    if (!p->io->sync(p->cookie,J19_ACQUIRE) ||
        !p->io->receipt(p->cookie,64*ix,serial,epoch)) return fail(p,J19_PORT_IO);
    return 1;
}
int j19_port_open(j19_port *p,const j19_bus *io,void *cookie,
                  const j19_gtt_arena *a,j19_gtt_handle status,
                  const j19_channel channels[2],const j19_flow *q)
{
    if (!p || p->state) return 0;
    if (!io || !a || !channels || !q || q->count || q->fault || q->next!=1 ||
        !q->epoch || !io->owned || !io->read || !io->put || !io->sync ||
        !io->tail || !io->receipt) return fail(p,J19_PORT_STATE);
    p->io=io; p->cookie=cookie; p->arena=a; p->receipts=status;
    p->epoch=q->epoch; p->next=1; p->busy=0;
    for (U i=0;i<2;i++) {
        j19_cursor *r=p->cursor+i;
        U head,n,e;
        r->handles=channels[i]; r->tail=q->tail[i];
        if (r->tail>=SIZE || (r->tail&7) || !page(p,r->handles.ring,0,&r->start) ||
            (r->start>>29) || !page(p,r->handles.hwsp,1,&r->status) ||
            r->status==q->address ||
            (i && (r->start==p->cursor[0].start || r->status==p->cursor[0].status)))
            return fail(p,J19_PORT_CONFIG);
        if (!check(p,q,i,r->tail,&head) || !load(p,i,&n,&e)) return 0;
        if ((head&4095)!=r->tail || n || e) return fail(p,J19_PORT_ORDER);
        r->wraps=head>>21;
    }
    p->state=J19_PORT_READY;
    return 1;
}
static const j19_job *current(j19_port *p,const j19_flow *q,U engine)
{
    if (!q || q->fault || !q->next || q->next!=p->next || q->index>=q->count ||
        q->count>J19_FLOW_LIMIT || engine<1 || engine>2) return 0;
    const j19_job *j=q->jobs+q->index;
    if (j->engine!=engine || j->serial!=p->next || j->epoch!=p->epoch ||
        j->address!=q->address+(engine-1)*64) return 0;
    return j;
}
int j19_port_post(j19_port *p,const j19_flow *q,const j19_post *post)
{
    static const U zeros[J19_INLINE]={0};
    const j19_job *job;
    U ix,head,bytes,pad,actual;
    if (!p || p->state!=J19_PORT_READY) return 0;
    if (p->busy || !post || !(job=current(p,q,post->engine))) return fail(p,J19_PORT_ORDER);
    ix=job->engine-1;
    const j19_cursor *r=p->cursor+ix;
    if (post->count!=job->length || post->start!=r->tail ||
        (!ix ? post->count!=2 : (post->count!=10 && post->count!=12 && post->count!=14)))
        return fail(p,J19_PORT_ORDER);
    bytes=4*post->count;
    pad=SIZE-post->start;
    if (pad>=bytes) pad=0;
    if (pad!=post->pad || post->tail!=((post->start+pad+bytes)&4095) ||
        post->tail!=q->tail[ix]) return fail(p,J19_PORT_ORDER);
    for (U i=0;i<job->length;i++)
        if (post->words[i]!=job->ring[i]) return fail(p,J19_PORT_ORDER);
    if (!check(p,q,ix,r->tail,&head)) return 0;
    if (head!=((r->wraps<<21)|r->tail)) return fail(p,J19_PORT_ORDER);
    if ((pad && !p->io->put(p->cookie,job->engine,r->tail,zeros,pad/4)) ||
        !p->io->put(p->cookie,job->engine,pad?0:r->tail,post->words,post->count) ||
        !p->io->sync(p->cookie,J19_RELEASE)) return fail(p,J19_PORT_IO);
    U again;
    if (!check(p,q,ix,r->tail,&again)) return 0;
    if (again!=head) return fail(p,J19_PORT_ORDER);
    /* After this point even a failed write may have published the batch. */
    p->busy=job->engine;
    p->published=post->tail; p->progress=0;
    if (!p->io->tail(p->cookie,mmio[ix]+TAIL,post->tail) ||
        !p->io->read(p->cookie,mmio[ix]+TAIL,&actual) || actual!=post->tail)
        return fail(p,J19_PORT_KICK);
    return 1;
}
/* A post is shorter than one ring and cannot cross the end twice.
 * Check both observations against the submitted span and each other. */
static int advanced(j19_port *p,const j19_cursor *r,U head)
{
    U offset=head&4095, distance=(offset-r->tail)&4095;
    U wraps=(r->wraps+(offset<r->tail))&0x7ff;
    if ((head>>21)!=wraps || distance<p->progress ||
        distance>((p->published-r->tail)&4095)) return fail(p,J19_PORT_ORDER);
    p->progress=distance;
    return 1;
}
int j19_port_sample(j19_port *p,const j19_flow *q,U engine,j19_sample *s)
{
    U ix,head,tail,offset;
    if (!p || p->state!=J19_PORT_READY) return 0;
    if (!s || p->busy!=engine || !current(p,q,engine)) return fail(p,J19_PORT_ORDER);
    ix=engine-1;
    j19_cursor *r=p->cursor+ix;
    tail=p->published;
    if (tail!=q->tail[ix]) return fail(p,J19_PORT_ORDER);
    /* Bracket the receipt reads with ownership and configuration checks.
     * The owner guarantees lifetime even when a device is being revoked. */
    if (!check(p,q,ix,tail,&head) || !advanced(p,r,head) ||
        !load(p,ix,&s->serial,&s->epoch) ||
        !check(p,q,ix,tail,&head) || !advanced(p,r,head) ||
        !load(p,ix,&s->serial_again,&s->epoch_again))
        return 0;
    offset=head&4095;
    s->head=offset; s->engine=engine;
    if (offset==tail && s->serial==p->next && s->serial_again==s->serial &&
        s->epoch==p->epoch && s->epoch_again==s->epoch) {
        r->tail=tail; r->wraps=head>>21;
        p->busy=0; ++p->next;
    }
    return 1;
}

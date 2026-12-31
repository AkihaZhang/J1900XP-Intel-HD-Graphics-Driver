/* Private XPDM -> VLV binding. No software blitter or fake completions. */
#include "j19_owner.h"

typedef unsigned U;
typedef j19_device D;
typedef j19_owner O;
typedef j19_surface S;
typedef j19_gtt_handle H;
typedef unsigned char Byte;
#define PAGE J19_GTT_PAGE
_Static_assert(J19_FLOW_LIMIT==J19_EVENTS,"submission capacity");
_Static_assert(sizeof(ULONG_PTR)==4,"XP x86 only");
static O *owner(D *d) { return (O *)d; }
static U process(D *d)
{
    j19_platform *h=&owner(d)->host;
    return h->process(h->cookie);
}
static U clock_ms(D *d)
{
    j19_platform *h=&owner(d)->host;
    return h->milliseconds(h->cookie);
}
static U role(const S *s)
{
    return s->buffer_kind?J19_DMA_UPLOAD:
        (s->caps&DDSCAPS_ZBUFFER)?J19_DMA_DEPTH:J19_DMA_COLOR;
}
static U rounded(const S *s) { return (s->bytes+PAGE-1)&~(PAGE-1); }
static j19_lock *lock_for(D *d,S *s) { return owner(d)->locks+(s-d->surfaces); }
static BOOL allocate(D *d,S *s)
{
    O *o=owner(d);
    H *h=&s->image.handle;
    if (!s->bytes || s->bytes>d->budget || d->lost || d->retiring ||
        lock_for(d,s)->exposed ||
        !j19_pool_new(o->pool,role(s),(s->bytes+3)&~3u,h)) return FALSE;
    /* A disjoint staging page corresponds to each private data page.
     * This offset is never a GPU virtual address or a CPU pointer. */
    s->offset=o->pool->blocks[h->slot].offset;
    return TRUE;
}
static BOOL release(D *d,S *s)
{
    O *o=owner(d);
    j19_lock *l=lock_for(d,s);
    if (l->exposed || s->locked || !j19_pool_free(o->pool,s->image.handle,role(s))) return FALSE;
    j19_zero(o->host.stage+s->offset,rounded(s));
    j19_zero(l,sizeof *l);
    return TRUE;
}

/* Only committed bytes can cross the CPU/GPU boundary. A user never sees
 * another row, private state, sampler padding, a guard or a DMA page. */
static BOOL transfer(D *d,S *s,BOOL write)
{
    O *o=owner(d);
    H h=s->image.handle;
    j19_aperture *m=&o->window.map;
    j19_lock *l=lock_for(d,s);
    if (o->window.state!=J19_W_ENGINES || l->exposed || d->lost ||
        (s->caps&DDSCAPS_ZBUFFER) || (!s->buffer_kind && !j19_pt_bound(d->table,h)) ||
        !m->confirm(m->cookie,m->epoch,J19_GT_ACCESS)) return FALSE;
    volatile Byte *gpu=(volatile Byte *)j19_pool_view(o->pool,h,role(s),0,(s->bytes+3)&~3u);
    if (!gpu || s->offset!=o->pool->blocks[h.slot].offset ||
        rounded(s)>o->host.bytes || s->offset>o->host.bytes-rounded(s)) return FALSE;
    Byte *cpu=o->host.stage+s->offset;
    U pitch=s->buffer_kind?s->bytes:s->image.pitch;
    U unit=s->buffer_kind?1:d->bpp;
    U left=l->rect.left*unit,n=(l->rect.right-l->rect.left)*unit;
    if (!write) {
        j19_zero(cpu,rounded(s));
        if (!m->barrier(m->cookie,J19_ACQUIRE)) return FALSE;
    }
    for (U y=l->rect.top;y<l->rect.bottom;y++) {
        U at=y*pitch+left;
        if (at>=s->bytes || n>s->bytes-at) return FALSE;
        if (write) for (U i=0;i<n;i++) gpu[at+i]=cpu[at+i];
        else for (U i=0;i<n;i++) cpu[at+i]=gpu[at+i];
    }
    return (!write || m->barrier(m->cookie,J19_RELEASE)) &&
        m->confirm(m->cookie,m->epoch,J19_GT_ACCESS);
}
static ULONG_PTR map(D *d,S *s,ULONG_PTR base,DWORD flags,const j19_dd_rect *r)
{
    j19_platform *p=&owner(d)->host;
    j19_lock *l=lock_for(d,s);
    U n=rounded(s);
    if (l->exposed || base<0x10000 || (base&(PAGE-1)) ||
        base>0x80000000u-n || s->offset>0x80000000u-n-base ||
        !s->owner || s->owner!=process(d)) return 0;
    l->flags=flags;
    if (r) l->rect=*r;
    else if (s->buffer_kind) l->rect=(j19_dd_rect){0,0,s->bytes,1};
    else l->rect=(j19_dd_rect){0,0,s->image.width,s->image.height};
    if (!transfer(d,s,FALSE)) { d->lost=TRUE; return 0; }
    ULONG_PTR user=p->expose(p->cookie,s->owner,base,s->offset,n,flags);
    if (!user) return 0;
    l->exposed=TRUE;
    /* Wrong nonzero result must still go through the HAL's revoke path. */
    return user==base+s->offset?user:UINT_MAX;
}
static BOOL unmap(D *d,S *s)
{
    j19_platform *p=&owner(d)->host;
    j19_lock *l=lock_for(d,s);
    if (l->exposed) {
        if (!p->hide(p->cookie,s->owner,s->offset,rounded(s))) return FALSE;
        l->exposed=FALSE;
    }
    if (!s->locked || d->retiring || (l->flags&DDLOCK_READONLY)) return TRUE;
    return transfer(d,s,TRUE);
}
static const Byte *buffer(D *d,S *s)
{
    if (!s->buffer_kind || s->locked || lock_for(d,s)->exposed ||
        !s->owner || s->owner!=process(d)) return NULL;
    /* Reconstruct from the last complete Unlock. A bad or aborted map
     * cannot alter the immutable copy used by the two decode passes. */
    lock_for(d,s)->rect=(j19_dd_rect){0,0,s->bytes,1};
    if (!transfer(d,s,FALSE)) { d->lost=TRUE; return NULL; }
    return owner(d)->host.stage+s->offset;
}
static const Byte *capture(D *d,U kind,const void *token,U start,U size)
{
    j19_platform *p=&owner(d)->host;
    U pid=process(d);
    if (!pid || !token || kind<J19_COMMANDS || kind>J19_CLEAR_RECTS ||
        !size || size>65536 || start>UINT_MAX-size) return NULL;
    return p->capture(p->cookie,pid,kind,token,start,size);
}
static U reply(D *d,U pid,const void *token,U offset,const void *data,U bytes)
{
    j19_platform *p=&owner(d)->host;
    if (!pid || pid!=process(d) || !token || (!data)!=(!bytes) ||
        bytes>8+12*J19_QUERY_LIMIT || offset>UINT_MAX-bytes) return 0;
    U n=p->reply(p->cookie,pid,token,offset,data,bytes);
    return n<=UINT_MAX-offset?n:0;
}
static BOOL acquire_page(D *d,H *h)
{
    return j19_pool_new(owner(d)->pool,J19_DMA_BATCH,J19_DRAW_STORAGE,h);
}
static BOOL release_page(D *d,H h)
{
    return j19_pool_free(owner(d)->pool,h,J19_DMA_BATCH);
}
static BOOL release_transfer(D *d,H h,BOOL down)
{
    return j19_pool_free(owner(d)->pool,h,down?J19_DMA_READBACK:J19_DMA_UPLOAD);
}
static BOOL readback(D *d,U n,H *out)
{
    return j19_pool_new(owner(d)->pool,J19_DMA_READBACK,n,out);
}
static HRESULT deliver(D *d,const j19_system *s,const j19_dp2_rect *rect,const j19_dd_surface *src)
{
    O *o=owner(d);
    H h=src->handle;
    j19_aperture *m=&o->window.map;
    U bytes=src->pitch*src->height;
    if (d->lost || d->writing || d->flow.count || o->window.port.busy ||
        o->window.state!=J19_W_ENGINES || j19_pt_verify(d->table,h) ||
        !m->barrier(m->cookie,J19_ACQUIRE)) return DDERR_SURFACELOST;
    volatile U *gpu=j19_pool_view(o->pool,h,J19_DMA_READBACK,0,bytes);
    if (!gpu) return DDERR_SURFACELOST;
    /* The temporary's disjoint shadow slice has no user alias. Pack only
     * the requested rectangle. Last RGB565 pixel can end mid-DWORD. */
    U at=o->pool->blocks[h.slot].offset,row=src->width*d->bpp;
    Byte *out=o->host.stage+at;
    for (U y=0;y<src->height;y++) {
        Byte *line=out+y*row;
        for (U x=0;x<row;x+=4) {
            U v=gpu[(y*src->pitch+x)/4];
            line[x]=(Byte)v; line[x+1]=(Byte)(v>>8);
            if (x+2<row) { line[x+2]=(Byte)(v>>16); line[x+3]=(Byte)(v>>24); }
        }
    }
    HRESULT hr=DDERR_SURFACELOST;
    if (m->confirm(m->cookie,m->epoch,J19_GT_IDLE))
        hr=s->owner==process(d) && o->host.store(o->host.cookie,s,rect,out)?
           DD_OK:DDERR_INVALIDPARAMS;
    j19_zero(out,row*src->height);
    return hr;
}
static HRESULT upload(D *d,const j19_system *s,const j19_dp2_rect *rect,j19_dd_surface *dst)
{
    O *o=owner(d);
    j19_aperture *m=&o->window.map;
    U bytes=dst->pitch*dst->height;
    if (d->lost || o->window.state!=J19_W_ENGINES ||
        !m->confirm(m->cookie,m->epoch,J19_GT_IDLE)) return DDERR_SURFACELOST;
    if (s->owner!=process(d)) return DDERR_INVALIDOBJECT;
    if (!j19_pool_new(o->pool,J19_DMA_UPLOAD,bytes,&dst->handle)) return DDERR_OUTOFVIDEOMEMORY;
    volatile U *out=j19_pool_view(o->pool,dst->handle,J19_DMA_UPLOAD,0,bytes);
    if (!out) return DDERR_SURFACELOST;
    const Byte *src=o->host.snapshot(o->host.cookie,s,rect);
    if (!src) {
        if (!release_transfer(d,dst->handle,FALSE)) return DDERR_SURFACELOST;
        dst->handle=(H){0};
        return DDERR_INVALIDPARAMS;
    }
    /* One aligned UC store per DWORD, without reading source padding. */
    U row=dst->width*d->bpp;
    for (U y=0;y<dst->height;y++) {
        const Byte *line=src+y*row;
        for (U x=0;x<row;x+=4) {
            U v=line[x]|(U)line[x+1]<<8;
            if (x+2<row) v|=(U)line[x+2]<<16|(U)line[x+3]<<24;
            out[(y*dst->pitch+x)/4]=v;
        }
    }
    if (!m->barrier(m->cookie,J19_RELEASE) ||
        !m->confirm(m->cookie,m->epoch,J19_GT_IDLE)) return DDERR_SURFACELOST;
    return DD_OK;
}
static BOOL job_for(D *d,const j19_job *j,U i,U engine)
{
    return !d->lost && !d->writing && !d->flow.count && owner(d)->window.state==J19_W_ENGINES &&
        j->epoch==d->flow.epoch && j->engine==engine && j->serial==d->flow.next+i &&
        j->address==d->flow.address+(engine-1)*64;
}
static HRESULT blt(D *d,S *dst,S *src,const j19_job *j)
{
    if (!job_for(d,j,0,J19_BCS) || role(dst)!=J19_DMA_COLOR ||
        (src && role(src)!=J19_DMA_COLOR)) return DDERR_SURFACELOST;
    return DD_OK; /* j19_window_post rebuilds and compares the packet. */
}
static HRESULT prepare(D *d,const j19_plan *plans,U n)
{
    j19_render *r=d->render;
    U k=0;
    if (!n || n>J19_EVENTS || plans!=r->plan || r->pages>n || r->uploads>n-r->pages) return DDERR_SURFACELOST;
    for (U i=0;i<n;i++) {
        const j19_plan *p=plans+i;
        if (p->target_slot>=J19_SURFACES || !(d->held&(1u<<p->target_slot)) ||
            role(d->surfaces+p->target_slot)!=J19_DMA_COLOR) return DDERR_SURFACELOST;
        if (p->kind==J19_DP2_DRAW) {
            if (k>=r->pages || !job_for(d,&p->job,i,J19_RCS) ||
                !j19_window_upload(&owner(d)->window,r->state[k++],&p->batch,&p->job))
                return DDERR_SURFACELOST;
        } else if ((p->kind!=J19_DP2_CLEAR && p->kind!=J19_DP2_BLT) ||
                   !job_for(d,&p->job,i,J19_BCS)) return DDERR_SURFACELOST;
    }
    return k==r->pages?DD_OK:DDERR_SURFACELOST;
}
static BOOL post(D *d,const j19_post *p)
{
    return !d->lost && j19_window_post(&owner(d)->window,p);
}
static BOOL sample(D *d,U engine,BOOL wait,j19_sample *s)
{
    O *o=owner(d);
    if (!j19_window_sample(&o->window,engine,s)) return FALSE;
    if (!wait || !o->window.port.busy) return TRUE;
    U elapsed=clock_ms(d)-d->flow.since;
    if (elapsed>=d->flow.timeout) return TRUE; /* flow records the timeout */
    return o->host.wait(o->host.cookie,engine,d->flow.timeout-elapsed) &&
           j19_window_sample(&o->window,engine,s);
}
static BOOL quiesce(D *d)
{
    O *o=owner(d);
    d->lost=TRUE; /* a stopped platform lease can never be re-enabled */
    return o->host.stop(o->host.cookie,o->window.map.epoch) && j19_window_stop(&o->window);
}
static const j19_backend backend={
    process,allocate,release,map,unmap,blt,clock_ms,post,sample,quiesce
};
static const U roles[]={J19_DMA_RECEIPTS,J19_DMA_RING,J19_DMA_HWSP,J19_DMA_RING,J19_DMA_HWSP};
static int overlap(ULONG_PTR a,U length,ULONG_PTR b,U size)
{
    return a<=b?b-a<length:a-b<size;
}
BOOL j19_owner_prepare(O *o,j19_pool *pool,const j19_aperture *m,H scratch,
                       const j19_platform *h,const j19_config *c,j19_layout *out)
{
    if (!o || o->pool || o->closed || !c || !out || !pool || !m || !h ||
        !h->process || !h->milliseconds || !h->expose || !h->hide || !h->wait || !h->stop ||
        pool->state!=J19_POOL_OPEN || pool->count!=1 || !h->stage ||
        ((ULONG_PTR)h->stage&(PAGE-1)) || h->bytes!=pool->grant.bytes ||
        (ULONG_PTR)h->stage>UINT_MAX-(h->bytes-1) ||
        overlap((ULONG_PTR)h->stage,h->bytes,(ULONG_PTR)m->mmio,m->bytes) ||
        overlap((ULONG_PTR)h->stage,h->bytes,(ULONG_PTR)pool->grant.cpu,pool->grant.bytes) ||
        overlap((ULONG_PTR)h->stage,h->bytes,(ULONG_PTR)o,sizeof *o) ||
        !c->timeout_ms || c->timeout_ms>0x7fffffff || !c->width || !c->height ||
        !c->budget || c->budget>h->bytes || c->pitch>32767 || (c->pitch&63) ||
        (c->bpp!=2 && c->bpp!=4) || c->height>32767 || c->width>c->pitch/c->bpp ||
        (c->bpp==4 && (!h->capture || !c->urb_kb)) ||
        (c->urb_kb && (c->urb_kb<16 ||
            (c->constant_mode!=J19_CONSTANT_ABSOLUTE && c->constant_mode!=J19_CONSTANT_RELATIVE))))
        return FALSE;
    o->pool=pool; o->host=*h;
    if (!j19_window_open(&o->window,m,pool,scratch)) return FALSE;
    D *d=&o->device;
    d->arena=pool->arena; d->table=&o->window.table; d->ops=&backend;
    d->bpp=c->bpp; d->pitch=c->pitch; d->width=c->width; d->height=c->height;
    d->budget=c->budget;
    if (c->urb_kb) {
        j19_render *r=d->render=&o->render;
        r->mode=c->constant_mode; r->urb_kb=c->urb_kb;
        r->acquire=acquire_page; r->release=release_page; r->prepare=prepare;
        if (d->bpp==4) {
            r->buffer=buffer; r->capture=capture;
            if (h->reply) r->reply=reply;
        }
    }
    d->exchange.release=release_transfer;
    if (h->snapshot) d->exchange.upload=upload;
    if (h->store) { d->exchange.readback=readback; d->exchange.deliver=deliver; }
    j19_layout layout;
    layout.epoch=m->epoch;
    for (U i=0;i<5;i++) {
        H *p=o->boot+i;
        j19_gtt_region g;
        if (!j19_pool_new(pool,roles[i],PAGE,p)) return FALSE;
        ++o->count; /* also retain a possibly partially installed grant */
        if (j19_pt_install(d->table,*p) || j19_gtt_describe(d->arena,*p,&g)) return FALSE;
        if (!i) d->status=*p;
        else if (i&1) layout.ring[(i-1)/2]=g.gpu_base;
        else layout.hwsp[(i-1)/2]=g.gpu_base;
    }
    if (d->budget>pool->grant.bytes-pool->used ||
        j19_flow_init(&d->flow,d->arena,d->status,0,0,c->timeout_ms)) return FALSE;
    o->prepared=TRUE;
    *out=layout;
    return TRUE;
}
BOOL j19_owner_connect(O *o,j19_link *link)
{
    if (!o || !o->prepared || !link || link->device || o->closed || o->link) return FALSE;
    D *d=&o->device;
    j19_channel channels[2]={{o->boot[1],o->boot[2]},{o->boot[3],o->boot[4]}};
    j19_link check={d};
    o->prepared=FALSE;
    if (d->lost || !j19_from_pdev((DHPDEV)&check) ||
        !j19_window_engines(&o->window,d->status,channels,&d->flow) ||
        (d->render && d->render->mode!=o->window.constant_mode)) return FALSE;
    o->link=link;
    link->device=d;
    return TRUE;
}
BOOL j19_owner_close(O *o)
{
    if (!o) return FALSE;
    if (o->closed) return TRUE;
    o->prepared=FALSE;
    if (o->link) {
        if (o->link->device!=&o->device || !j19_shutdown((DHPDEV)o->link)) return FALSE;
        o->link->device=NULL;
        o->link=NULL;
    }
    j19_window *w=&o->window;
    if (w->state && w->state!=J19_W_CLOSED) {
        if (w->state!=J19_W_STOPPED && !quiesce(&o->device)) return FALSE;
        if (!j19_window_close(w)) return FALSE;
    }
    while (o->count) {
        U i=o->count-1;
        if (!j19_pool_free(o->pool,o->boot[i],roles[i])) return FALSE;
        --o->count;
    }
    o->host.stage=NULL; o->host.cookie=NULL; o->pool=NULL;
    o->closed=TRUE;
    return TRUE;
}

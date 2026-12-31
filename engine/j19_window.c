/* Typed boundary between the DMA pool, GGTT manager and two private rings.
 * NT x86 only. The platform retains the mappings until verified shutdown.
 * Nothing in this file discovers resources, enables the GT or maps users. */
#include "j19_window.h"
#include <stdint.h>
#include <stddef.h>
typedef unsigned U;
typedef j19_window W;
typedef j19_gtt_handle H;
#define PAGE J19_GTT_PAGE
#define SLOTS J19_GTT_MAX_SLOTS
_Static_assert(J19_DRAW_STORAGE==3*PAGE && J19_GTTADR==0x200000,"VLV window layout");
static int fail(W *w)
{
    if (w && w->state && w->state!=J19_W_CLOSED && w->state!=J19_W_STOPPED)
        w->state=J19_W_FAILED;
    return 0;
}
static int grant(W *w,U what)
{
    const j19_aperture *m=&w->map;
    const j19_pool *p=w->pool;
    return m->wake && m->wake->window==w && p && p->state==J19_POOL_OPEN && p->arena &&
        p->grant.epoch==m->epoch && p->arena->epoch==m->epoch &&
        p->arena->start==m->start && p->arena->end==m->end &&
        p->grant.held(p->grant.cookie,m->epoch) && m->confirm(m->cookie,m->epoch,what);
}
static int quiet(W *w)
{
    if (w->state==J19_W_STOPPED) return grant(w,J19_GT_STOPPED);
    return (w->state==J19_W_PAGES ||
           (w->state==J19_W_ENGINES && !w->port.busy && !w->flow->count)) &&
           grant(w,J19_GT_IDLE);
}
static int idle_owner(void *cookie,U epoch,U first,U end)
{
    W *w=cookie;
    return epoch==w->map.epoch && first==w->map.start && end==w->map.end &&
           quiet(w) && j19_gt_live(&w->map);
}
static int pte_reg(W *w,U reg)
{
    /* A GGTT entry covers 4096 GPU bytes with one 32-bit PTE. */
    return !(reg&3) && reg>=J19_GTTADR+(w->map.start>>10) &&
        reg<J19_GTTADR+(w->map.end>>10);
}
static int read_pt(void *cookie,U reg,U *out)
{
    W *w=cookie;
    if (!out || (reg!=J19_GFX_FLSH_CNTL && !pte_reg(w,reg)) || !quiet(w)) return 0;
    *out=w->map.mmio[reg/4];
    return 1;
}
static int write_pt(void *cookie,U reg,U value)
{
    W *w=cookie;
    if (!quiet(w) || !j19_gt_live(&w->map)) return 0;
    if (reg==J19_GFX_FLSH_CNTL) {
        if (value!=1) return 0;
    } else {
        if (!pte_reg(w,reg)) return 0;
        U page=(reg-J19_GTTADR)/4;
        U i=0;
        for (;i<SLOTS;i++) {
            const j19_pt_span *s=w->table.span+i;
            if (!s->pages || page<s->first || page-s->first>=s->pages) continue;
            /* An installed span may only transition between its own DMA
             * mapping and the externally provisioned scratch translation. */
            U expected=s->pte+((page-s->first)<<12);
            U scratch=w->table.scratch.pte;
            if (i!=s->handle.slot || (value!=scratch && value!=expected) ||
                !j19_pool_view(w->pool,s->handle,w->pool->blocks[i].role,0,4)) return 0;
            U old=w->map.mmio[reg/4];
            if (old!=scratch && old!=expected) return 0;
            break;
        }
        if (i==SLOTS) return 0;
    }
    w->map.mmio[reg/4]=value;
    return 1;
}
static int publish(void *cookie)
{
    W *w=cookie;
    return quiet(w) && w->map.barrier(w->map.cookie,J19_RELEASE);
}
static const j19_pt_ops pt_ops={idle_owner,read_pt,write_pt,publish};

static volatile U *view(W *w,H h,U role,U offset,U bytes)
{
    return j19_pt_bound(&w->table,h)?j19_pool_view(w->pool,h,role,offset,bytes):NULL;
}
/* VLV PRM 2c pp.30,33,58,152-153,164,260-261. Our private GGTT has no
 * per-process page directories. Never fix foreign state by changing it. */
static U addressing(const W *w)
{
    volatile const U *m=w->map.mmio;
    U gfx=m[0x229c/4],blt=m[0x2229c/4];
    U render=m[0x209c/4],copy=m[0x2209c/4];
    U parser=m[0x20c0/4],blitter=m[0x220c0/4];
    if (((gfx|blt)&(1u<<9)) ||                   /* PPGTT */
        ((render|copy)&(1u<<8)) ||              /* stopped parser */
        ((parser|blitter)&(1u<<5)) ||           /* sync flush pending */
        !(render&(1u<<14)) || !(parser&(1u<<7))) return 0;
    return (parser&(1u<<6))?J19_CONSTANT_ABSOLUTE:J19_CONSTANT_RELATIVE;
}
static int engines(void *cookie,U epoch)
{
    W *w=cookie;
    if (w->state!=J19_W_ENGINES || epoch!=w->map.epoch || !grant(w,J19_GT_ACCESS) ||
        !j19_gt_live(&w->map) || !w->constant_mode || addressing(w)!=w->constant_mode ||
        !view(w,w->receipts,J19_DMA_RECEIPTS,0,PAGE)) return 0;
    for (U i=0;i<2;i++) {
        if (!view(w,w->channels[i].ring,J19_DMA_RING,0,PAGE) ||
            !view(w,w->channels[i].hwsp,J19_DMA_HWSP,0,PAGE)) return 0;
    }
    return 1;
}
static int read_engine(void *cookie,U reg,U *value)
{
    W *w=cookie;
    if (!value || w->state!=J19_W_ENGINES) return 0;
    switch (reg) {
    case 0x2030: case 0x2034: case 0x2038: case 0x203c: case 0x4080:
    case 0x22030: case 0x22034: case 0x22038: case 0x2203c: case 0x4280:
        *value=w->map.mmio[reg/4];
        return 1;
    default: return 0;
    }
}
static int put(void *cookie,U engine,U offset,const U *src,U count)
{
    W *w=cookie;
    if (engine-1>=2 || !src || !count || count>J19_INLINE || (count&1) ||
        (offset&7) || !engines(w,w->map.epoch)) return 0;
    volatile U *p=view(w,w->channels[engine-1].ring,J19_DMA_RING,offset,count*4);
    if (!p) return 0;
    for (U i=0;i<count;i++) p[i]=src[i];
    return 1;
}
static int sync(void *cookie,U direction)
{
    W *w=cookie;
    return (direction==J19_RELEASE || direction==J19_ACQUIRE) &&
           w->state==J19_W_ENGINES && w->map.barrier(w->map.cookie,direction);
}
static int tail(void *cookie,U reg,U offset)
{
    W *w=cookie;
    U busy=w->port.busy;
    if ((offset&7) || offset>=PAGE || offset!=w->port.published ||
        !((busy==J19_RCS && reg==0x2030) || (busy==J19_BCS && reg==0x22030)) ||
        !engines(w,w->map.epoch) || !j19_gt_fifo(&w->map,0)) return 0;
    w->map.mmio[reg/4]=offset;
    /* Even on failure the write may have reached the engine. */
    return j19_gt_live(&w->map);
}
static int receipt(void *cookie,U offset,U *serial,U *epoch)
{
    W *w=cookie;
    if (!serial || !epoch || (offset && offset!=64) || w->state!=J19_W_ENGINES) return 0;
    volatile U *p=view(w,w->receipts,J19_DMA_RECEIPTS,offset,8);
    if (!p) return 0;
    *serial=p[0]; *epoch=p[1];
    return 1;
}
static const j19_bus bus={engines,read_engine,put,sync,tail,receipt};

int j19_window_open(W *w,const j19_aperture *m,j19_pool *p,H scratch)
{
    if (!w || w->state || !m || !m->mmio || !p || !m->barrier || !m->confirm ||
        m->pci_id!=0x0f318086 || m->flags!=J19_WINDOW_REQUIRED ||
        m->bytes!=J19_BAR0_BYTES || !m->epoch || ((uintptr_t)m->mmio&(PAGE-1)) ||
        (uintptr_t)m->mmio>UINTPTR_MAX-(m->bytes-1)) return 0;
    volatile U *s=j19_pool_view(p,scratch,J19_DMA_SCRATCH,0,PAGE);
    if (!s || p->grant.epoch!=m->epoch || p->arena->start!=m->start ||
        p->arena->end!=m->end || !m->confirm(m->cookie,m->epoch,J19_GT_IDLE)) return 0;
    uintptr_t reg=(uintptr_t)m->mmio,dma=(uintptr_t)p->grant.cpu;
    if (reg<=dma?dma-reg<m->bytes:reg-dma<p->grant.bytes) return 0;
    if (!j19_gt_live(m) || m->wake->window) return 0;
    m->wake->window=w;
    w->map=*m; w->pool=p; w->state=J19_W_PAGES;
    if (!quiet(w) || !m->barrier(m->cookie,J19_RELEASE)) return fail(w);
    for (U i=0;i<PAGE/4;i++) if (s[i]) return fail(w);
    if (j19_pt_open(&w->table,p->arena,scratch,&pt_ops,w)) return fail(w);
    return 1;
}
int j19_window_engines(W *w,H receipts,const j19_channel channels[2],const j19_flow *q)
{
    if (!w || w->state!=J19_W_PAGES || !channels || !q || !quiet(w)) return 0;
    if (j19_pt_verify_all(&w->table) || !grant(w,J19_GT_ACCESS) ||
        !j19_gt_live(&w->map)) return fail(w);
    w->constant_mode=addressing(w);
    if (!w->constant_mode) return fail(w);
    w->receipts=receipts; w->flow=q;
    for (U i=0;i<2;i++) w->channels[i]=channels[i];
    w->state=J19_W_ENGINES;
    if (!j19_port_open(&w->port,&bus,w,w->pool->arena,receipts,channels,q)) return fail(w);
    return 1;
}

/* Address lookup is for rechecking driver-generated bytes only. Never use
 * a GPU address supplied by a client to select a private allocation. */
static int resolve(W *w,U gpu,U role,H *h,U *bytes)
{
    if (!gpu || (gpu&(PAGE-1))) return 0;
    for (U i=0;i<SLOTS;i++) {
        const j19_pt_span *s=w->table.span+i;
        if (!s->pages || s->first!=gpu/PAGE) continue;
        if (i!=s->handle.slot || !view(w,s->handle,role,0,4)) return 0;
        *h=s->handle;
        *bytes=w->pool->blocks[i].requested;
        return 1;
    }
    return 0;
}
static int linear(W *w,U gpu,U pitch,U bpp,U extra,j19_dd_surface *s)
{
    U bytes;
    if (!pitch || (pitch&63) || pitch>32767 ||
        (!resolve(w,gpu,J19_DMA_COLOR,&s->handle,&bytes) &&
         !(extra && resolve(w,gpu,extra,&s->handle,&bytes)))) return 0;
    s->width=pitch/bpp; s->height=bytes/pitch; s->pitch=pitch;
    if (s->height>32767) s->height=32767;
    s->format=bpp==4?J19_BLT_LINEAR_XRGB8888:J19_BLT_LINEAR_RGB565;
    return 1;
}
static int copy_job(W *w,const j19_job *job)
{
    const U *p=job->ring;
    U n=job->length,bpp=(p[0]&0x300000)?4:2;
    j19_dd_surface dst,src;
    j19_dd_rect to={p[2]&65535,p[2]>>16,p[3]&65535,p[3]>>16},from;
    j19_job check;
    if ((n!=10 && n!=12 && n!=14) || to.right<=to.left || to.bottom<=to.top ||
        !linear(w,p[4],p[1]&65535,bpp,n==12?J19_DMA_READBACK:0,&dst)) return 0;
    if (n!=10) {
        /* System transfers use a single temporary allocation, only on a
         * plain copy. Never use it for fill, keys or transfer to another
         * staging allocation, and never import a readback as a source. */
        int download=w->pool->blocks[dst.handle.slot].role==J19_DMA_READBACK;
        if (!linear(w,p[7],p[6],bpp,n==12 && !download?J19_DMA_UPLOAD:0,&src)) return 0;
        from.left=p[5]&65535; from.top=p[5]>>16;
        from.right=from.left+to.right-to.left; from.bottom=from.top+to.bottom-to.top;
        if (download && (to.left || to.top || to.bottom!=dst.height)) return 0;
        if (w->pool->blocks[src.handle.slot].role==J19_DMA_UPLOAD &&
            (from.left || from.top || from.bottom!=src.height)) return 0;
    }
    if (!j19_engine_blt_op(w->pool->arena,n==10?J19_DD_FILL:n==12?J19_DD_COPY:J19_DD_KEY,
            &dst,&to,n==10?NULL:&src,n==10?NULL:&from,n==10?p[5]:n==12?0:p[8],
            w->receipts,job->serial,&check) || check.length!=n) return 0;
    for (U i=0;i<n;i++) if (check.ring[i]!=p[i]) return 0;
    return 1;
}
static int color(W *w,const U *s,int source,H *out)
{
    U bytes,width=(s[2]&65535)+1,height=(s[2]>>16)+1,pitch=s[3]+1;
    U bpp=s[0]==((1u<<29)|(256u<<18))?2:4;
    if (bpp==4 && s[0]!=((1u<<29)|(192u<<18)) && !(source && s[0]==((1u<<29)|(233u<<18))))
        return 0;
    return resolve(w,s[1],J19_DMA_COLOR,out,&bytes) && width<=16384 && height<=16384 &&
        pitch>=bpp*width && pitch<=65536 && !(pitch&63) &&
        pitch*((height+1)&~1u)+(source?64:0)<=bytes;
}
/* Check the programmed VS constant packet as well as the configured mode.
 * INSTPM[6] disables hardware dynamic-state bounds checking in absolute
 * mode. Only allow the matching matrix range in this batch's own page. */
static int constants(const W *w,const j19_pipe_fragment *f)
{
    const U *v=f->dw+24;
    U push=v[1],base=w->constant_mode==J19_CONSTANT_ABSOLUTE?f->base:0;
    if (v[0]!=0x78150005 || v[2] || v[4] || v[5] || v[6]) return 0;
    if (!push) return v[3]==1;
    return (push==2 || push==6) && v[3]==(base|J19_MATRIX|1u);
}
int j19_window_upload(W *w,H h,const j19_batch *b,const j19_job *job)
{
    if (!w || w->state!=J19_W_ENGINES || !quiet(w) || !b || !job ||
        !w->flow->next || job->serial<w->flow->next ||
        job->serial-w->flow->next>=J19_FLOW_LIMIT || job->address!=w->flow->address ||
        !engines(w,h.epoch)) return 0;
    volatile U *out=view(w,h,J19_DMA_BATCH,0,J19_DRAW_STORAGE);
    if (!out) return 0;
    j19_upload *u=w->ready+h.slot;
    u->serial=0;
    const U *z=b->pipe.zbuffer;
    U bytes;
    if (!constants(w,&b->pipe) ||
        !j19_engine_image(w->pool->arena,h,b,job,w->image,sizeof w->image) ||
        !color(w,w->image+16,0,&u->target)) return 0;
    /* Never re-interpret a 32-bit source as 565 or vice versa. */
    U narrow=w->image[16]==((1u<<29)|(256u<<18));
    if (narrow && (z[1] || b->pipe.count!=J19_PIPE_WORDS)) return 0;
    if (b->pipe.count==J19_PIPE_WORDS &&
        narrow!=(w->image[J19_TEXTURE/4]==((1u<<29)|(256u<<18)))) return 0;
    u->source.epoch=u->depth.epoch=0;
    if (b->pipe.count==J19_PIPE_WORDS &&
        (!color(w,w->image+J19_TEXTURE/4,1,&u->source) || u->source.slot==u->target.slot))
        return 0;
    if (z[1]) {
        U width=((z[2]>>4)&16383)+1,height=(z[2]>>18)+1;
        U length=j19_z16_size(width,height);
        if (!length || (z[0]&0x3ffff)+1!=j19_z16_pitch(width) ||
            !resolve(w,z[1],J19_DMA_DEPTH,&u->depth,&bytes) || length>bytes ||
            w->image[18]!=((height-1)<<16|(width-1))) return 0;
    } else if (z[0]!=0xe0040000 || z[2]) return 0;
    for (U i=0;i<J19_DRAW_STORAGE/4;i++) out[i]=w->image[i];
    if (!sync(w,J19_RELEASE) || !quiet(w) || !sync(w,J19_ACQUIRE)) return fail(w);
    for (U i=0;i<J19_DRAW_STORAGE/4;i++) if (out[i]!=w->image[i]) return fail(w);
    u->storage=h;
    u->serial=job->serial;
    return 1;
}
static int uploaded(W *w,const j19_job *job)
{
    H h;
    U bytes;
    if (job->length!=2 || job->ring[0]!=0x18800000 || job->ring[1]<PAGE ||
        !resolve(w,job->ring[1]-PAGE,J19_DMA_BATCH,&h,&bytes)) return 0;
    j19_upload *u=w->ready+h.slot;
    if (u->serial!=job->serial || u->storage.generation!=h.generation ||
        u->storage.slot!=h.slot || u->storage.epoch!=h.epoch || bytes!=J19_DRAW_STORAGE ||
        !view(w,u->target,J19_DMA_COLOR,0,4) ||
        (u->source.epoch && !view(w,u->source,J19_DMA_COLOR,0,4)) ||
        (u->depth.epoch && !view(w,u->depth,J19_DMA_DEPTH,0,4))) return 0;
    u->serial=0;
    return 1;
}
int j19_window_post(W *w,const j19_post *post)
{
    if (!w || w->state!=J19_W_ENGINES) return 0;
    const j19_flow *q=w->flow;
    if (!post || q->index>=q->count || q->count>J19_FLOW_LIMIT || q->fault ||
        w->port.busy || !engines(w,q->epoch)) return fail(w);
    const j19_job *j=q->jobs+q->index;
    if (!(j->engine==J19_RCS?uploaded(w,j):j->engine==J19_BCS && copy_job(w,j)) ||
        !j19_gt_fifo(&w->map,1) || !j19_port_post(&w->port,q,post)) return fail(w);
    return 1;
}
int j19_window_sample(W *w,U engine,j19_sample *sample)
{
    if (!w || w->state!=J19_W_ENGINES) return 0;
    return j19_port_sample(&w->port,w->flow,engine,sample) || fail(w);
}
int j19_window_stop(W *w)
{
    if (!w || !w->state || w->state==J19_W_CLOSED) return 0;
    if (!grant(w,J19_GT_STOPPED) || !w->map.barrier(w->map.cookie,J19_ACQUIRE))
        return fail(w);
    w->state=J19_W_STOPPED;
    return 1;
}
int j19_window_close(W *w)
{
    if (!w || w->state!=J19_W_STOPPED || !quiet(w) || !j19_gt_live(&w->map)) return 0;
    if (w->table.state && w->table.state!=J19_PT_CLOSED && j19_pt_drain(&w->table))
        return 0;
    if (!publish(w)) return 0;
    w->state=J19_W_CLOSED;
    w->map.wake->window=NULL; w->map.wake=NULL;
    w->map.mmio=NULL; w->map.cookie=NULL; w->pool=NULL; w->flow=NULL;
    for (U i=0;i<J19_DRAW_STORAGE/4;i++) w->image[i]=0;
    return 1;
}

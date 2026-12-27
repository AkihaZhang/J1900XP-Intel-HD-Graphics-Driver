/* NT HAL subset, not a D3D9 capability claim. No entry point receives a raw
 * context pointer. The singleton is only attached by a serialized backend. */
#include "j19_d3d.h"

#define DXRET(p,hr) ((p)->ddrval=(hr),1u)
#define BAD_CONTEXT 0x200u
#define NO_CONTEXT 0x201u
#define UNPARSED MAKE_DDHRESULT(3000)
#define MAX_CAPTURE 65536u
static j19_device *adapter;
static unsigned sequence;

BOOL j19_d3d_available(j19_device *d)
{
    j19_render *r=d->render;
    return d->bpp==4 && r && r->urb_kb>=16 && r->acquire && r->release && r->capture && r->prepare &&
        (r->mode==J19_CONSTANT_ABSOLUTE || r->mode==J19_CONSTANT_RELATIVE);
}
BOOL j19_d3d_attach(j19_device *d)
{
    if (adapter || !j19_d3d_available(d) || d->render->count || d->render->pages || d->render->uploads) return FALSE;
    adapter=d;
    return TRUE;
}
static void discard(j19_context *c)
{
    if (c->target) --c->target->refs;
    if (c->depth) --c->depth->refs;
    j19_zero(c,sizeof *c);
}
void j19_d3d_detach(j19_device *d)
{
    if (adapter!=d) return;
    adapter=NULL;
    j19_zero(d->render->system,sizeof d->render->system);
    for (unsigned i=0;i<J19_CONTEXTS;i++) discard(&d->render->contexts[i]);
}
BOOL j19_d3d_retire(j19_device *d)
{
    j19_render *r=d->render;
    if (!r) return TRUE;
    while (r->pages) {
        j19_gtt_handle h=r->state[r->pages-1];
        if (d->table->state!=J19_PT_CLOSED && j19_pt_remove(d->table,h)) {
            d->lost=TRUE;
            return FALSE;
        }
        if (!r->release(d,h)) {
            d->lost=TRUE;
            return FALSE;
        }
        --r->pages;
    }
    while (r->uploads) {
        j19_gtt_handle h=r->sources[r->uploads-1];
        if ((d->table->state!=J19_PT_CLOSED && j19_pt_remove(d->table,h)) ||
            !r->release_upload(d,h)) {
            d->lost=TRUE;
            return FALSE;
        }
        --r->uploads;
    }
    r->count=0;
    d->held=0;
    return TRUE;
}

static j19_context *context(unsigned id)
{
    j19_device *d=adapter;
    if (!d || !d->enabled || !id) return NULL;
    for (unsigned i=0;i<J19_CONTEXTS;i++) {
        j19_context *c=d->render->contexts+i;
        if (c->serial==id && c->owner==d->ops->process(d)) return c;
    }
    return NULL;
}
/* Video-memory resources only. Runtime handles are scoped to lpDDLcl,
 * further restricted to a live owner PID. Never index a table by handle. */
static j19_surface *resource(j19_context *c,unsigned handle,unsigned usage)
{
    if (!handle || !adapter || adapter->lost) return NULL;
    for (unsigned i=0;i<J19_SURFACES;i++) {
        j19_surface *s=adapter->surfaces+i;
        if (s->client==c->client && s->runtime_id==handle && (s->caps&usage) &&
            s->owner==c->owner && j19_lookup(adapter,c->dd,s->local)==s) return s;
    }
    return NULL;
}
void j19_d3d_forget(j19_device *d,j19_surface *s)
{
    if (!s->client || !s->runtime_id || !d->render) return;
    for (unsigned i=0;i<J19_CONTEXTS;i++) {
        j19_context *c=d->render->contexts+i;
        if (c->client!=s->client || c->owner!=s->owner) continue;
        if (c->dp2.texture.handle==s->runtime_id) c->dp2.texture.handle=0;
        if (c->dp2.stream_handle==s->runtime_id) {
            c->dp2.stream_handle=c->dp2.stream_offset=c->dp2.stream_stride=0;
        }
        if (c->dp2.index_handle==s->runtime_id) c->dp2.index_handle=c->dp2.index_stride=0;
    }
    s->client=NULL;
    s->runtime_id=0;
}

static j19_system *find_system(DD_DIRECTDRAW_LOCAL *client,unsigned id)
{
    for (unsigned i=0;i<J19_SURFACES;i++) {
        j19_system *v=adapter->render->system+i;
        if (v->client==client && v->id==id) return v;
    }
    return NULL;
}
/* System memory belongs to the runtime. Never keep a mapped view, install
 * a user PTE, write dwReserved1 or resolve the token directly in this code. */
static HRESULT system_ex(DD_DIRECTDRAW_LOCAL *client,DD_SURFACE_LOCAL *l,unsigned id)
{
    j19_device *d=adapter;
    DD_SURFACE_GLOBAL *g=l->lpGbl;
    unsigned pid=d->ops->process(d),caps=l->ddsCaps.dwCaps;
    if (!d->render->upload || !d->render->release_upload) return DDERR_UNSUPPORTED;
    if (!g || !pid) return DDERR_INVALIDOBJECT;
    j19_system *old=find_system(client,id),*free_slot=NULL;
    if (old && (old->owner!=pid || old->local!=(ULONG_PTR)l || old->global!=(ULONG_PTR)g))
        return DDERR_INVALIDOBJECT;
    if (!g->fpVidMem) {
        /* D3dCreateSurfaceEx with null fpVidMem disassociates system memory.
         * Already submitted work uses its own immutable upload pages. */
        if (!old) return DDERR_INVALIDOBJECT;
        j19_zero(old,sizeof *old);
        return DD_OK;
    }
    if (d->lost) return DDERR_SURFACELOST;
    if ((caps!=(DDSCAPS_SYSTEMMEMORY|DDSCAPS_TEXTURE) &&
         caps!=(DDSCAPS_SYSTEMMEMORY|DDSCAPS_OFFSCREENPLAIN)) ||
        l->lpSurfMore->dwMipMapCount>1 || l->lpSurfMore->capsEx[0] ||
        l->lpSurfMore->capsEx[1] || l->lpSurfMore->capsEx[2]) return DDERR_UNSUPPORTED;
    unsigned alpha=!!(g->ddpfSurface.dwFlags&DDPF_ALPHAPIXELS);
    if (!j19_native_format(d,&g->ddpfSurface,alpha)) return DDERR_INVALIDPIXELFORMAT;
    unsigned width=g->wWidth,height=g->wHeight,pitch=(unsigned)g->lPitch;
    if (!width || !height || width>8176 || height>16384 || pitch<4*width ||
        pitch>65536 || (pitch&3) || g->fpVidMem<65536 ||
        g->fpVidMem>0x80000000u-((height-1)*pitch+width*4)) return DDERR_INVALIDPARAMS;
    for (unsigned i=0;i<J19_SURFACES;i++) {
        const j19_surface *v=d->surfaces+i;
        j19_system *s=d->render->system+i;
        if ((v->client==client && v->runtime_id==id) || v->local==l || v->global==g ||
            (s!=old && s->client==client && (s->local==(ULONG_PTR)l || s->global==(ULONG_PTR)g)))
            return DDERR_INVALIDOBJECT;
        if (!s->id && !free_slot) free_slot=s;
    }
    if (old) return old->token==g->fpVidMem && old->caps==caps && old->alpha==alpha &&
        old->width==width && old->height==height && old->pitch==pitch?DD_OK:DDERR_INVALIDOBJECT;
    if (!free_slot) return DDERR_OUTOFMEMORY;
    *free_slot=(j19_system){client,id,pid,caps,width,height,pitch,alpha,
                            (ULONG_PTR)l,(ULONG_PTR)g,g->fpVidMem};
    return DD_OK;
}

static DWORD APIENTRY create_ex(DD_CREATESURFACEEXDATA *p)
{
    j19_device *d=adapter;
    DD_SURFACE_LOCAL *l;
    DD_DIRECTDRAW_LOCAL *client;
    j19_surface *s;
    DD_SURFACE_MORE *more;
    unsigned id;
    if (!p) return 0;
    if (!d || !d->enabled) return HANDLED(p,DDERR_SURFACELOST);
    if (p->dwFlags) return HANDLED(p,DDERR_UNSUPPORTED); /* no handle swaps */
    if (!(client=p->lpDDLcl) || !client->lpGbl || j19_from_pdev(client->lpGbl->dhpdev)!=d ||
        !(l=p->lpDDSLcl) || !(more=l->lpSurfMore) || !(id=more->dwSurfaceHandle))
        return HANDLED(p,DDERR_INVALIDPARAMS);
    if (l->ddsCaps.dwCaps&DDSCAPS_SYSTEMMEMORY) return HANDLED(p,system_ex(client,l,id));
    if (d->lost) return HANDLED(p,DDERR_SURFACELOST);
    if (more->dwMipMapCount>1) return HANDLED(p,DDERR_UNSUPPORTED);
    if (find_system(client,id)) return HANDLED(p,DDERR_INVALIDOBJECT);
    s=j19_lookup(d,client->lpGbl,l);
    if (!s) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (s->runtime_id) return HANDLED(p,(s->client==client && s->runtime_id==id)?
                                      DD_OK:DDERR_INVALIDOBJECT);
    for (unsigned i=0;i<J19_SURFACES;i++) {
        j19_surface *other=d->surfaces+i;
        if (other->client==client && other->runtime_id==id)
            return HANDLED(p,DDERR_INVALIDOBJECT);
    }
    for (unsigned i=0;i<J19_CONTEXTS;i++) {
        j19_context *c=d->render->contexts+i;
        if ((c->target==s || c->depth==s) && c->client!=client) return HANDLED(p,DDERR_INVALIDOBJECT);
    }
    s->client=client;
    s->runtime_id=id;
    return HANDLED(p,DD_OK);
}
static DWORD APIENTRY destroy_local(DD_DESTROYDDLOCALDATA *p)
{
    j19_device *d=adapter;
    unsigned pid;
    if (!p) return 0;
    if (!d || !d->enabled || p->dwFlags || !p->pDDLcl || !p->pDDLcl->lpGbl ||
        p->pDDLcl->lpGbl->dhpdev==NULL || j19_from_pdev(p->pDDLcl->lpGbl->dhpdev)!=d ||
        !(pid=d->ops->process(d))) return HANDLED(p,DDERR_INVALIDOBJECT);
    /* This only drops associations. DD owns video-memory destruction.
     * Keep any in-flight references until the hardware fence retires. */
    for (unsigned i=0;i<J19_CONTEXTS;i++) {
        j19_context *c=d->render->contexts+i;
        if (c->client==p->pDDLcl && c->owner==pid) discard(c);
    }
    for (unsigned i=0;i<J19_SURFACES;i++) {
        j19_surface *s=d->surfaces+i;
        if (s->client==p->pDDLcl && s->owner==pid) j19_d3d_forget(d,s);
        j19_system *v=d->render->system+i;
        if (v->client==p->pDDLcl && v->owner==pid) j19_zero(v,sizeof *v);
    }
    return HANDLED(p,DD_OK);
}

static BOOL same_size(const j19_surface *s,const j19_surface *z)
{
    return s->image.width==z->image.width && s->image.height==z->image.height;
}
static j19_surface *resolve_z(j19_context *c,j19_dp2_depth z)
{
    if (z.kind==J19_Z_HANDLE) return resource(c,z.handle,DDSCAPS_ZBUFFER);
    return z.kind==J19_Z_ENTRY?c->depth:NULL;
}
static void hold_z(j19_context *c,j19_surface *z,j19_dp2_context *next)
{
    if (c->depth!=z) {
        if (z) ++z->refs;
        if (c->depth) --c->depth->refs;
        c->depth=z;
    }
    next->depth=(j19_dp2_depth){z?J19_Z_ENTRY:J19_Z_NONE,0};
}
static HRESULT bind_target(j19_context *c,DD_SURFACE_LOCAL *target,DD_SURFACE_LOCAL *z)
{
    j19_surface *s,*depth=NULL;
    if (!target) return DDERR_UNSUPPORTED;
    s=j19_lookup(adapter,c->dd,target);
    if (!s || adapter->lost) return DDERR_SURFACELOST;
    if (s->client && s->client!=c->client) return DDERR_INVALIDOBJECT;
    if (!(s->caps&DDSCAPS_3DDEVICE)) return DDERR_INVALIDPARAMS;
    if (s->locked) return DDERR_SURFACEBUSY;
    if (z) {
        depth=j19_lookup(adapter,c->dd,z);
        if (!depth || (depth->client && depth->client!=c->client)) return DDERR_INVALIDOBJECT;
        if (!(depth->caps&DDSCAPS_ZBUFFER)) return DDERR_UNSUPPORTED;
        if (!same_size(s,depth)) return DDERR_INVALIDPARAMS;
        if (depth->locked) return DDERR_SURFACEBUSY;
    }
    if (!c->target) {
        if (j19_dp2_init(&c->dp2,s->image.width,s->image.height)) return DDERR_INVALIDPARAMS;
    } else {
        --c->target->refs;
        c->dp2.width=c->dp2.viewport.right=s->image.width;
        c->dp2.height=c->dp2.viewport.bottom=s->image.height;
        c->dp2.viewport.left=c->dp2.viewport.top=0;
        c->dp2.extra.scissor=c->dp2.viewport;
    }
    c->target=s;
    ++s->refs;
    hold_z(c,depth,&c->dp2);
    return DD_OK;
}
static DWORD APIENTRY context_create(D3DNTHAL_CONTEXTCREATEDATA *p)
{
    j19_device *d=adapter;
    j19_context *c=NULL;
    HRESULT hr;
    if (!p) return 0;
    p->dwhContext=0;
    if (!d || !d->enabled || d->lost || !p->lpDDLcl || !p->lpDDLcl->lpGbl ||
        j19_from_pdev(p->lpDDLcl->lpGbl->dhpdev)!=d || !p->dwPID ||
        p->dwPID!=d->ops->process(d)) return DXRET(p,DDERR_INVALIDOBJECT);
    for (unsigned i=0;i<J19_CONTEXTS;i++)
        if (!d->render->contexts[i].serial) { c=d->render->contexts+i; break; }
    if (!c || sequence==UINT_MAX) {
        p->ddrval=DDERR_OUTOFMEMORY;
        return NO_CONTEXT;
    }
    c->owner=p->dwPID; c->dd=p->lpDDLcl->lpGbl; c->client=p->lpDDLcl;
    hr=bind_target(c,p->lpDDSLcl,p->lpDDSZLcl);
    if (hr!=DD_OK) { discard(c); return DXRET(p,hr); }
    p->dwhContext=c->serial=++sequence;
    return DXRET(p,DD_OK);
}
static DWORD APIENTRY context_destroy(D3DNTHAL_CONTEXTDESTROYDATA *p)
{
    j19_context *c;
    if (!p) return 0;
    c=context(p->dwhContext);
    if (!c) { p->ddrval=DDERR_INVALIDOBJECT; return BAD_CONTEXT; }
    discard(c);
    return DXRET(p,DD_OK);
}
static DWORD APIENTRY destroy_all(D3DNTHAL_CONTEXTDESTROYALLDATA *p)
{
    j19_device *d=adapter;
    if (!p) return 0;
    if (!d || !p->dwPID || p->dwPID!=d->ops->process(d)) return DXRET(p,DDERR_INVALIDOBJECT);
    for (unsigned i=0;i<J19_CONTEXTS;i++) {
        j19_context *c=d->render->contexts+i;
        if (c->serial && c->owner==p->dwPID) discard(c);
    }
    return DXRET(p,DD_OK);
}
static DWORD APIENTRY set_target(D3DNTHAL_SETRENDERTARGETDATA *p)
{
    j19_context *c;
    if (!p) return 0;
    c=context(p->dwhContext);
    if (!c) { p->ddrval=DDERR_INVALIDOBJECT; return BAD_CONTEXT; }
    return DXRET(p,bind_target(c,p->lpDDS,p->lpDDSZ));
}

static HRESULT render_ready(j19_context *c)
{
    j19_surface *s=c->target;
    if (!s || j19_lookup(adapter,c->dd,s->local)!=s) return DDERR_SURFACELOST;
    if (c->depth && j19_lookup(adapter,c->dd,c->depth->local)!=c->depth) return DDERR_SURFACELOST;
    if (s->locked) return DDERR_SURFACEBUSY;
    return j19_ready(adapter,NULL,FALSE);
}

/* Both the D3D callback and DD stretch path stage the same private RCS
 * allocation. On failure the caller owns rollback of the whole request. */
static HRESULT render_job(j19_device *d,unsigned i,j19_surface *target,
                          j19_surface *source,j19_surface *z)
{
    j19_render *r=d->render;
    j19_gtt_handle *h=r->state+r->pages;
    j19_plan *plan=r->plan+i;
    j19_texture tex;
    if (source) {
        tex.image=source->image;
        tex.alpha=source->alpha;
        d->held|=1u<<(unsigned)(source-d->surfaces);
    }
    if (z) d->held|=1u<<(unsigned)(z-d->surfaces);
    if (!r->acquire(d,h)) return DDERR_OUTOFVIDEOMEMORY;
    ++r->pages;
    if (j19_pt_install(d->table,*h)) {
        d->lost=TRUE;
        return DDERR_SURFACELOST;
    }
    if (!j19_engine_group(d->arena,&target->image,*h,d->status,r->mode,r->urb_kb,
                          d->submitted+i+1,r->groups+i,source?&tex:NULL,z?&z->image:NULL,
                          &plan->batch,&plan->job)) return DDERR_UNSUPPORTED;
    return DD_OK;
}

static HRESULT finish(j19_device *d,unsigned n,HRESULT hr)
{
    j19_render *r=d->render;
    if (hr==DD_OK) {
        hr=r->prepare(d,r->plan,n);
        if (hr==DD_OK) {
            const j19_job *jobs[J19_EVENTS];
            for (unsigned i=0;i<n;i++) jobs[i]=&r->plan[i].job;
            r->count=n;
            hr=j19_dispatch(d,d->surfaces+r->plan[0].target_slot,NULL,jobs,n);
            if (hr==DD_OK || d->writing) return hr;
        } else if (hr==DDERR_SURFACELOST) d->lost=TRUE;
    }
    /* Retain grants on an uncertain page-table installation. */
    if (!d->lost && !j19_d3d_retire(d)) return DDERR_SURFACELOST;
    return hr;
}

HRESULT j19_d3d_stretch(j19_device *d,j19_surface *dst,const j19_dd_rect *to,
                        j19_surface *src,const j19_dd_rect *from)
{
    if (adapter!=d || !j19_d3d_available(d)) return DDERR_UNSUPPORTED;
    j19_render *r=d->render;
    if (d->writing || r->pages || r->uploads || r->count) return DDERR_WASSTILLDRAWING;
    if (!j19_engine_stretch(r->groups,&dst->image,to,&src->image,from,0))
        return DDERR_UNSUPPORTED;
    r->plan[0].kind=J19_DP2_DRAW;
    r->plan[0].target_slot=(unsigned)(dst-d->surfaces);
    d->held=1u<<r->plan[0].target_slot;
    return finish(d,1,render_job(d,0,dst,src,NULL));
}

/* Snapshot NOW, before any job in this request can be published. Only
 * tightly bounded private staging pages are ever read by the copy engine. */
static HRESULT stage_upload(j19_context *c,unsigned i,j19_surface *dst,const j19_system *src)
{
    j19_device *d=adapter;
    j19_render *r=d->render;
    j19_plan *plan=r->plan+i;
    const j19_dp2_blt *b=&r->groups[i].first.data.blt;
    if (!src || src->owner!=c->owner || src->client!=c->client ||
        (plan->kind==J19_DP2_TEXBLT && !(src->caps&DDSCAPS_TEXTURE))) return DDERR_INVALIDOBJECT;
    if (src->alpha!=dst->alpha) return DDERR_INVALIDPIXELFORMAT;
    unsigned width=b->from.right-b->from.left,height=b->from.bottom-b->from.top;
    unsigned pitch=(4*width+63)&~63u;
    if (!width || !height || width>8176 || height>16384 || b->from.right>src->width ||
        b->from.bottom>src->height || width!=b->to.right-b->to.left ||
        height!=b->to.bottom-b->to.top || b->filter) return DDERR_INVALIDPARAMS;
    if (pitch*height>d->budget || r->uploads>=J19_EVENTS) return DDERR_OUTOFVIDEOMEMORY;
    j19_dd_surface image={{0},width,height,pitch,J19_BLT_LINEAR_XRGB8888};
    HRESULT hr=r->upload(d,src,&b->from,&image);
    if (image.handle.epoch) r->sources[r->uploads++]=image.handle;
    if (hr!=DD_OK || !image.handle.epoch) {
        if (hr==DDERR_SURFACELOST || image.handle.epoch || hr==DD_OK) {
            d->lost=TRUE;
            return DDERR_SURFACELOST;
        }
        return hr;
    }
    if (j19_pt_install(d->table,image.handle)) {
        d->lost=TRUE;
        return DDERR_SURFACELOST;
    }
    j19_dd_rect to={b->to.left,b->to.top,b->to.right,b->to.bottom};
    j19_dd_rect from={0,0,width,height};
    plan->kind=J19_DP2_BLT;
    return j19_engine_blt(d->arena,&dst->image,&to,&image,&from,0,d->status,
                          d->submitted+i+1,&plan->job)?DD_OK:DDERR_INVALIDPARAMS;
}

static HRESULT stage_blt(j19_context *c,unsigned i,j19_surface *dst)
{
    j19_device *d=adapter;
    j19_render *r=d->render;
    j19_dp2_group *group=r->groups+i;
    j19_plan *plan=r->plan+i;
    const j19_dp2_blt *b=&group->first.data.blt;
    BOOL tex=plan->kind==J19_DP2_TEXBLT;
    if (tex && !(dst->caps&DDSCAPS_TEXTURE)) return DDERR_INVALIDOBJECT;
    if (tex || plan->kind==J19_DP2_SURFACEBLT) {
        const j19_system *system=find_system(c->client,b->source);
        if (system || !tex) return stage_upload(c,i,dst,system);
    }
    j19_surface *src=resource(c,b->source,tex?DDSCAPS_TEXTURE:DDSCAPS_TEXTURE|DDSCAPS_OFFSCREENPLAIN);
    if (!src || src==dst) return DDERR_INVALIDOBJECT;
    if (src->locked) return DDERR_SURFACEBUSY;
    if (src->alpha!=dst->alpha) return DDERR_INVALIDPIXELFORMAT;
    j19_dd_rect to={b->to.left,b->to.top,b->to.right,b->to.bottom};
    j19_dd_rect from={b->from.left,b->from.top,b->from.right,b->from.bottom};
    if (to.right-to.left==from.right-from.left && to.bottom-to.top==from.bottom-from.top) {
        plan->kind=J19_DP2_BLT;
        d->held|=1u<<(unsigned)(src-d->surfaces);
        if (!j19_engine_blt(d->arena,&dst->image,&to,&src->image,&from,0,
                            d->status,d->submitted+i+1,&plan->job)) return DDERR_INVALIDPARAMS;
        return DD_OK;
    }
    /* Conversion replaces the decoded event. All parameters have already
     * been copied, and the source and destination remain private leases. */
    if (!j19_engine_stretch(group,&dst->image,&to,&src->image,&from,b->filter==2))
        return DDERR_UNSUPPORTED;
    plan->kind=J19_DP2_DRAW;
    return render_job(d,i,dst,src,NULL);
}

static HRESULT stage(j19_context *c,unsigned n,unsigned *error)
{
    j19_device *d=adapter;
    j19_render *r=d->render;
    HRESULT hr=DDERR_INVALIDPARAMS;
    if (!n) return DD_OK;
    if (n>UINT_MAX-d->submitted) return DDERR_OUTOFMEMORY;
    if (n>J19_EVENTS || r->pages || r->uploads || r->count) return DDERR_WASSTILLDRAWING;
    for (unsigned i=0;i<n;i++) {
        hr=DDERR_INVALIDPARAMS;
        j19_dp2_group *group=r->groups+i;
        const j19_dp2_event *e=&group->first;
        j19_plan *plan=r->plan+i;
        BOOL blit=e->kind==J19_DP2_BLT || e->kind==J19_DP2_SURFACEBLT || e->kind==J19_DP2_TEXBLT;
        unsigned usage=(blit || e->kind==J19_DP2_COLORFILL)?
            DDSCAPS_TEXTURE|DDSCAPS_OFFSCREENPLAIN:DDSCAPS_3DDEVICE;
        j19_surface *target=e->target_handle?resource(c,e->target_handle,usage):c->target;
        *error=e->command_offset;
        if (!target) { hr=DDERR_INVALIDOBJECT; goto rollback; }
        if (target->locked) { hr=DDERR_SURFACEBUSY; goto rollback; }
        const j19_dd_surface *t=&target->image;
        plan->target_slot=(unsigned)(target-d->surfaces);
        d->held|=1u<<plan->target_slot;
        if (e->kind==J19_DP2_CLEAR && (e->data.clear.planes&2)) {
            if (!j19_engine_depth_clear(group)) { hr=DDERR_UNSUPPORTED; goto rollback; }
        }
        plan->kind=e->kind;
        if (e->kind==J19_DP2_DRAW) {
            const j19_dp2_draw *draw=&e->data.draw;
            j19_surface *source=NULL,*z=NULL;
            if (draw->triangle.state.zenable) {
                z=resolve_z(c,e->depth);
                if (!z) { hr=DDERR_UNSUPPORTED; goto rollback; }
                if (!same_size(target,z)) { hr=DDERR_INVALIDPARAMS; goto rollback; }
                if (z->locked) { hr=DDERR_SURFACEBUSY; goto rollback; }
            }
            if (draw->texture.handle) {
                source=resource(c,draw->texture.handle,DDSCAPS_TEXTURE);
                if (!source || source==target) { hr=DDERR_INVALIDOBJECT; goto rollback; }
                if (source->locked) { hr=DDERR_SURFACEBUSY; goto rollback; }
            }
            hr=render_job(d,i,target,source,z);
            if (hr!=DD_OK) goto rollback;
        } else if (blit) {
            hr=stage_blt(c,i,target);
            if (hr!=DD_OK) goto rollback;
        } else if (e->kind==J19_DP2_CLEAR || e->kind==J19_DP2_COLORFILL) {
            plan->kind=J19_DP2_CLEAR;
            const j19_dp2_clear *v=&e->data.clear;
            j19_dd_rect a={v->rect.left,v->rect.top,v->rect.right,v->rect.bottom};
            if (!j19_engine_blt(d->arena,t,&a,NULL,NULL,v->argb,d->status,
                                d->submitted+i+1,&plan->job)) goto rollback;
        } else goto rollback;
    }
    *error=0;
    return finish(d,n,DD_OK);
rollback:
    return finish(d,n,hr);
}

/* Decode twice over immutable snapshots, then stage a whole submission.
 * Keep contexts unchanged even if the last page, state or submit fails. */
static HRESULT decode(j19_context *c,const unsigned char *cmd,unsigned len,
                      const unsigned char *vb,unsigned bytes,unsigned fvf,unsigned *error)
{
    j19_render *r=adapter->render;
    j19_dp2_context *next=&r->next;
    HRESULT hr;
    unsigned n;
    int rc;
    j19_dp2_resources list={r->views,0,r->targets,0};
    j19_surface *target;
    _Static_assert(J19_SURFACES<=J19_BUFFER_LIMIT,"buffer view capacity");
    for (unsigned i=0;i<J19_SURFACES;i++) {
        j19_surface *s=adapter->surfaces+i;
        if (!s->runtime_id || s->client!=c->client ||
            s->owner!=c->owner || j19_lookup(adapter,c->dd,s->local)!=s) continue;
        if (!s->buffer_kind) {
            j19_dp2_target *t=r->targets+list.target_count++;
            t->handle=s->runtime_id;
            t->width=s->image.width;
            t->height=s->image.height;
            t->busy=s->locked;
            t->role=(s->caps&DDSCAPS_ZBUFFER)?J19_TARGET_DEPTH:
                (s->caps&DDSCAPS_3DDEVICE)?J19_TARGET_RENDER:J19_TARGET_IMAGE;
            continue;
        }
        j19_dp2_buffer *v=r->views+list.buffer_count++;
        v->kind=s->buffer_kind;
        v->handle=s->runtime_id;
        v->bytes=s->bytes;
        v->data=s->locked || !adapter->render->buffer ? NULL : adapter->render->buffer(adapter,s);
    }
    _Static_assert(2*J19_SURFACES<=J19_TARGET_LIMIT,"system and video targets");
    for (unsigned i=0;i<J19_SURFACES;i++) {
        const j19_system *s=r->system+i;
        if (s->id && s->owner==c->owner && s->client==c->client)
            r->targets[list.target_count++]=(j19_dp2_target){s->id,s->width,s->height,0,J19_TARGET_SYSTEM};
    }
    if (adapter->lost) {
        j19_zero(r->views,sizeof r->views);
        return DDERR_SURFACELOST;
    }
    j19_copy(next,&c->dp2,sizeof *next);
    rc=j19_dp2_decode_groups(next,cmd,len,vb,bytes,fvf,&list,r->groups,J19_EVENTS,&n,error);
    j19_zero(r->views,sizeof r->views);
    if (rc==J19_DP2_NO_BUFFER || rc==J19_DP2_NO_TARGET) return DDERR_INVALIDOBJECT;
    if (rc==J19_DP2_BUFFER_BUSY) return DDERR_SURFACEBUSY;
    if (rc==J19_DP2_UNSUPPORTED) return UNPARSED;
    if (rc==J19_DP2_CAPACITY) return DDERR_OUTOFMEMORY;
    if (rc!=J19_DP2_OK) return DDERR_INVALIDPARAMS;
    if (next->texture.handle && !resource(c,next->texture.handle,DDSCAPS_TEXTURE))
        return DDERR_INVALIDOBJECT;
    target=next->target_handle?resource(c,next->target_handle,DDSCAPS_3DDEVICE):c->target;
    if (!target) return DDERR_INVALIDOBJECT;
    j19_surface *z=resolve_z(c,next->depth);
    if (next->depth.kind && !z) return DDERR_INVALIDOBJECT;
    if (z && !same_size(target,z)) return DDERR_INVALIDPARAMS;
    hr=stage(c,n,error);
    if (hr==DD_OK) {
        /* The active target holds a separate reference. In-flight targets
         * are protected by the submission mask even if a context dies. */
        if (target!=c->target) {
            ++target->refs;
            --c->target->refs;
            c->target=target;
        }
        next->target_handle=0;
        hold_z(c,z,next);
        j19_copy(&c->dp2,next,sizeof *next);
    }
    return hr;
}
static DWORD APIENTRY draw2(D3DNTHAL_DRAWPRIMITIVES2DATA *p)
{
    const unsigned char *cmd,*vb=NULL;
    unsigned bytes,offset=0,stride;
    j19_context *c;
    j19_render *r;
    HRESULT hr;
    if (!p) return 0;
    p->dwErrorOffset=p->dwCommandOffset;
    c=context(p->dwhContext);
    if (!c) { p->ddrval=DDERR_INVALIDOBJECT; return BAD_CONTEXT; }
    hr=render_ready(c);
    if (hr!=DD_OK) return DXRET(p,hr);
    /* Single buffering. SWAP and REQ* are hints, never exchange buffers.
     * EXECUTEBUFFER would also require updating the runtime's state array. */
    if ((p->dwFlags&~0x3du) || !j19_fvf_stride(p->dwVertexType))
        return DXRET(p,DDERR_UNSUPPORTED);
    stride=p->dwVertexSize; /* aliases ddrval */
    if (!p->dwCommandLength || !p->lpDDCommands || p->dwCommandLength>MAX_CAPTURE ||
        p->dwCommandOffset>UINT_MAX-p->dwCommandLength ||
        stride!=j19_fvf_stride(p->dwVertexType) ||
        p->dwVertexLength>MAX_CAPTURE/stride) return DXRET(p,DDERR_INVALIDPARAMS);
    bytes=stride*p->dwVertexLength;
    if (p->dwVertexOffset>UINT_MAX-bytes) return DXRET(p,DDERR_INVALIDPARAMS);
    r=adapter->render;
    cmd=r->capture(adapter,J19_COMMANDS,p->lpDDCommands,p->dwCommandOffset,p->dwCommandLength);
    if (!cmd) return DXRET(p,DDERR_INVALIDPARAMS);
    if (bytes) {
        if (!p->lpDDVertex) return DXRET(p,DDERR_INVALIDPARAMS);
        vb=r->capture(adapter,(p->dwFlags&1)?J19_UM_VERTICES:J19_VERTICES,
                      p->lpDDVertex,p->dwVertexOffset,bytes);
        if (!vb) return DXRET(p,DDERR_INVALIDPARAMS);
    }
    hr=decode(c,cmd,p->dwCommandLength,vb,bytes,p->dwVertexType,&offset);
    p->dwErrorOffset=hr==DD_OK ? 0:p->dwCommandOffset+offset;
    return DXRET(p,hr);
}

static DWORD APIENTRY clear2(D3DNTHAL_CLEAR2DATA *p)
{
    j19_context *c;
    HRESULT hr;
    unsigned data[5+J19_EVENTS*4],offset=0,bytes;
    const unsigned char *rects;
    if (!p) return 0;
    c=context(p->dwhContext);
    if (!c) { p->ddrval=DDERR_INVALIDOBJECT; return BAD_CONTEXT; }
    hr=render_ready(c);
    if (hr!=DD_OK) return DXRET(p,hr);
    if (!p->dwFlags || (p->dwFlags&~3u) || ((p->dwFlags&2) && !c->depth) ||
        p->dwNumRects>J19_EVENTS) return DXRET(p,DDERR_UNSUPPORTED);
    bytes=p->dwNumRects*16;
    if (bytes) {
        if (!p->lpRects) return DXRET(p,DDERR_INVALIDPARAMS);
        rects=adapter->render->capture(adapter,J19_CLEAR_RECTS,p->lpRects,0,bytes);
        if (!rects) return DXRET(p,DDERR_INVALIDPARAMS);
        j19_copy(data+5,rects,bytes);
    }
    data[0]=42|(p->dwNumRects<<16);
    data[1]=p->dwFlags|(bytes?0:8); data[2]=p->dwFillColor; data[3]=p->depthBits; data[4]=0;
    return DXRET(p,decode(c,(const unsigned char *)data,20+bytes,NULL,0,J19_XYZ_DIFFUSE,&offset));
}

static DWORD APIENTRY validate(D3DNTHAL_VALIDATETEXTURESTAGESTATEDATA *p)
{
    j19_context *c;
    if (!p) return 0;
    p->dwNumPasses=0;
    c=context(p->dwhContext);
    if (!c) { p->ddrval=DDERR_INVALIDOBJECT; return BAD_CONTEXT; }
    if (adapter->lost) return DXRET(p,DDERR_SURFACELOST);
    if (p->dwFlags || !j19_stage_mode(&c->dp2.state,&c->dp2.texture))
        return DXRET(p,DDERR_UNSUPPORTED);
    if (c->dp2.texture.handle) {
        j19_surface *s=resource(c,c->dp2.texture.handle,DDSCAPS_TEXTURE);
        if (!s || s==c->target) return DXRET(p,DDERR_INVALIDOBJECT);
        if (s->locked) return DXRET(p,DDERR_SURFACEBUSY);
    }
    p->dwNumPasses=1;
    return DXRET(p,DD_OK);
}

static D3DNTHAL_CALLBACKS primary={sizeof primary,context_create,context_destroy,destroy_all,{0}};
static const D3DNTHAL_CALLBACKS2 secondary={sizeof secondary,1,set_target,{0}};
static const D3DNTHAL_CALLBACKS3 tertiary={sizeof tertiary,0xd,clear2,NULL,validate,draw2};
static const DD_MISCELLANEOUS2CALLBACKS misc2={sizeof misc2,10,NULL,create_ex,NULL,destroy_local};
static const GUID ids[]={
    {0x7bf06990,0x8794,0x11d0,{0x91,0x39,0x08,0,0x36,0xd2,0xef,2}},
    {0x0ba584e1,0x70b6,0x11d0,{0x88,0x9d,0,0xaa,0,0xbb,0xb7,0x6a}},
    {0xddf41230,0xec0a,0x11d0,{0xa9,0xb6,0,0xaa,0,0xc0,0x99,0x3e}},
    {0x406b2f00,0x3e5a,0x11d1,{0xb6,0x40,0,0xaa,0,0xa1,0xf9,0x6a}}
};
enum { QUERY_CAPS8=1, FORMAT_COUNT=2, FORMAT=3, DX_VERSION=4, QUERY_CAPS9=16,
       QUERY_DDI_VERSION=35 };
static const GUID info2_id={0xf828169c,0xa8e8,0x11d2,{0xa1,0xf2,0,0xa0,0xc9,0x83,0xea,0xf6}};
static BOOL guid_is(const GUID *a,const GUID *b)
{
    for (unsigned i=0;i<sizeof(GUID);i++)
        if (((const unsigned char *)a)[i]!=((const unsigned char *)b)[i]) return FALSE;
    return TRUE;
}

/* NT runtime-owned in/out buffer. GUID_DDStereoMode shares this GUID.
 * Per DDI, the outer dwExpectedSize is undefined for GetDriverInfo2. Read
 * dwMagic before accessing the rest. Never use reserved fields as input. */
static DWORD info2(DD_GETDRIVERINFODATA *p)
{
    DDNT_GETDRIVERINFO2DATA *q=p->lpvData;
    unsigned bytes;
    if (!q) return HANDLED(p,DDERR_INVALIDPARAMS);
    if (q->dwMagic!=0xffffffffu) return HANDLED(p,DDERR_CURRENTLYNOTAVAIL);
    switch (q->dwType) {
    case DX_VERSION: bytes=sizeof(DDNT_DXVERSION); break;
    case FORMAT_COUNT: bytes=sizeof(DDNT_GETFORMATCOUNTDATA); break;
    case FORMAT: bytes=sizeof(DDNT_GETFORMATDATA); break;
    case QUERY_CAPS8:
    case QUERY_CAPS9:
    case QUERY_DDI_VERSION:
    default:
        /* Do not advertise D3D8/9 before the runtime can create a device. */
        return HANDLED(p,DDERR_CURRENTLYNOTAVAIL);
    }
    if (q->dwExpectedSize<bytes) return HANDLED(p,DDERR_MOREDATA);
    if (q->dwType==DX_VERSION) {
        DWORD v=((DDNT_DXVERSION *)q)->dwDXVersion;
        /* Notification only. No mutable adapter-global runtime version. */
        if (v!=0x700 && v!=0x800 && v!=0x900) return HANDLED(p,DDERR_UNSUPPORTED);
    } else if (q->dwType==FORMAT_COUNT) {
        ((DDNT_GETFORMATCOUNTDATA *)q)->dwFormatCount=3;
    } else {
        DDNT_GETFORMATDATA *f=(DDNT_GETFORMATDATA *)q;
        DDPIXELFORMAT *pf=&f->format;
        if (f->dwFormatIndex>=3) return HANDLED(p,DDERR_INVALIDPARAMS);
        /* Private offscreen X8R8G8B8/A8R8G8B8 targets and textures.
         * No plain A8 allocations. No primary, scanout or 3DACCELERATION bit. */
        j19_zero(pf,sizeof *pf);
        pf->dwSize=sizeof *pf;
        pf->dwFlags=0x00200000u; /* DDPF_D3DFORMAT */
        if (f->dwFormatIndex==2) {
            pf->dwFourCC=80; /* non-lockable D3DFMT_D16 */
            pf->dwOperations=0x40u|0x80u;
        } else {
            pf->dwFourCC=f->dwFormatIndex?21:22;
            pf->dwOperations=1u|8u|(f->dwFormatIndex?0:0x4000u);
        }
    }
    p->dwActualSize=bytes;
    return HANDLED(p,DD_OK);
}

static DWORD APIENTRY driver_info(DD_GETDRIVERINFODATA *p)
{
    static const void *const tables[]={&primary,&secondary,&tertiary,&misc2};
    static const unsigned sizes[]={sizeof primary,sizeof secondary,sizeof tertiary,sizeof misc2};
    j19_device *d;
    if (!p || p->dwSize!=sizeof *p) return 0;
    p->dwActualSize=0;
    d=j19_from_pdev(p->dhpdev);
    if (!d || d->lost || !j19_d3d_available(d)) return HANDLED(p,DDERR_CURRENTLYNOTAVAIL);
    if (guid_is(&info2_id,&p->guidInfo)) return info2(p);
    if (p->dwExpectedSize && !p->lpvData)
        return HANDLED(p,DDERR_INVALIDPARAMS);
    for (unsigned i=0;i<sizeof ids/sizeof ids[0];i++) {
        if (!guid_is(&ids[i],&p->guidInfo)) continue;
        p->dwActualSize=sizes[i];
        if (p->dwExpectedSize<sizes[i]) return HANDLED(p,DDERR_MOREDATA);
        j19_copy(p->lpvData,tables[i],sizes[i]);
        return HANDLED(p,DD_OK);
    }
    return HANDLED(p,DDERR_CURRENTLYNOTAVAIL);
}

void j19_d3d_info(DD_HALINFO *h)
{
    /* Isolated backend exposes tables for testing, no DDCAPS_3D, DX9 caps
     * or DDI version until resource types and the runtime are supported. */
    h->GetDriverInfo=driver_info;
    h->dwFlags=4|8; /* GETDRIVERINFO and GETDRIVERINFO2 */
    h->lpD3DHALCallbacks=&primary;
}

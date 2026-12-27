/* NT5 x86 DirectDraw entry points. Single serialized adapter, one in-flight
 * submission. No user-provided address or opcode is used for a GPU command. */
#include "j19_d3d.h"

j19_device *j19_from_pdev(DHPDEV p)
{
    j19_device *d = p ? ((j19_link *)p)->device : NULL;
    const j19_backend *b = d ? d->ops : NULL;
    j19_gtt_region status;
    if (!b || !d->arena || !d->table || d->table->arena!=d->arena ||
        !j19_pt_bound(d->table,d->status) || !b->process || !b->allocate || !b->release ||
        !b->map || !b->unmap || !b->blt || !b->milliseconds || !b->quiesce ||
        !b->post || !b->sample || d->flow.epoch!=d->arena->epoch ||
        j19_gtt_describe(d->arena,d->status,&status) || !status.writable ||
        status.gpu_base!=d->flow.address || status.requested_bytes<4096 || (d->bpp!=2 && d->bpp!=4) || !d->budget || d->used>d->budget ||
        !d->width || !d->height || d->pitch>32767 || (d->pitch&63) ||
        d->width>d->pitch/d->bpp || d->height>32767) {
        if (d && d->enabled) d->lost=TRUE;
        return NULL;
    }
    return d;
}

static j19_device *active(DD_DIRECTDRAW_GLOBAL *dd)
{
    j19_device *d = dd ? j19_from_pdev(dd->dhpdev) : NULL;
    return d && d->enabled && !d->lost ? d : NULL;
}

static unsigned fmt(const j19_device *d)
{
    return d->bpp==2 ? J19_BLT_LINEAR_RGB565 : J19_BLT_LINEAR_XRGB8888;
}
static void format(const j19_device *d, DDPIXELFORMAT *f,unsigned alpha)
{
    j19_zero(f,sizeof *f);
    f->dwSize=sizeof *f;
    f->dwFlags=DDPF_RGB|(alpha?DDPF_ALPHAPIXELS:0);
    f->dwRGBAlphaBitMask=alpha ? 0xff000000u:0;
    f->dwRGBBitCount=8*d->bpp;
    f->dwRBitMask=d->bpp==2 ? 0xf800 : 0xff0000;
    f->dwGBitMask=d->bpp==2 ? 0x07e0 : 0x00ff00;
    f->dwBBitMask=d->bpp==2 ? 0x001f : 0x0000ff;
}
BOOL j19_native_format(const j19_device *d, const DDPIXELFORMAT *f,unsigned alpha)
{
    DDPIXELFORMAT v;
    format(d,&v,alpha);
    return f->dwSize==sizeof v && f->dwFlags==v.dwFlags && !f->dwFourCC &&
        f->dwRGBBitCount==v.dwRGBBitCount && f->dwRBitMask==v.dwRBitMask &&
        f->dwGBitMask==v.dwGBitMask && f->dwBBitMask==v.dwBBitMask &&
        f->dwRGBAlphaBitMask==v.dwRGBAlphaBitMask;
}
static BOOL z16_format(const DDPIXELFORMAT *f)
{
    return f->dwSize==sizeof *f && f->dwFlags==DDPF_ZBUFFER && !f->dwFourCC &&
        f->dwZBufferBitDepth==16 && !f->dwStencilBitDepth && f->dwZBitMask==0xffff &&
        !f->dwStencilBitMask && !f->dwRGBAlphaBitMask;
}

j19_surface *j19_lookup(j19_device *d, DD_DIRECTDRAW_GLOBAL *dd, DD_SURFACE_LOCAL *l)
{
    unsigned i;
    if (!d || !l || !dd) return NULL;
    for (i=0;i<J19_SURFACES;i++) {
        j19_surface *s=d->surfaces+i;
        DD_SURFACE_GLOBAL *g=s->global;
        if (s->local!=l || s->dd!=dd || s->owner!=d->ops->process(d)) continue;
        if (!s->serial || l->lpGbl!=g || s->serial!=l->dwReserved1 ||
            s->serial!=g->dwReserved1 || s->offset!=g->fpVidMem ||
            s->caps!=l->ddsCaps.dwCaps) return NULL;
        if (s->buffer_kind) return s->bytes==g->dwLinearSize ? s:NULL;
        if (s->image.width!=g->wWidth || s->image.height!=g->wHeight ||
            g->lPitch!=(LONG)s->image.pitch) return NULL;
        if (s->caps&DDSCAPS_ZBUFFER)
            return s->image.format==J19_D16_Y && z16_format(&g->ddpfSurface)?s:NULL;
        if (!j19_native_format(d,&g->ddpfSurface,s->alpha)) return NULL;
        return s;
    }
    return NULL;
}

/* The job list has been completely staged. Do not release a single grant
 * after publication unless all engines have retired or quiesced. */
HRESULT j19_dispatch(j19_device *d,j19_surface *dst,j19_surface *src,
                     const j19_job *const *jobs,unsigned n)
{
    j19_post post;
    /* The table owner still holds an exclusive idle lease. Finish the
     * complete readback before allowing the first irreversible TAIL. */
    if (!dst || !j19_pt_bound(d->table,dst->image.handle) ||
        (src && !j19_pt_bound(d->table,src->image.handle)) ||
        !j19_pt_bound(d->table,d->status) || j19_pt_verify_all(d->table)) goto missing;
    for (unsigned i=0;i<J19_SURFACES;i++)
        if ((d->held&(1u<<i)) && !j19_pt_bound(d->table,d->surfaces[i].image.handle))
            goto missing;
    if (d->render) for (unsigned i=0;i<d->render->pages;i++)
        if (!j19_pt_bound(d->table,d->render->state[i])) goto missing;
    if (d->render) for (unsigned i=0;i<d->render->uploads;i++)
        if (!j19_pt_bound(d->table,d->render->sources[i])) goto missing;
    if (d->exchange.pending.epoch && !j19_pt_bound(d->table,d->exchange.pending)) goto missing;
    int rc=j19_flow_start(&d->flow,jobs,n,d->ops->milliseconds(d),&post);
    if (rc==J19_FLOW_WAIT) return DDERR_WASSTILLDRAWING;
    if (rc!=J19_FLOW_OK) return DDERR_INVALIDPARAMS;
    d->writing=dst; d->reading=src;
    d->submitted+=n;
    if (!d->ops->post(d,&post)) {
        j19_flow_abort(&d->flow);
        d->lost=TRUE;
        return DDERR_SURFACELOST;
    }
    return DD_OK;
missing:
    d->lost=TRUE;
    return DDERR_SURFACELOST;
}
HRESULT j19_ready(j19_device *d, j19_surface *s, BOOL wait)
{
    if (!d || d->lost || !d->enabled) return DDERR_SURFACELOST;
    if (!d->writing || (s && d->writing!=s && d->reading!=s &&
        !(d->held&(1u<<(unsigned)(s-d->surfaces))))) return DD_OK;
    /* Each blocking sample must bound its own wait. Never spin in a DDI.
     * At most one post per retired job, at most one complete batch here. */
    for (unsigned i=0;i<J19_FLOW_LIMIT;i++) {
        j19_post post;
        j19_sample sample;
        int rc;
        if (d->flow.index>=d->flow.count || d->flow.count>J19_FLOW_LIMIT ||
            !d->ops->sample(d,d->flow.jobs[d->flow.index].engine,wait,&sample)) break;
        rc=j19_flow_advance(&d->flow,&sample,d->ops->milliseconds(d),&post);
        if (rc==J19_FLOW_OK) {
            if (!j19_d3d_retire(d)) return DDERR_SURFACELOST;
            d->writing=d->reading=NULL;
            return DD_OK;
        }
        if (rc!=J19_FLOW_WAIT) break;
        if (post.count && !d->ops->post(d,&post)) break;
        if (!wait) return DDERR_WASSTILLDRAWING;
        if (!post.count) break;
    }
    j19_flow_abort(&d->flow);
    d->lost=TRUE;
    return DDERR_SURFACELOST;
}

#define OFFSCREEN (DDSCAPS_OFFSCREENPLAIN|DDSCAPS_VIDEOMEMORY)
#define GPU3D (DDSCAPS_3DDEVICE|DDSCAPS_TEXTURE)
_Static_assert(J19_SURFACES<=32,"slot mask");
/* Called only on bounded dimensions and 64-byte-aligned pitches. */
static unsigned footprint(j19_device *d,unsigned pitch,unsigned height,unsigned caps)
{
    if (caps&DDSCAPS_ZBUFFER) return pitch*((height+31)&~31u);
    /* A render-capable adapter can sample an ordinary DD source during
     * stretch. Reserve the final even row and extra sampler cache line. */
    if (j19_stretch_available(d)) return pitch*((height+1)&~1u)+64;
    return pitch*height;
}
static BOOL valid_key(j19_device *d,const DDCOLORKEY *key)
{
    return key->dwColorSpaceLowValue==key->dwColorSpaceHighValue &&
        key->dwColorSpaceLowValue<=(d->bpp==2?0xffffu:0xffffffu);
}

static HRESULT describe(j19_device *d, const DDSURFACEDESC *desc, unsigned *pitch)
{
    DWORD required=DDSD_CAPS|DDSD_WIDTH|DDSD_HEIGHT, caps, allowed=OFFSCREEN|DDSCAPS_LOCALVIDMEM;
    if (!d) return DDERR_SURFACELOST;
    if (!desc || desc->dwSize!=sizeof *desc || (desc->dwFlags&required)!=required)
        return DDERR_INVALIDPARAMS;
    caps=desc->ddsCaps.dwCaps;
    if (caps&DDSCAPS_ZBUFFER) {
        if (!j19_d3d_available(d) || !(caps&DDSCAPS_VIDEOMEMORY) ||
            (caps&~(DDSCAPS_VIDEOMEMORY|DDSCAPS_LOCALVIDMEM|DDSCAPS_ZBUFFER)) ||
            (desc->dwFlags&~(required|DDSD_PIXELFORMAT|DDSD_PITCH))) return DDERR_UNSUPPORTED;
        if (!(desc->dwFlags&DDSD_PIXELFORMAT) || !z16_format(&desc->ddpfPixelFormat))
            return DDERR_INVALIDPIXELFORMAT;
        unsigned size=j19_z16_size(desc->dwWidth,desc->dwHeight);
        *pitch=j19_z16_pitch(desc->dwWidth);
        if (!size || ((desc->dwFlags&DDSD_PITCH) && desc->lPitch!=(LONG)*pitch))
            return DDERR_INVALIDPARAMS;
        return size>d->budget-d->used?DDERR_OUTOFVIDEOMEMORY:DD_OK;
    }
    if (j19_d3d_available(d)) allowed|=GPU3D;
    if (!(caps&DDSCAPS_VIDEOMEMORY) || (caps&~allowed) ||
        (!(caps&DDSCAPS_OFFSCREENPLAIN)==!(caps&DDSCAPS_TEXTURE)) ||
        (desc->dwFlags&~(required|DDSD_PIXELFORMAT|DDSD_PITCH|DDSD_CKSRCBLT)))
        return DDERR_UNSUPPORTED;
    if ((desc->dwFlags&DDSD_CKSRCBLT) &&
        ((caps&GPU3D) || !valid_key(d,&desc->ddckCKSrcBlt))) return DDERR_UNSUPPORTED;
    if ((desc->dwFlags&DDSD_PIXELFORMAT) && !j19_native_format(d,&desc->ddpfPixelFormat,0) &&
        !((caps&GPU3D) && j19_native_format(d,&desc->ddpfPixelFormat,1)))
        return DDERR_INVALIDPIXELFORMAT;
    if (!desc->dwWidth || !desc->dwHeight || desc->dwWidth>32704/d->bpp ||
        desc->dwHeight>32767 || ((caps&GPU3D) && desc->dwHeight>16384))
        return DDERR_INVALIDPARAMS;
    *pitch=(desc->dwWidth*d->bpp+63)&~63u;
    if ((desc->dwFlags&DDSD_PITCH) && desc->lPitch!=(LONG)*pitch) return DDERR_INVALIDPARAMS;
    if (footprint(d,*pitch,desc->dwHeight,caps)>d->budget-d->used)
        return DDERR_OUTOFVIDEOMEMORY;
    return DD_OK;
}

static DWORD APIENTRY can_create(DD_CANCREATESURFACEDATA *p)
{
    unsigned pitch;
    if (!p) return 0;
    if (p->bIsDifferentPixelFormat && (!p->lpDDSurfaceDesc ||
        !(p->lpDDSurfaceDesc->dwFlags&DDSD_PIXELFORMAT))) return HANDLED(p,DDERR_INVALIDPIXELFORMAT);
    return HANDLED(p,describe(active(p->lpDD),p->lpDDSurfaceDesc,&pitch));
}

/* DDraw internal aliases from the NT DDI and DX8+ ddrawi.h. Only explicit
 * write-only VB/IB allocations. E_FAIL asks the runtime for its own fallback
 * when command, implicit or system-memory buffers are requested. */
enum { BUF_EXEC=0x00800000u, BUF_VB=0x20, BUF_IB=0x04000000u,
       BUF_CMD=0x40, BUF_MAX=65536 };
#define BUFFER_CAPS (BUF_EXEC|DDSCAPS_WRITEONLY|DDSCAPS_VIDEOMEMORY)
static HRESULT buffer_desc(j19_device *d,const DDSURFACEDESC *desc)
{
    if (!d) return DDERR_SURFACELOST;
    if (!desc || desc->dwSize!=sizeof *desc || !(desc->dwFlags&DDSD_CAPS))
        return DDERR_INVALIDPARAMS;
    if (!j19_d3d_available(d) || !d->render->buffer ||
        (desc->ddsCaps.dwCaps & ~DDSCAPS_LOCALVIDMEM)!=BUFFER_CAPS ||
        (desc->dwFlags&~(DDSD_CAPS|DDSD_LINEARSIZE|DDSD_WIDTH|DDSD_HEIGHT))) return E_FAIL;
    if ((desc->dwFlags&DDSD_LINEARSIZE) &&
        (!desc->dwLinearSize || desc->dwLinearSize>BUF_MAX ||
         desc->dwLinearSize>d->budget-d->used)) return E_FAIL;
    return DD_OK;
}
static DWORD APIENTRY can_buffer(DD_CANCREATESURFACEDATA *p)
{
    if (!p) return 0;
    return HANDLED(p,buffer_desc(active(p->lpDD),p->lpDDSurfaceDesc));
}

static DWORD allocate_object(DD_CREATESURFACEDATA *p,BOOL buffer)
{
    j19_device *d;
    DD_SURFACE_LOCAL *l;
    DD_SURFACE_GLOBAL *g;
    DDSURFACEDESC *desc;
    unsigned i, pitch=0, owner, kind=0;
    HRESULT hr;
    j19_surface *s=NULL;
    j19_gtt_region mem;
    if (!p) return 0;
    d=active(p->lpDD);
    desc=p->lpDDSurfaceDesc;
    hr=buffer?buffer_desc(d,desc):describe(d,desc,&pitch);
    if (hr!=DD_OK) return HANDLED(p,hr);
    if (p->dwSCnt!=1 || !p->lplpSList || !(l=p->lplpSList[0]) || !(g=l->lpGbl) ||
        l->ddsCaps.dwCaps!=desc->ddsCaps.dwCaps || l->dwReserved1 || g->dwReserved1 ||
        !(owner=d->ops->process(d))) return HANDLED(p,DDERR_INVALIDPARAMS);
    if (buffer) {
        unsigned flags=l->lpSurfMore?l->lpSurfMore->capsEx[0]:0;
        if (flags==BUF_VB) kind=J19_VERTEX_BUFFER;
        else if (flags==BUF_IB || flags==(BUF_IB|BUF_VB)) kind=J19_INDEX_BUFFER;
        else return HANDLED(p,E_FAIL);
        if (!g->dwLinearSize || g->dwLinearSize>BUF_MAX || g->dwLinearSize>d->budget-d->used ||
            ((desc->dwFlags&DDSD_LINEARSIZE) && g->dwLinearSize!=desc->dwLinearSize))
            return HANDLED(p,E_FAIL);
    } else if (g->wWidth!=desc->dwWidth || g->wHeight!=desc->dwHeight)
        return HANDLED(p,DDERR_INVALIDPARAMS);
    for (i=0;i<J19_SURFACES;i++) {
        j19_surface *v=d->surfaces+i;
        if (v->local==l || v->global==g) return HANDLED(p,DDERR_SURFACEBUSY);
        if (!s && !v->serial) s=v;
    }
    if (!s || d->last_serial==UINT_MAX) return HANDLED(p,DDERR_OUTOFVIDEOMEMORY);
    if (!buffer) {
        hr=j19_ready(d,NULL,TRUE);
        if (hr!=DD_OK) return HANDLED(p,hr);
    }
    s->owner=owner;
    s->caps=l->ddsCaps.dwCaps;
    if (buffer) {
        s->buffer_kind=kind;
        s->bytes=g->dwLinearSize;
    } else {
        s->alpha=(desc->dwFlags&DDSD_PIXELFORMAT) && (desc->ddpfPixelFormat.dwFlags&DDPF_ALPHAPIXELS);
        s->image.width=desc->dwWidth;
        s->image.height=desc->dwHeight;
        s->image.pitch=pitch;
        s->image.format=(s->caps&DDSCAPS_ZBUFFER)?J19_D16_Y:fmt(d);
        if (desc->dwFlags&DDSD_CKSRCBLT) {
            s->source_key=desc->ddckCKSrcBlt.dwColorSpaceLowValue;
            s->key_valid=1;
        }
        s->bytes=footprint(d,pitch,desc->dwHeight,s->caps);
    }
    if (!d->ops->allocate(d,s)) {
        j19_zero(s,sizeof *s);
        return HANDLED(p,DDERR_OUTOFVIDEOMEMORY);
    }
    if (s->image.handle.slot==d->status.slot || j19_gtt_describe(d->arena,s->image.handle,&mem) ||
        (!buffer && !mem.writable) ||
        mem.requested_bytes<s->bytes || s->offset>UINT_MAX-s->bytes || (s->offset&63)) {
        if (!d->ops->release(d,s)) {
            s->backed=TRUE;
            d->lost=TRUE;
            return HANDLED(p,DDERR_SURFACELOST);
        }
        j19_zero(s,sizeof *s);
        return HANDLED(p,DDERR_OUTOFVIDEOMEMORY);
    }
    /* VB/IB data is captured by the CPU. Only the validated, expanded
     * vertices inside private command storage ever need GT visibility. */
    s->backed=TRUE;
    if (!buffer && j19_pt_install(d->table,s->image.handle)) {
        /* No runtime object was published. Preserve the private record
         * even when the failed write may already have reached the GT. */
        d->lost=TRUE;
        return HANDLED(p,DDERR_SURFACELOST);
    }
    /* Publish only after allocation, binding and validation have succeeded. */
    s->serial=++d->last_serial;
    s->dd=p->lpDD; s->local=l; s->global=g;
    d->used+=s->bytes;
    l->dwReserved1=g->dwReserved1=s->serial;
    g->dwBlockSizeX=s->bytes; g->dwBlockSizeY=1;
    g->fpVidMem=s->offset;
    if (buffer) return HANDLED(p,DD_OK);
    g->lPitch=desc->lPitch=(LONG)pitch;
    desc->dwFlags|=DDSD_PITCH;
    if (s->caps&DDSCAPS_ZBUFFER) g->ddpfSurface=desc->ddpfPixelFormat;
    else format(d,&g->ddpfSurface,s->alpha);
    return HANDLED(p,DD_OK);
}

static DWORD APIENTRY create(DD_CREATESURFACEDATA *p) { return allocate_object(p,FALSE); }
static DWORD APIENTRY create_buffer(DD_CREATESURFACEDATA *p) { return allocate_object(p,TRUE); }
static DWORD release_object(DD_DESTROYSURFACEDATA *p,BOOL buffer)
{
    j19_device *d;
    j19_surface *s;
    HRESULT hr;
    if (!p) return 0;
    d=active(p->lpDD);
    s=j19_lookup(d,p->lpDD,p->lpDDSurface);
    if (!s) return HANDLED(p,DDERR_SURFACELOST);
    if (!!s->buffer_kind!=buffer) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (s->locked || s->refs) return HANDLED(p,DDERR_SURFACEBUSY);
    hr=j19_ready(d,buffer?s:NULL,TRUE);
    if (hr!=DD_OK) return HANDLED(p,hr);
    if (!buffer && j19_pt_remove(d->table,s->image.handle)) {
        d->lost=TRUE;
        return HANDLED(p,DDERR_SURFACELOST);
    }
    if (!d->ops->release(d,s)) {
        d->lost=TRUE;
        return HANDLED(p,DDERR_SURFACELOST);
    }
    j19_d3d_forget(d,s);
    s->local->dwReserved1=s->global->dwReserved1=0;
    s->global->fpVidMem=0;
    d->used-=s->bytes;
    j19_zero(s,sizeof *s);
    return HANDLED(p,DD_OK);
}
static DWORD APIENTRY destroy(DD_DESTROYSURFACEDATA *p) { return release_object(p,FALSE); }
static DWORD APIENTRY destroy_buffer(DD_DESTROYSURFACEDATA *p) { return release_object(p,TRUE); }
static BOOL area(const j19_surface *s,const RECTL *r,j19_dd_rect *a)
{
    if (r->left<0 || r->top<0 || r->right<=r->left || r->bottom<=r->top ||
        (unsigned)r->right>s->image.width || (unsigned)r->bottom>s->image.height) return FALSE;
    a->left=r->left; a->top=r->top; a->right=r->right; a->bottom=r->bottom;
    return TRUE;
}
static DWORD lock_object(DD_LOCKDATA *p,BOOL buffer)
{
    j19_device *d;
    j19_surface *s;
    j19_dd_rect r;
    ULONG_PTR base;
    unsigned offset=0;
    HRESULT hr;
    if (!p) return 0;
    p->lpSurfData=NULL;
    d=active(p->lpDD);
    s=j19_lookup(d,p->lpDD,p->lpDDSurface);
    if (!s) return HANDLED(p,DDERR_SURFACELOST);
    if (s->locked) return HANDLED(p,DDERR_SURFACEBUSY);
    if (!!s->buffer_kind!=buffer) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (s->caps&DDSCAPS_ZBUFFER) return HANDLED(p,DDERR_UNSUPPORTED);
    if (buffer) {
        if (p->bHasRect || (p->dwFlags&~(DDLOCK_WAIT|DDLOCK_DONOTWAIT|DDLOCK_WRITEONLY|
            DDLOCK_NOOVERWRITE|DDLOCK_DISCARDCONTENTS)) ||
            ((p->dwFlags&DDLOCK_DISCARDCONTENTS) && (p->dwFlags&DDLOCK_NOOVERWRITE)) ||
            ((p->dwFlags&DDLOCK_WAIT) && (p->dwFlags&DDLOCK_DONOTWAIT)))
            return HANDLED(p,DDERR_UNSUPPORTED);
    } else if ((p->dwFlags&~(DDLOCK_WAIT|DDLOCK_DONOTWAIT|DDLOCK_READONLY|DDLOCK_WRITEONLY)) ||
        ((p->dwFlags&DDLOCK_READONLY) && (p->dwFlags&DDLOCK_WRITEONLY)) ||
        ((p->dwFlags&DDLOCK_WAIT) && (p->dwFlags&DDLOCK_DONOTWAIT)))
        return HANDLED(p,DDERR_UNSUPPORTED);
    if (p->bHasRect) {
        if (!area(s,&p->rArea,&r)) return HANDLED(p,DDERR_INVALIDRECT);
        offset=r.top*s->image.pitch+r.left*d->bpp;
    }
    hr=j19_ready(d,s,(p->dwFlags&DDLOCK_WAIT)!=0);
    if (hr!=DD_OK) return HANDLED(p,hr);
    base=d->ops->map(d,s,p->fpProcess,p->dwFlags,p->bHasRect?&r:NULL);
    if (!base) return HANDLED(p,d->lost?DDERR_SURFACELOST:DDERR_INVALIDPARAMS);
    /* Enforce the conservative 2 GiB user split even on /3GB systems. */
    if (base<0x10000u || base>0x80000000u-s->bytes) {
        if (!d->ops->unmap(d,s)) {
            s->locked=TRUE;
            d->lost=TRUE;
            return HANDLED(p,DDERR_SURFACELOST);
        }
        return HANDLED(p,DDERR_INVALIDPARAMS);
    }
    s->locked=TRUE;
    p->lpSurfData=(PVOID)(base+offset);
    return HANDLED(p,DD_OK);
}
static DWORD APIENTRY lock(DD_LOCKDATA *p) { return lock_object(p,FALSE); }
static DWORD APIENTRY lock_buffer(DD_LOCKDATA *p) { return lock_object(p,TRUE); }
static DWORD unlock_object(DD_UNLOCKDATA *p,BOOL buffer)
{
    j19_device *d;
    j19_surface *s;
    if (!p) return 0;
    d=active(p->lpDD);
    s=j19_lookup(d,p->lpDD,p->lpDDSurface);
    if (!s) return HANDLED(p,DDERR_SURFACELOST);
    if (!!s->buffer_kind!=buffer) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (!s->locked) return HANDLED(p,DDERR_NOTLOCKED);
    if (!d->ops->unmap(d,s)) {
        d->lost=TRUE;
        return HANDLED(p,DDERR_SURFACELOST);
    }
    s->locked=FALSE;
    return HANDLED(p,DD_OK);
}

static DWORD APIENTRY unlock(DD_UNLOCKDATA *p) { return unlock_object(p,FALSE); }
static DWORD APIENTRY unlock_buffer(DD_UNLOCKDATA *p) { return unlock_object(p,TRUE); }
static DD_D3DBUFCALLBACKS buffers={
    sizeof buffers,0x1f,can_buffer,create_buffer,destroy_buffer,lock_buffer,unlock_buffer
};

static DWORD APIENTRY set_key(DD_SETCOLORKEYDATA *p)
{
    if (!p) return 0;
    j19_device *d=active(p->lpDD);
    j19_surface *s=j19_lookup(d,p->lpDD,p->lpDDSurface);
    if (!s) return HANDLED(p,DDERR_SURFACELOST);
    if (s->buffer_kind) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (s->locked) return HANDLED(p,DDERR_SURFACEBUSY);
    /* Only single-color RGB source keys. The high member is unused for
     * DDCKEY_SRCBLT without DDCKEY_COLORSPACE. Snapshot at Blt time. */
    if ((s->caps&(GPU3D|DDSCAPS_ZBUFFER)) || p->dwFlags!=DDCKEY_SRCBLT ||
        p->ckNew.dwColorSpaceLowValue>(d->bpp==2?0xffffu:0xffffffu))
        return HANDLED(p,DDERR_UNSUPPORTED);
    s->source_key=p->ckNew.dwColorSpaceLowValue;
    s->key_valid=1;
    return HANDLED(p,DD_OK);
}

static DWORD APIENTRY blt(DD_BLTDATA *p)
{
    j19_device *d;
    j19_surface *dst, *src=NULL;
    j19_dd_rect to, from;
    unsigned color=0, flags,op=J19_DD_FILL,stretch=0;
    j19_job job;
    HRESULT hr;
    if (!p) return 0;
    d=active(p->lpDD);
    if (d && p->lpDDDestSurface && p->lpDDSrcSurface &&
        ((p->lpDDDestSurface->ddsCaps.dwCaps|p->lpDDSrcSurface->ddsCaps.dwCaps)&DDSCAPS_SYSTEMMEMORY))
        return HANDLED(p,j19_system_blt(d,p));
    dst=j19_lookup(d,p->lpDD,p->lpDDDestSurface);
    if (!dst) return HANDLED(p,DDERR_SURFACELOST);
    if (dst->buffer_kind) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (dst->caps&DDSCAPS_ZBUFFER) return HANDLED(p,DDERR_UNSUPPORTED);
    if (p->IsClipped || (p->dwFlags&DDBLT_WAIT && p->dwFlags&DDBLT_DONOTWAIT) ||
        p->bltFX.dwSize!=sizeof p->bltFX) return HANDLED(p,DDERR_UNSUPPORTED);
    /* NT5 sends the individual subrects. IsClipped is always FALSE.
     * DDROPS is reserved. ASYNC must fail promptly if the FIFO is busy. */
    flags=p->dwFlags&~(DDBLT_WAIT|DDBLT_DONOTWAIT|DDBLT_ASYNC|DDBLT_DDROPS);
    if (!area(dst,&p->rDest,&to)) return HANDLED(p,DDERR_INVALIDRECT);
    if (flags==DDBLT_COLORFILL && !p->lpDDSrcSurface) {
        color=p->bltFX.dwFillColor;
    } else if ((flags&~(DDBLT_KEYSRC|DDBLT_KEYSRCOVERRIDE))==DDBLT_ROP &&
               p->bltFX.dwROP==SRCCOPY && p->lpDDSrcSurface) {
        src=j19_lookup(d,p->lpDD,p->lpDDSrcSurface);
        if (!src) return HANDLED(p,DDERR_SURFACELOST);
        if (src->buffer_kind) return HANDLED(p,DDERR_INVALIDOBJECT);
        if (src->caps&DDSCAPS_ZBUFFER) return HANDLED(p,DDERR_UNSUPPORTED);
        if (src->alpha!=dst->alpha) return HANDLED(p,DDERR_INVALIDPIXELFORMAT);
        op=J19_DD_COPY;
        if (flags!=DDBLT_ROP) {
            if ((src->caps|dst->caps)&GPU3D) return HANDLED(p,DDERR_UNSUPPORTED);
            if (flags==(DDBLT_ROP|DDBLT_KEYSRC)) {
                if (!src->key_valid) return HANDLED(p,DDERR_COLORKEYNOTSET);
                color=src->source_key;
            } else if (flags==(DDBLT_ROP|DDBLT_KEYSRCOVERRIDE) &&
                       valid_key(d,&p->bltFX.ddckSrcColorkey)) {
                color=p->bltFX.ddckSrcColorkey.dwColorSpaceLowValue;
            } else return HANDLED(p,DDERR_UNSUPPORTED);
            op=J19_DD_KEY;
        }
        if (!area(src,&p->rSrc,&from)) return HANDLED(p,DDERR_INVALIDRECT);
        stretch=from.right-from.left!=to.right-to.left || from.bottom-from.top!=to.bottom-to.top;
        if (stretch && (op!=J19_DD_COPY || src==dst || !j19_stretch_available(d)))
            return HANDLED(p,DDERR_UNSUPPORTED);
    } else return HANDLED(p,DDERR_UNSUPPORTED);
    if (dst->locked || (src && src->locked)) return HANDLED(p,DDERR_SURFACEBUSY);
    hr=j19_ready(d,NULL,(p->dwFlags&(DDBLT_ASYNC|DDBLT_WAIT))==DDBLT_WAIT);
    if (hr!=DD_OK) return HANDLED(p,hr);
    if (d->submitted==UINT_MAX) return HANDLED(p,DDERR_OUTOFMEMORY);
    if (stretch) return HANDLED(p,j19_d3d_stretch(d,dst,&to,src,&from));
    if (!j19_engine_blt_op(d->arena,op,&dst->image,&to,src?&src->image:NULL,src?&from:NULL,
                        color,d->status,d->submitted+1,&job)) return HANDLED(p,DDERR_INVALIDPARAMS);
    hr=d->ops->blt(d,dst,src,&job);
    if (hr==DD_OK) {
        const j19_job *single=&job;
        hr=j19_dispatch(d,dst,src,&single,1);
    }
    else if (hr==DDERR_SURFACELOST) d->lost=TRUE;
    return HANDLED(p,hr);
}

static DWORD APIENTRY status(DD_GETBLTSTATUSDATA *p)
{
    j19_device *d;
    j19_surface *s;
    if (!p) return 0;
    d=active(p->lpDD);
    s=j19_lookup(d,p->lpDD,p->lpDDSurface);
    if (!s) return HANDLED(p,DDERR_SURFACELOST);
    if (s->buffer_kind) return HANDLED(p,DDERR_INVALIDOBJECT);
    if (p->dwFlags==DDGBS_CANBLT) {
        if (s->locked) return HANDLED(p,DDERR_SURFACEBUSY);
        return HANDLED(p,j19_ready(d,NULL,FALSE));
    }
    if (p->dwFlags!=DDGBS_ISBLTDONE) return HANDLED(p,DDERR_INVALIDPARAMS);
    return HANDLED(p,j19_ready(d,s,FALSE));
}

BOOL APIENTRY DrvGetDirectDrawInfo(DHPDEV p,DD_HALINFO *h,DWORD *heaps,
                                   VIDEOMEMORY *list,DWORD *codes,DWORD *fourcc)
{
    j19_device *d=j19_from_pdev(p);
    (void)list; (void)fourcc;
    if (!d || d->lost || !h || !heaps || !codes) return FALSE;
    *heaps=*codes=0; /* private, driver-managed allocations only */
    j19_zero(h,sizeof *h);
    h->dwSize=sizeof *h;
    h->vmiData.dwDisplayWidth=d->width;
    h->vmiData.dwDisplayHeight=d->height;
    h->vmiData.lDisplayPitch=(LONG)d->pitch;
    h->vmiData.dwOffscreenAlign=64;
    format(d,&h->vmiData.ddpfDisplay,0);
    h->ddCaps.dwSize=sizeof h->ddCaps;
    h->ddCaps.dwCaps=DDCAPS_BLT|DDCAPS_BLTCOLORFILL|DDCAPS_COLORKEY;
    h->ddCaps.dwCKeyCaps=DDCKEYCAPS_SRCBLT;
    h->ddCaps.ddsCaps.dwCaps=OFFSCREEN|DDSCAPS_LOCALVIDMEM;
    h->ddCaps.dwVidMemTotal=d->budget;
    h->ddCaps.dwVidMemFree=d->budget-d->used;
    h->ddCaps.dwRops[0xcc/32]=1u<<(0xcc%32);
    if (j19_d3d_available(d)) {
        h->vmiData.dwTextureAlign=64;
        j19_d3d_info(h);
        if (d->render->buffer) h->lpD3DBufCallbacks=&buffers;
    }
    return TRUE;
}

BOOL APIENTRY DrvEnableDirectDraw(DHPDEV p,DD_CALLBACKS *dd,
                                  DD_SURFACECALLBACKS *s,DD_PALETTECALLBACKS *pal)
{
    j19_device *d=j19_from_pdev(p);
    if (!d || d->lost || d->enabled || d->retiring || !dd || !s || !pal) return FALSE;
    if (d->render && !j19_d3d_attach(d)) return FALSE;
    j19_zero(dd,sizeof *dd); j19_zero(s,sizeof *s); j19_zero(pal,sizeof *pal);
    dd->dwSize=sizeof *dd; dd->dwFlags=0x22;
    dd->CanCreateSurface=can_create; dd->CreateSurface=create;
    s->dwSize=sizeof *s; s->dwFlags=0x179;
    s->DestroySurface=destroy; s->Lock=lock; s->Unlock=unlock;
    s->Blt=blt; s->SetColorKey=set_key; s->GetBltStatus=status;
    pal->dwSize=sizeof *pal;
    d->enabled=TRUE;
    return TRUE;
}

/* Teardown must be reachable even after the active grant is revoked. The
 * link, owner and ops outlive every outstanding mapping and stop retry. */
BOOL j19_shutdown(DHPDEV p)
{
    j19_device *d=p?((j19_link *)p)->device:NULL;
    unsigned i;
    if (!d || (!d->enabled && !d->retiring)) return TRUE;
    if (d->enabled) {
        if (!j19_from_pdev(p)) d->lost=TRUE;
        d->enabled=FALSE;
        d->retiring=TRUE;
        j19_d3d_detach(d);
    }
    if (!d->ops || !d->ops->quiesce || !d->ops->quiesce(d) ||
        !d->arena || d->arena->epoch!=d->flow.epoch || !d->table ||
        d->table->arena!=d->arena ||
        !d->ops->unmap || !d->ops->release) {
        /* Leave all pins with the owner and allow another stop attempt.
         * Never release an old grant through a different arena epoch. */
        d->lost=TRUE;
        return FALSE;
    }
    /* An abort with a possibly outstanding tail needs a fresh hardware
     * epoch even after confirmed quiescence. Never reuse these receipts. */
    if (d->flow.count) d->lost=TRUE;
    for (i=0;i<J19_SURFACES;i++) {
        j19_surface *s=d->surfaces+i;
        if (s->backed && s->locked) {
            if (!d->ops->unmap(d,s)) { d->lost=TRUE; return FALSE; }
            s->locked=FALSE;
        }
    }
    if (d->lost && d->table->state!=J19_PT_CLOSED && j19_pt_drain(d->table)) return FALSE;
    if (!j19_d3d_retire(d) || !j19_system_retire(d)) return FALSE;
    d->writing=d->reading=NULL;
    for (i=0;i<J19_SURFACES;i++) {
        j19_surface *s=d->surfaces+i;
        if (!s->backed) continue;
        /* Never follow old runtime-owned DD object pointers during teardown. */
        if (!s->buffer_kind && d->table->state!=J19_PT_CLOSED &&
            j19_pt_remove(d->table,s->image.handle)) {
            d->lost=TRUE;
            return FALSE;
        }
        if (!d->ops->release(d,s)) { d->lost=TRUE; return FALSE; }
        j19_zero(s,sizeof *s);
    }
    d->used=0;
    d->retiring=FALSE;
    return TRUE;
}

VOID APIENTRY DrvDisableDirectDraw(DHPDEV p)
{
    (void)j19_shutdown(p);
}

/* Synchronous offscreen system-memory copies. No runtime address is ever
 * accessed directly here or published to the device. No callback retains
 * a destination pointer after DdBlt returns, even on an uncertain post. */
#include "j19_hal.h"
typedef unsigned U;
typedef j19_device D;

HRESULT j19_system_info(D *d,DD_SURFACE_LOCAL *l,DD_DIRECTDRAW_LOCAL *client,
                        U id,j19_system *out)
{
    DD_SURFACE_GLOBAL *g=l->lpGbl;
    const DD_SURFACE_MORE *more=l->lpSurfMore;
    U pid=d->ops->process(d),caps=l->ddsCaps.dwCaps;
    if (!g || !pid) return DDERR_INVALIDOBJECT;
    if ((caps!=(DDSCAPS_SYSTEMMEMORY|DDSCAPS_TEXTURE) &&
         caps!=(DDSCAPS_SYSTEMMEMORY|DDSCAPS_OFFSCREENPLAIN)) ||
        (more && (more->dwMipMapCount>1 || more->capsEx[0] ||
                  more->capsEx[1] || more->capsEx[2]))) return DDERR_UNSUPPORTED;
    U alpha=!!(g->ddpfSurface.dwFlags&DDPF_ALPHAPIXELS),bpp=d->bpp;
    if ((bpp!=4 && alpha) || !j19_native_format(d,&g->ddpfSurface,alpha))
        return DDERR_INVALIDPIXELFORMAT;
    U w=g->wWidth,h=g->wHeight,pitch=(U)g->lPitch;
    if (!w || !h || w>32704/bpp || h>16384 || pitch<bpp*w ||
        pitch>65536 || (pitch&3) || g->fpVidMem<65536 ||
        g->fpVidMem>0x80000000u-((h-1)*pitch+w*bpp)) return DDERR_INVALIDPARAMS;
    for (U i=0;i<J19_SURFACES;i++) {
        const j19_surface *s=d->surfaces+i;
        if (s->local==l || s->global==g) return DDERR_INVALIDOBJECT;
    }
    *out=(j19_system){client,id,pid,caps,w,h,pitch,alpha,(ULONG_PTR)l,(ULONG_PTR)g,g->fpVidMem};
    return DD_OK;
}

BOOL j19_system_retire(D *d)
{
    j19_exchange *x=&d->exchange;
    if (!x->pending.epoch) return TRUE;
    if ((d->table->state!=J19_PT_CLOSED && j19_pt_remove(d->table,x->pending)) ||
        !x->release(d,x->pending,x->download)) {
        d->lost=TRUE;
        return FALSE;
    }
    x->pending=(j19_gtt_handle){0};
    x->download=FALSE;
    return TRUE;
}
static BOOL valid(const RECTL *r,U width,U height)
{
    return r->left>=0 && r->top>=0 && r->right>r->left && r->bottom>r->top &&
        (U)r->right<=width && (U)r->bottom<=height;
}
/* Only the real video surface lives in d->surfaces. Track it as the busy
 * surface in either direction. The independent temporary is released after
 * the bounded wait, or retained for teardown on any ambiguous DMA state. */
HRESULT j19_system_blt(D *d,const DD_BLTDATA *p)
{
    j19_exchange *x=&d->exchange;
    BOOL down=!!(p->lpDDDestSurface->ddsCaps.dwCaps&DDSCAPS_SYSTEMMEMORY);
    DD_SURFACE_LOCAL *sys=down?p->lpDDDestSurface:p->lpDDSrcSurface;
    DD_SURFACE_LOCAL *local=down?p->lpDDSrcSurface:p->lpDDDestSurface;
    if ((local->ddsCaps.dwCaps&DDSCAPS_SYSTEMMEMORY) ||
        (p->dwFlags&~DDBLT_DDROPS)!=(DDBLT_ROP|DDBLT_WAIT) || p->IsClipped ||
        p->bltFX.dwSize!=sizeof p->bltFX || p->bltFX.dwROP!=SRCCOPY || !x->release ||
        (down?(!x->readback || !x->deliver):!x->upload)) return DDERR_UNSUPPORTED;
    j19_surface *v=j19_lookup(d,p->lpDD,local);
    if (!v) return DDERR_SURFACELOST;
    if (v->buffer_kind || (v->caps&DDSCAPS_ZBUFFER)) return DDERR_INVALIDOBJECT;
    if (v->locked) return DDERR_SURFACEBUSY;
    j19_system s;
    HRESULT hr=j19_system_info(d,sys,NULL,0,&s);
    if (hr!=DD_OK) return hr;
    if (v->alpha!=s.alpha) return DDERR_INVALIDPIXELFORMAT;
    const RECTL *a=down?&p->rDest:&p->rSrc,*b=down?&p->rSrc:&p->rDest;
    if (!valid(a,s.width,s.height) || !valid(b,v->image.width,v->image.height))
        return DDERR_INVALIDRECT;
    U w=a->right-a->left,h=a->bottom-a->top,pitch=(w*d->bpp+63)&~63u;
    if (w!=(U)(b->right-b->left) || h!=(U)(b->bottom-b->top)) return DDERR_UNSUPPORTED;
    if (pitch*h>d->budget) return DDERR_OUTOFVIDEOMEMORY;
    if (d->submitted==UINT_MAX) return DDERR_OUTOFMEMORY;
    if (x->pending.epoch) return DDERR_WASSTILLDRAWING;
    hr=j19_ready(d,NULL,TRUE);
    if (hr!=DD_OK) return hr;
    j19_dp2_rect rect={a->left,a->top,a->right,a->bottom};
    j19_dd_rect video={b->left,b->top,b->right,b->bottom},tmp={0,0,w,h};
    j19_dd_surface t={{0},w,h,pitch,v->image.format};
    if (down) {
        if (!x->readback(d,pitch*h,&t.handle)) hr=DDERR_OUTOFVIDEOMEMORY;
    } else hr=x->upload(d,&s,&rect,&t);
    if (hr!=DD_OK && !t.handle.epoch && hr!=DDERR_SURFACELOST) return hr;
    x->pending=t.handle;
    x->download=down;
    if (hr!=DD_OK || !t.handle.epoch || j19_pt_install(d->table,t.handle)) goto lost;
    j19_job job;
    if (!j19_engine_blt(d->arena,down?&t:&v->image,down?&tmp:&video,
                        down?&v->image:&t,down?&video:&tmp,0,d->status,d->submitted+1,&job))
        hr=DDERR_INVALIDPARAMS;
    else {
        const j19_job *one=&job;
        hr=j19_dispatch(d,v,NULL,&one,1);
        if (hr==DD_OK) hr=j19_ready(d,NULL,TRUE);
        if (hr==DD_OK && down) hr=x->deliver(d,&s,&rect,&t);
    }
    if (d->lost || hr==DDERR_SURFACELOST) goto lost;
    return j19_system_retire(d)?hr:DDERR_SURFACELOST;
lost:
    d->lost=TRUE;
    return DDERR_SURFACELOST;
}

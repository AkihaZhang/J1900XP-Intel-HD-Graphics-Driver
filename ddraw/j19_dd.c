#include "j19_dd.h"

static int resolve(const j19_gtt_arena *a, const j19_dd_surface *s,
                   const j19_dd_rect *r, unsigned write, j19_blt_surface *fb)
{
    j19_gtt_region g;
    if (!s || !r || j19_gtt_describe(a,s->handle,&g) || (write && !g.writable) ||
        r->left>=r->right || r->top>=r->bottom || r->right>s->width || r->bottom>s->height ||
        !s->pitch || s->height>g.requested_bytes/s->pitch) return 0;
    fb->gpu_base=g.gpu_base; fb->mapped_bytes=g.mapped_bytes; fb->gtt_bytes=g.gtt_bytes;
    fb->width=s->width; fb->height=s->height; fb->pitch_bytes=s->pitch; fb->format=s->format;
    return 1;
}

unsigned j19_dd_encode(const j19_gtt_arena *a,unsigned op,
                       const j19_dd_surface *dst,const j19_dd_rect *to,
                       const j19_dd_surface *src,const j19_dd_rect *from,
                       unsigned color,unsigned *out,unsigned count)
{
    j19_blt_surface d,s;
    j19_blt_rect r;
    if (!a || !resolve(a,dst,to,1,&d)) return 0;
    r.x=to->left; r.y=to->top; r.width=to->right-r.x; r.height=to->bottom-r.y;
    if (op==J19_DD_FILL && !src && !from)
        return j19_blt_fill(&d,r,color,out,count);
    if ((op!=J19_DD_KEY && (op!=J19_DD_COPY || color)) || !resolve(a,src,from,0,&s) ||
        from->right-from->left!=r.width || from->bottom-from->top!=r.height) return 0;
    if (s.gpu_base==d.gpu_base) {
        if (d.width!=s.width || d.height!=s.height || d.pitch_bytes!=s.pitch_bytes ||
            d.format!=s.format) return 0;
        if (op==J19_DD_KEY) return j19_blt_key(&d,r,&d,from->left,from->top,color,out,count);
        return j19_blt_copy(&d,r,from->left,from->top,out,count);
    }
    if (op==J19_DD_KEY) return j19_blt_key(&d,r,&s,from->left,from->top,color,out,count);
    return j19_blt_transfer(&d,r,&s,from->left,from->top,out,count);
}

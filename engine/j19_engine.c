#include "j19_engine.h"
typedef unsigned U;
enum {
    PC=0x7a000003, CS_STALL=1u<<20, SCOREBOARD=1u<<1,
    Z_STALL=1u<<13, Z_FLUSH=1u, WRITE_QW=1u<<14, GLOBAL=1u<<24, TLB=1u<<18,
    FLUSH=(1u<<12)|(1u<<7)|(1u<<5)|Z_FLUSH,
    INVALIDATE=(1u<<11)|(1u<<10)|(1u<<4)|(1u<<3)|(1u<<2)
};
static void zero(U *p,U n) { for (U i=0;i<n;i++) p[i]=0; }
static void copy(U *p,const U *v,U n) { for (U i=0;i<n;i++) p[i]=v[i]; }
static U *packet(U *p,U header,U value)
{
    U n=(header&255)+2;
    p[0]=header;
    p[1]=value;
    return p+n;
}
static int grants(const j19_gtt_arena *a,const j19_dd_surface *rt,
                  j19_gtt_handle status,j19_gtt_region *g)
{
    if (!a || !rt || status.slot==rt->handle.slot ||
        j19_gtt_describe(a,status,g) || !g->writable ||
        g->requested_bytes<4096 || !g->gpu_base) return 0;
    return 1;
}

int j19_engine_blt(const j19_gtt_arena *a,const j19_dd_surface *dst,const j19_dd_rect *to,
                   const j19_dd_surface *src,const j19_dd_rect *from,U color,
                   j19_gtt_handle status,U seq,j19_job *job)
{
    return j19_engine_blt_op(a,src?J19_DD_COPY:J19_DD_FILL,dst,to,src,from,color,status,seq,job);
}
int j19_engine_blt_op(const j19_gtt_arena *a,U op,const j19_dd_surface *dst,const j19_dd_rect *to,
                      const j19_dd_surface *src,const j19_dd_rect *from,U color,
                      j19_gtt_handle status,U seq,j19_job *job)
{
    j19_gtt_region g;
    U cmd[J19_BLT_KEY_DWORDS],n;
    _Static_assert(J19_BLT_KEY_DWORDS+4<=J19_INLINE,"BLT and flush capacity");
    if (!seq || !job || !grants(a,dst,status,&g) || (src && src->handle.slot==status.slot))
        return 0;
    n=j19_dd_encode(a,op,dst,to,src,from,color,cmd,J19_BLT_KEY_DWORDS);
    if (!n) return 0;
    job->engine=J19_BCS; job->address=g.gpu_base+64;
    job->serial=seq; job->epoch=a->epoch; job->length=n+4;
    copy(job->ring,cmd,n);
    /* Dedicated cache line. MI_FLUSH_DW QWord store, GGTT, address bit 5 clear. */
    job->ring[n]=0x13004002; job->ring[n+1]=job->address|4;
    job->ring[n+2]=seq; job->ring[n+3]=a->epoch;
    zero(job->ring+n+4,J19_INLINE-n-4);
    return 1;
}

/* Only compile-time, known command lengths enter packet(). Leave margin for
 * the final flush and MI_BATCH_BUFFER_END. No client-supplied DWORD stream. */
enum { PREFIX=10+1+10+5+6+10+5+8+28+18+27+15+16,
       BODY=J19_PIPE_WORDS-6, SUFFIX=5+1 };
_Static_assert(PREFIX+BODY+SUFFIX<=J19_BATCH_WORDS,"batch capacity");
static U compose(U *dw,const j19_pipe_fragment *pipe,const j19_job *job)
{
    U *p=dw,base=pipe->base,limit=base+4096,body=pipe->count-6;
    const U *v=pipe->dw;
    zero(p,J19_BATCH_WORDS);
    /* Write flush must complete BEFORE read invalidation, which happens
     * at parse time. The stall also precedes state-cache invalidation. */
    p=packet(p,PC,CS_STALL|FLUSH);
    p=packet(p,PC,CS_STALL|SCOREBOARD|INVALIDATE);
    *p++=0x69040000; /* PIPELINE_SELECT 3D */
    p[0]=0x61010008; /* STATE_BASE_ADDRESS */
    /* MOCS=1 on VLV: L3 allocation, CPU snooping follows the GTT.
     * Program even the unused bases so no previous workload leaks state. */
    p[1]=base|0x111; /* general plus stateless data port policy */
    p[2]=p[3]=p[4]=p[5]=base|0x101;
    p[6]=p[7]=p[8]=p[9]=limit|1; /* exclusive bounds */
    p+=10;
    p=packet(p,PC,CS_STALL|Z_FLUSH);
    copy(p,v,6); p+=6; /* DX9 pixel origin, one sample */
    /* First 8 KiB reserved for push constants, only VS uses them.
     * 64 entries of 128 B from 8..16 KiB, no tessellation or GS. */
    for (U i=0;i<5;i++) p=packet(p,0x79120000+(i<<16),i?0:8);
    /* VLV 2b p.116 explicitly requests a stall after the PS allocation.
     * Include it even with a zero PS allocation, before any URB changes. */
    p=packet(p,PC,CS_STALL|SCOREBOARD);
    p=packet(p,0x78300000,0x02010040);
    for (U i=1;i<4;i++) p=packet(p,0x78300000+(i<<16),2u<<25);
    /* Reissue constant state for disabled stages and PS. */
    p[3]=1; p=packet(p,0x78190005,0);
    p[3]=1; p=packet(p,0x781a0005,0);
    p[3]=1; p=packet(p,0x78160005,0);
    p[3]=1; p=packet(p,0x78170005,0);
    /* Binding tables and samplers after a base change. PS BT in v[6]. */
    for (U i=0;i<4;i++) p=packet(p,0x78260000+(i<<16),0);
    for (U i=0;i<4;i++) p=packet(p,0x782b0000+(i<<16),0);
    p=packet(p,0x782f0000,pipe->count==J19_PIPE_WORDS ? J19_SAMPLER : 0);
    p=packet(p,0x781b0005,0); /* HS */
    p=packet(p,0x781c0002,0); /* TE */
    p=packet(p,0x781d0004,0); /* DS */
    p=packet(p,0x78110005,0); /* GS */
    p=packet(p,0x781e0001,0); /* STREAMOUT */
    /* Separate stalls around depth flush, never combine these two bits. */
    p=packet(p,PC,CS_STALL|Z_STALL);
    p=packet(p,PC,CS_STALL|Z_FLUSH);
    p=packet(p,PC,CS_STALL|Z_STALL);
    p[2]=pipe->zbuffer[1]; p[3]=pipe->zbuffer[2]; p[4]=1;
    p=packet(p,0x78050005,pipe->zbuffer[0]); /* NULL D32 or Tile-Y D16 */
    p=packet(p,0x78060001,1u<<25);
    p=packet(p,0x78070001,1u<<25);
    p=packet(p,0x78040001,0);
    copy(p,v+6,body); p+=body;
    p[2]=job->address; p[3]=job->serial; p[4]=job->epoch;
    /* VLV 7 p.24 option 2: a render target may become a texture in the
     * next batch. Order writeback and the fence before subsequent reads. */
    p=packet(p,PC,CS_STALL|GLOBAL|FLUSH|WRITE_QW|TLB);
    *p++=0x05000000;
    return (U)(p-dw);
}
static U edge(U n)
{
    return n?j19_half(2*n-1):0xbf000000u;
}
/* Exact binary32 of n/d rounded to nearest, ties to even. Both inputs are
 * <=4096, 0<=n<=d and d>0. No FP state or 64-bit runtime helper on XP. */
static U coordinate(U n,U d)
{
    if (!n) return 0;
    U exponent=127, fraction=0;
    while (n<d) { n*=2; --exponent; }
    n-=d;
    for (U i=0;i<23;i++) {
        n*=2; fraction*=2;
        if (n>=d) { n-=d; ++fraction; }
    }
    return (exponent<<23)+fraction+(2*n>d || (2*n==d && (fraction&1)));
}
static int bounded(const j19_dd_surface *s,const j19_dd_rect *r)
{
    return s && r && (s->format==J19_BLT_LINEAR_XRGB8888 || s->format==J19_BLT_LINEAR_RGB565) &&
           s->width<=4096 && s->height<=4096 && r->left<r->right &&
           r->top<r->bottom && r->right<=s->width && r->bottom<=s->height;
}
int j19_engine_stretch(j19_dp2_group *group,const j19_dd_surface *dst,
                       const j19_dd_rect *to,const j19_dd_surface *src,
                       const j19_dd_rect *from,U linear)
{
    if (!group || !bounded(dst,to) || !bounded(src,from) ||
        dst->handle.slot==src->handle.slot || dst->format!=src->format ||
        linear>1 || (linear && src->format==J19_BLT_LINEAR_RGB565) ||
        to->right-to->left>16*(from->right-from->left) ||
        to->bottom-to->top>16*(from->bottom-from->top)) return 0;
    /* A linear sample near an interior edge could include a texel outside
     * the source rectangle. Our clamp applies to the whole level. */
    if (linear && (from->left || from->top || from->right!=src->width ||
                   from->bottom!=src->height)) return 0;
    j19_dp2_event *e=&group->first;
    j19_dp2_draw *d=&e->data.draw;
    unsigned char *bytes=(unsigned char *)e;
    for (U i=0;i<sizeof *e;i++) bytes[i]=0;
    e->kind=J19_DP2_DRAW;
    group->triangles=2;
    d->viewport=(j19_dp2_rect){to->left,to->top,to->right,to->bottom};
    d->triangle.fvf=J19_XYZRHW_DIFFUSE_TEX1;
    d->triangle.state=(j19_dp2_state){J19_HAS_ZENABLE|J19_HAS_CULLMODE,0,1,0};
    /* Private stage selector. The source is supplied separately as a
     * checked image. No fabricated runtime handle is ever looked up. */
    d->texture=(j19_dp2_texture){1,4,2,0,2,2,0,3,3,1+linear,1+linear};
    U s[2]={coordinate(from->left,src->width),coordinate(from->right,src->width)};
    U t[2]={coordinate(from->top,src->height),coordinate(from->bottom,src->height)};
    for (U i=0;i<6;i++) {
        U right=i==1 || i>=4, bottom=i==2 || i==3 || i==5;
        j19_dp2_vertex *v=i<3?d->triangle.v+i:group->more[0].v+(i-3);
        U *uv=i<3?d->uv[i]:group->more[0].uv[i-3];
        *v=(j19_dp2_vertex){edge(right?to->right:to->left),
            edge(bottom?to->bottom:to->top),0,0x3f800000,0xffffffff};
        uv[0]=s[right]; uv[1]=t[bottom];
    }
    return 1;
}
int j19_engine_depth_clear(j19_dp2_group *group)
{
    /* Depth-only and combined clears use two screen triangles. This
     * avoids a BLT tiling-mode change, HiZ and a CPU depth mapping. */
    if (!group || group->first.kind!=J19_DP2_CLEAR || group->triangles) return 0;
    j19_dp2_event *e=&group->first;
    j19_dp2_clear clear=e->data.clear;
    j19_dp2_rect r=clear.rect;
    if ((clear.planes!=2 && clear.planes!=3) || clear.depth>0x3f800000 ||
        r.left>=r.right || r.top>=r.bottom || r.right>J19_Z_MAX || r.bottom>J19_Z_MAX)
        return 0;
    j19_dp2_draw *d=&e->data.draw;
    unsigned char *bytes=(unsigned char *)d;
    for (U i=0;i<sizeof *d;i++) bytes[i]=0;
    e->kind=J19_DP2_DRAW;
    group->triangles=2;
    d->viewport=r;
    d->triangle.fvf=J19_XYZRHW_DIFFUSE;
    d->triangle.command_offset=e->command_offset;
    d->triangle.state=(j19_dp2_state){31,1,1,0}; /* Z, no culling or lighting */
    d->extra.known=J19_HAS_ZWRITEENABLE|J19_HAS_ZFUNC|J19_HAS_COLORWRITEENABLE;
    d->extra.zfunc=8; d->extra.zwriteenable=1;
    d->extra.colorwriteenable=(clear.planes&1)?15:0;
    for (U i=0;i<6;i++) {
        j19_dp2_vertex *v=i<3?d->triangle.v+i:group->more[0].v+(i-3);
        v->x=edge(i==1 || i>=4?r.right:r.left);
        v->y=edge(i==2 || i==3 || i==5?r.bottom:r.top);
        v->z=clear.depth;
        v->rhw=0x3f800000;
        v->argb=clear.argb;
    }
    return 1;
}
static int render(const j19_gtt_arena *a,const j19_dd_surface *rt,
                  j19_gtt_handle storage,j19_gtt_handle status,U mode,U urb_kb,U seq,
                  const j19_dp2_draw *draw,const j19_dp2_group *group,const j19_texture *tex,
                  const j19_dd_surface *z,j19_batch *b,j19_job *job)
{
    j19_gtt_region g,s;
    if (!seq || !b || !job || urb_kb<16 || storage.slot==status.slot ||
        !grants(a,rt,status,&g) || j19_gtt_describe(a,storage,&s) ||
        s.requested_bytes<J19_DRAW_STORAGE || s.writable ||
        (tex && tex->image.handle.slot==status.slot) || (z && z->handle.slot==status.slot)) return 0;
    if (group) {
        if (!j19_pipe_group(a,rt,tex,z,storage,mode,group,&b->pipe,sizeof b->pipe)) return 0;
    } else if (!j19_pipe_with_texture(a,rt,tex,storage,mode,draw,&b->pipe,sizeof b->pipe)) return 0;
    job->engine=J19_RCS; job->address=g.gpu_base;
    job->serial=seq; job->epoch=a->epoch; job->length=2;
    job->ring[0]=0x18800000; /* MI_BATCH_BUFFER_START, GGTT */
    job->ring[1]=s.gpu_base+4096;
    zero(job->ring+2,J19_INLINE-2);
    b->count=compose(b->dw,&b->pipe,job);
    return 1;
}
int j19_engine_render(const j19_gtt_arena *a,const j19_dd_surface *rt,
                      j19_gtt_handle storage,j19_gtt_handle status,U mode,U urb_kb,U seq,
                      const j19_dp2_draw *draw,const j19_texture *tex,j19_batch *b,j19_job *job)
{
    return render(a,rt,storage,status,mode,urb_kb,seq,draw,0,tex,0,b,job);
}
int j19_engine_group(const j19_gtt_arena *a,const j19_dd_surface *rt,
                     j19_gtt_handle storage,j19_gtt_handle status,U mode,U urb_kb,U seq,
                     const j19_dp2_group *g,const j19_texture *tex,const j19_dd_surface *z,
                     j19_batch *b,j19_job *job)
{
    return render(a,rt,storage,status,mode,urb_kb,seq,0,g,tex,z,b,job);
}
int j19_engine_image(const j19_gtt_arena *a,j19_gtt_handle storage,const j19_batch *b,
                     const j19_job *job,U *out,U bytes)
{
    j19_gtt_region s;
    if (!a || !out || !b || !job || bytes<J19_DRAW_STORAGE ||
        j19_gtt_describe(a,storage,&s) || s.requested_bytes<J19_DRAW_STORAGE ||
        s.writable || b->pipe.base!=s.gpu_base || job->engine!=J19_RCS ||
        job->epoch!=a->epoch || !job->serial || job->length!=2 ||
        job->ring[0]!=0x18800000 || job->ring[1]!=s.gpu_base+4096 ||
        (b->pipe.count!=J19_PIPE_WORDS && b->pipe.count!=J19_PIPE_DIFFUSE) ||
        b->count!=PREFIX+b->pipe.count-6+SUFFIX || b->dw[b->count-1]!=0x05000000 ||
        b->dw[b->count-2]!=job->epoch || b->dw[b->count-3]!=job->serial ||
        b->dw[b->count-4]!=job->address) return 0;
    /* Regenerate the stream in CPU-only scratch before publication. The
     * private pipe and inline command copy must agree word for word. */
    if (compose(out+1024,&b->pipe,job)!=b->count) return 0;
    for (U i=0;i<b->count;i++) if (out[1024+i]!=b->dw[i]) {
        zero(out+1024,J19_BATCH_WORDS);
        return 0;
    }
    copy(out,b->pipe.page,1024);
    zero(out+1024+b->count,2048-b->count);
    return 1;
}

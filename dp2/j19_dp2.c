#include "j19_dp2.h"

typedef j19_u32 U;
typedef unsigned char B;

/* Numeric D3DDP2OP_* constants from Microsoft's WDK. */
enum {
    INDEXED = 3, RS = 8, TRI = 18, STRIP = 19, ISTRIP = 20, FAN = 21, IFAN = 22, TSS = 25, INDEXED2 = 26,
    VIEWPORT = 28, SETTRANSFORM = 36, CLEAR = 42, SET_VS = 47, SET_VS_CONST = 48, STREAM = 49, STREAM_UM = 50, SET_INDICES = 51,
    DRAW = 52, DRAW_INDEXED = 53, CREATE_PS = 54, DELETE_PS = 55, SET_PS = 56, SET_PS_CONST = 57, DRAW2 = 59, DRAW_INDEXED2 = 60,
    TEXBLT = 38, SET_RT = 41, CREATE_DECL = 71, DELETE_DECL = 72, SET_DECL = 73,
    CREATE_FUNC = 74, DELETE_FUNC = 75, SET_FUNC = 76,
    SCISSOR = 79, STREAM2 = 80, BLT = 81, COLORFILL = 82, SET_RT2 = 85, SET_DS = 86,
    CREATE_QUERY = 84, DELETE_QUERY = 90, ISSUE_QUERY = 91,
    STREAM_FREQ = 95, SURFACEBLT = 96
};
enum { PT_LIST = 4, PT_STRIP = 5, PT_FAN = 6 };
enum { TARGET = 1, ZBUFFER = 2, COMPUTERECTS = 8 };
#define SIGN 0x80000000u

typedef struct sink {
    void *out; /* null during validation */
    U events, capacity, used;
    U per_group, fill, last_pos;
    U input_fvf; /* source format; never infer it from stride alone */
    const j19_dp2_buffer *buffers;
    U buffer_count;
    const j19_dp2_target *targets;
    U target_count;
} sink;

static U word(const B *p)
{
    return (U)p[0] | ((U)p[1] << 8);
}

static U dword(const B *p)
{
    return word(p) | (word(p + 2) << 16);
}

/* Do not depend on implicit CRT routines in the freestanding x86 build. */
static void zero_bytes(void *dest, U n)
{
    B *p = (B *)dest;
    U i;
    for (i = 0; i < n; ++i) p[i] = 0;
}

static void copy_bytes(void *dest, const void *src, U n)
{
    B *p = (B *)dest;
    const B *s = (const B *)src;
    U i;
    for (i = 0; i < n; ++i) p[i] = s[i];
}

int j19_dp2_init(j19_dp2_context *ctx, U width, U height)
{
    U i;
    if (!ctx || !width || !height || ((width | height) & SIGN))
        return J19_DP2_ARGUMENT;
    zero_bytes(ctx, sizeof *ctx);
    /* D3D9 stage zero defaults. For legacy diffuse-only draws keep
     * requiring the explicit SELECTARG1 and DIFFUSE state records. */
    ctx->texture.color = 4;
    ctx->texture.arg1 = ctx->texture.alpha1 = ctx->texture.alpha = 2;
    ctx->texture.arg2 = ctx->texture.alpha2 = 1;
    ctx->texture.address_u = ctx->texture.address_v = 1;
    ctx->texture.min_filter = ctx->texture.mag_filter = 1;
    ctx->width = ctx->viewport.right = width;
    ctx->height = ctx->viewport.bottom = height;
    ctx->extra.scissor=ctx->viewport;
    for (i = 0; i < 16; i += 5) {
        ctx->transforms.world[i] = 0x3f800000u;
        ctx->transforms.view[i] = 0x3f800000u;
        ctx->transforms.projection[i] = 0x3f800000u;
    }
    return J19_DP2_OK;
}

/* D3DVERTEXELEMENT9, unaligned on the DP2 wire. Accept only the packed
 * stream-zero formats that have an exact fixed-function representation.
 * The element count is authoritative. Never scan beyond it for a sentinel. */
static int element(const B *p,U offset,U type,U usage)
{
    return !word(p) && word(p+2)==offset && p[4]==type && !p[5] &&
        p[6]==usage && !p[7];
}
static U declaration_format(const B *p,U count)
{
    if (!count || count>4) return 0;
    const B *last=p+(count-1)*8;
    if (dword(last)==255 && dword(last+4)==17) --count;
    if (!count || count>3) return 0;
    U transformed=element(p,0,3,9);
    if (!transformed && !element(p,0,2,0)) return 0;
    U offset=transformed?16:12,idx=1;
    U format=transformed?J19_XYZRHW:J19_XYZ;
    if (idx<count && element(p+8*idx,offset,4,10)) {
        format|=0x40;
        ++idx; offset+=4;
    }
    if (idx<count && element(p+8*idx,offset,1,5)) { format|=0x100; ++idx; }
    return idx==count?format:0;
}
static j19_declaration *lookup_decl(j19_dp2_context *ctx,U handle)
{
    for (U i=0;i<J19_DECL_LIMIT;i++)
        if (ctx->declarations[i].handle==handle) return ctx->declarations+i;
    return 0;
}
static int declaration(j19_dp2_context *ctx,U op,const B *p,U bytes,U *taken)
{
    U header=op==CREATE_DECL?8:4;
    if (bytes<header) return J19_DP2_TRUNCATED;
    U h=dword(p);
    *taken=header;
    if (op==CREATE_DECL) {
        U n=dword(p+4);
        if (n>(bytes-header)/8) return J19_DP2_TRUNCATED;
        if (!n) return J19_DP2_BAD_COUNT;
        U fvf=declaration_format(p+header,n);
        if (!fvf) return J19_DP2_UNSUPPORTED;
        *taken+=n*8;
        /* The low bit distinguishes runtime declarations from builtin
         * FVF codes. A redundant FVF description must agree exactly. */
        if (!(h&1)) return h==fvf?J19_DP2_OK:J19_DP2_BAD_DECL;
        if (lookup_decl(ctx,h)) return J19_DP2_BAD_DECL;
        j19_declaration *slot=lookup_decl(ctx,0);
        if (!slot) return J19_DP2_CAPACITY;
        *slot=(j19_declaration){h,fvf};
    } else if (op==DELETE_DECL) {
        j19_declaration *slot=lookup_decl(ctx,h);
        if (!(h&1) || !slot) return J19_DP2_BAD_DECL;
        if (ctx->declaration==h) {
            ctx->declaration=0;
            ctx->shader_fvf=UINT_MAX;
        }
        *slot=(j19_declaration){0};
    } else if (h&1) {
        const j19_declaration *slot=lookup_decl(ctx,h);
        if (!slot) return J19_DP2_BAD_DECL;
        ctx->shader_fvf=slot->fvf;
        ctx->declaration=h;
    } else {
        if (h && !j19_input_stride(h)) return J19_DP2_UNSUPPORTED;
        ctx->shader_fvf=h?h:UINT_MAX;
        ctx->declaration=0;
    }
    return J19_DP2_OK;
}
static int valid_declarations(const j19_dp2_context *ctx)
{
    int bound=!ctx->declaration;
    for (U i=0;i<J19_DECL_LIMIT;i++) {
        const j19_declaration *s=ctx->declarations+i;
        if (!s->handle && !s->fvf) continue;
        if (!(s->handle&1) || !j19_input_stride(s->fvf)) return 0;
        if (s->handle==ctx->declaration && s->fvf==ctx->shader_fvf) bound=1;
        for (U j=0;j<i;j++) if (ctx->declarations[j].handle==s->handle) return 0;
    }
    return bound;
}

static int shader(j19_dp2_context *ctx,U op,const B *p,U bytes,U *taken)
{
    int vertex=op>=CREATE_FUNC,create=op==CREATE_FUNC || op==CREATE_PS;
    U *active=vertex?&ctx->vertex_slot:&ctx->pixel_slot;
    *taken=create?8:4;
    if (bytes<*taken) return J19_DP2_TRUNCATED;
    U h=dword(p);
    if (!h && (op==SET_PS || op==SET_FUNC)) {
        *active=0;
        return J19_DP2_OK;
    }
    if (!h) return J19_DP2_BAD_DECL;
    U slot=0,empty=0,limit=vertex?J19_VS_LIMIT:J19_PS_LIMIT;
    for (U i=0;i<limit;i++) {
        U id=vertex?ctx->functions[i].handle:ctx->shaders[i].handle;
        if (id==h) slot=i+1;
        if (!id && !empty) empty=i+1;
    }
    if (create) {
        U n=dword(p+4);
        if (n>bytes-8) return J19_DP2_TRUNCATED;
        if (slot) return J19_DP2_BAD_DECL;
        if (!empty) return J19_DP2_CAPACITY;
        if (vertex) {
            j19_vertex_function *s=ctx->functions+empty-1;
            if (!j19_vs_compile(p+8,n,&s->program)) return J19_DP2_UNSUPPORTED;
            s->handle=h;
        } else {
            j19_shader *s=ctx->shaders+empty-1;
            if (!j19_ps_compile(p+8,n,&s->program)) return J19_DP2_UNSUPPORTED;
            s->handle=h;
        }
        *taken+=n;
    } else if (op==DELETE_PS || op==DELETE_FUNC) {
        if (!slot || *active==slot) return J19_DP2_BAD_DECL;
        if (vertex) zero_bytes(ctx->functions+slot-1,sizeof(j19_vertex_function));
        else zero_bytes(ctx->shaders+slot-1,sizeof(j19_shader));
    } else {
        if (!slot) return J19_DP2_UNSUPPORTED;
        *active=slot;
    }
    return J19_DP2_OK;
}
static int valid_shaders(const j19_dp2_context *ctx)
{
    if (ctx->pixel_slot>J19_PS_LIMIT || ctx->vertex_slot>J19_VS_LIMIT) return 0;
    for (U i=0;i<J19_VS_LIMIT;i++) {
        const j19_vertex_function *s=ctx->functions+i;
        if (!s->handle) {
            if (ctx->vertex_slot==i+1 || s->program.mode) return 0;
            continue;
        }
        if (!j19_vs_valid(s->program.mode)) return 0;
        for (U j=0;j<i;j++) if (ctx->functions[j].handle==s->handle) return 0;
    }
    for (U i=0;i<J19_PS_CONSTANTS;i++) if (!j19_ps_finite(ctx->ps_constants[i])) return 0;
    for (U i=0;i<J19_PS_LIMIT;i++) {
        const j19_shader *s=ctx->shaders+i;
        if (!s->handle) {
            if (ctx->pixel_slot==i+1 || s->program.count) return 0;
            continue;
        }
        if (!j19_ps_valid(&s->program)) return 0;
        for (U j=0;j<i;j++) if (ctx->shaders[j].handle==s->handle) return 0;
    }
    return 1;
}

static int valid_queries(const j19_queries *q)
{
    if (q->count>J19_QUERY_LIMIT || (q->count && !q->epoch)) return 0;
    U last=0;
    for (U i=0;i<q->count;i++) {
        const j19_query *v=q->slots+i;
        if (v->state==J19_QUERY_PENDING) {
            if (v->serial<last) return 0;
            last=v->serial;
        } else if (v->state!=J19_QUERY_IDLE) return 0;
        for (U j=0;j<i;j++) if (q->slots[j].id==v->id) return 0;
    }
    return 1;
}
static int valid_context(const j19_dp2_context *ctx)
{
    const j19_dp2_rect *r = &ctx->viewport;
    return valid_queries(&ctx->queries) && valid_shaders(ctx) && valid_declarations(ctx) &&
        !((ctx->width | ctx->height) & SIGN) &&
        ctx->depth.kind<=J19_Z_HANDLE && (ctx->depth.kind==J19_Z_HANDLE)==!!ctx->depth.handle &&
        r->left < r->right && r->top < r->bottom &&
        r->right <= ctx->width && r->bottom <= ctx->height &&
        j19_scissor_valid(&ctx->extra.scissor,ctx->width,ctx->height) &&
        (!ctx->stream_stride || ctx->stream_stride == 12 || ctx->stream_stride == 16 || ctx->stream_stride == 20 ||
         ctx->stream_stride == 24 || ctx->stream_stride == 28);
}

static int texture_change(j19_dp2_context *ctx, U stage, U key, U value)
{
    j19_dp2_texture *t = &ctx->texture;
    U *known = &ctx->state.known;
    if (stage) {
        /* Only an explicitly disabled later stage or null binding. */
        if (stage < 8 && ((!key && !value) || ((key==1 || key==4) && value==1)))
            return J19_DP2_OK;
        return J19_DP2_UNSUPPORTED;
    }
    switch (key) {
    case 0: t->handle=value; break;
    case 1:
        if (j19_expression(value,0,0)==J19_C_COUNT) return J19_DP2_UNSUPPORTED;
        t->color=value;
        *known=(*known & ~J19_HAS_SELECTARG1) | (value==2 ? J19_HAS_SELECTARG1 : 0);
        break;
    case 2:
        if (value>2) return J19_DP2_UNSUPPORTED;
        t->arg1=value;
        *known=(*known & ~J19_HAS_DIFFUSE) | (value<=1 ? J19_HAS_DIFFUSE : 0);
        break;
    case 3:
    case 5:
    case 6:
        if (value>2) return J19_DP2_UNSUPPORTED;
        if (key==3) t->arg2=value;
        else if (key==5) t->alpha1=value;
        else t->alpha2=value;
        break;
    case 4:
        if (j19_expression(value,0,0)==J19_C_COUNT) return J19_DP2_UNSUPPORTED;
        t->alpha=value;
        break;
    case 13:
    case 14:
        if (!value || value>3) return J19_DP2_UNSUPPORTED;
        if (key==13) t->address_u=value;
        else t->address_v=value;
        break;
    case 16:
    case 17:
        if (!value || value>2) return J19_DP2_UNSUPPORTED;
        if (key==16) t->mag_filter=value;
        else t->min_filter=value;
        break;
    case 11: /* coordinate set zero */
    case 18: /* no mipmap filter */
    case 19: case 20: /* no LOD bias, base level zero */
    case 24: case 29: /* texture transforms and sRGB reads off */
        if (value) return J19_DP2_UNSUPPORTED;
        break;
    default: return J19_DP2_UNSUPPORTED;
    }
    return J19_DP2_OK;
}

static int state_change(j19_dp2_context *ctx, U extended, U op, const B *p)
{
    U key = dword(p), value = dword(p + 4);
    j19_dp2_state *s = &ctx->state;
    j19_dp2_extra *e = &ctx->extra;
    if (op == TSS) {
        if (extended) return texture_change(ctx, word(p), word(p + 2), value);
        if (word(p) != 0) return J19_DP2_UNSUPPORTED;
        key = word(p + 2);
        if (key == 1 && value == 2) s->known |= J19_HAS_SELECTARG1;
        else if (key == 2 && value == 0) s->known |= J19_HAS_DIFFUSE;
        else return J19_DP2_UNSUPPORTED;
    } else if (extended && key==1) {
        ctx->texture.handle=value; /* D3DRENDERSTATE_TEXTUREHANDLE */
    } else if (key == 7) {
        if (value > 2) return J19_DP2_BAD_STATE;
        s->zenable = value;
        s->known |= J19_HAS_ZENABLE;
    } else if (key == 22) {
        if (value < 1 || value > 3) return J19_DP2_BAD_STATE;
        s->cullmode = value;
        s->known |= J19_HAS_CULLMODE;
    } else if (key == 137) {
        if (value > 1) return J19_DP2_BAD_STATE;
        s->lighting = value;
        s->known |= J19_HAS_LIGHTING;
    } else if (!extended) {
        /* The original interface cannot express additional state. */
        return J19_DP2_UNSUPPORTED;
    } else if (key == 8) {
        if (value < 1 || value > 3) return J19_DP2_BAD_STATE;
        e->fillmode = value;
        e->known |= J19_HAS_FILLMODE;
    } else if (key == 9) {
        if (value < 1 || value > 2) return J19_DP2_BAD_STATE;
        e->shademode = value;
        e->known |= J19_HAS_SHADEMODE;
    } else if (key == 14) {
        if (value > 1) return J19_DP2_BAD_STATE;
        e->zwriteenable = value;
        e->known |= J19_HAS_ZWRITEENABLE;
    } else if (key==15) {
        if (value>1) return J19_DP2_BAD_STATE;
        e->alphatestenable=value;
        e->known|=J19_HAS_ALPHATESTENABLE;
    } else if (key==24) {
        if (value>255) return J19_DP2_BAD_STATE;
        e->alpharef=value;
        e->known|=J19_HAS_ALPHAREF;
    } else if (key==25) {
        if (!value || value>8) return J19_DP2_BAD_STATE;
        e->alphafunc=value;
        e->known|=J19_HAS_ALPHAFUNC;
    } else if (key==174) {
        if (value>1) return J19_DP2_BAD_STATE;
        e->scissortest=value;
        e->known|=J19_HAS_SCISSORTEST;
    } else if (key == 19 || key == 20) {
        if (value < 1 || value > 10) return J19_DP2_UNSUPPORTED;
        if (key == 19) {
            e->srcblend = value;
            e->known |= J19_HAS_SRCBLEND;
        } else {
            e->destblend = value;
            e->known |= J19_HAS_DESTBLEND;
        }
    } else if (key == 171) {
        if (value < 1 || value > 5) return J19_DP2_BAD_STATE;
        e->blendop = value;
        e->known |= J19_HAS_BLENDOP;
    } else if (key == 23) {
        if (value < 1 || value > 8) return J19_DP2_BAD_STATE;
        e->zfunc = value;
        e->known |= J19_HAS_ZFUNC;
    } else if (key == 27) {
        if (value > 1) return J19_DP2_BAD_STATE;
        e->alphablendenable = value;
        e->known |= J19_HAS_ALPHABLENDENABLE;
    } else if (key == 168) {
        if (value > 15) return J19_DP2_BAD_STATE;
        e->colorwriteenable = value;
        e->known |= J19_HAS_COLORWRITEENABLE;
    } else return J19_DP2_UNSUPPORTED;
    return J19_DP2_OK;
}

static int viewport(j19_dp2_context *ctx, const B *p)
{
    U x = dword(p), y = dword(p + 4);
    U w = dword(p + 8), h = dword(p + 12);
    if (!w || !h || x > ctx->width || y > ctx->height ||
        w > ctx->width - x || h > ctx->height - y) return J19_DP2_BAD_STATE;
    ctx->viewport.left = x;
    ctx->viewport.top = y;
    ctx->viewport.right = x + w;
    ctx->viewport.bottom = y + h;
    return J19_DP2_OK;
}

/* Only the unblended world (legacy D3DTRANSFORMSTATE_WORLD and D3DTS_WORLD),
 * view and projection slots. The caller stages changes in private scratch. */
static int set_transform(j19_dp2_transforms *s, const B *p)
{
    U i, bit, *matrix;
    switch (dword(p)) {
    case 1:
    case 256:
        matrix = s->world;
        bit = J19_HAS_WORLD;
        break;
    case 2:
        matrix = s->view;
        bit = J19_HAS_VIEW;
        break;
    case 3:
        matrix = s->projection;
        bit = J19_HAS_PROJECTION;
        break;
    default:
        return J19_DP2_UNSUPPORTED;
    }
    for (i = 0; i < 16; ++i) {
        U bits = dword(p + 4 + i * 4);
        if ((bits & 0x7f800000u) == 0x7f800000u) return J19_DP2_BAD_STATE;
        matrix[i] = bits;
    }
    s->known |= bit;
    return J19_DP2_OK;
}

static j19_dp2_event *single(sink *dst)
{
    j19_dp2_event *event;
    if (dst->events==2) {
        j19_dp2_group *g=(j19_dp2_group *)dst->out+dst->used;
        g->triangles=0;
        event=&g->first;
    } else event=(j19_dp2_event *)dst->out+dst->used;
    zero_bytes(event,sizeof *event);
    return event;
}

enum { VIDEO, SYSTEM_SOURCE, EITHER };
static int window(const sink *dst,U handle,U memory,j19_dp2_rect *out)
{
    for (U i=0;i<dst->target_count;i++) {
        const j19_dp2_target *t=dst->targets+i;
        if (t->handle!=handle || t->role==J19_TARGET_DEPTH) continue;
        if (memory!=EITHER && (t->role==J19_TARGET_SYSTEM)!=(memory==SYSTEM_SOURCE)) continue;
        if (t->busy) return J19_DP2_BUFFER_BUSY;
        /* Width/height were validated below INT_MAX. A negative LONG
         * cannot pass these unsigned half-open bounds checks. */
        if (out->left>=out->right || out->top>=out->bottom ||
            out->right>t->width || out->bottom>t->height) return J19_DP2_BAD_STATE;
        return J19_DP2_OK;
    }
    return J19_DP2_NO_TARGET;
}

static j19_dp2_rect rectangle(const B *p)
{
    return (j19_dp2_rect){dword(p),dword(p+4),dword(p+8),dword(p+12)};
}
/* Explicit handles, independent of the current RT, viewport and scissor.
 * Single level only. System-memory surfaces are upload sources only. */
static int transfer(sink *dst,U op,U pos,const B *p)
{
    U fill=op==COLORFILL,tex=op==TEXBLT;
    U target=dword(p+(fill||tex?0:24)),source=0,filter=0;
    j19_dp2_rect to,from={0};
    int rc;
    if (tex) {
        if (!target || dword(p+32)) return J19_DP2_UNSUPPORTED;
        source=dword(p+4);
        from=rectangle(p+16);
        rc=window(dst,source,EITHER,&from);
        if (rc) return rc;
        U dx=dword(p+8),dy=dword(p+12);
        if ((dx|dy)&SIGN) return J19_DP2_BAD_STATE;
        /* Validated dimensions and signed-positive points cannot wrap. */
        to=(j19_dp2_rect){dx,dy,dx+(from.right-from.left),dy+(from.bottom-from.top)};
    } else to=rectangle(p+(fill?4:28));
    rc=window(dst,target,VIDEO,&to);
    if (rc) return rc;
    if (!fill && !tex) {
        source=dword(p);
        filter=dword(p+48);
        if (dword(p+20) || dword(p+44) || filter>2 || (op==SURFACEBLT && filter))
            return J19_DP2_UNSUPPORTED;
        from=rectangle(p+4);
        rc=window(dst,source,op==SURFACEBLT?SYSTEM_SOURCE:VIDEO,&from);
        if (rc) return rc;
        if (op==SURFACEBLT && (from.right-from.left!=to.right-to.left ||
            from.bottom-from.top!=to.bottom-to.top)) return J19_DP2_UNSUPPORTED;
    }
    if (!fill && source==target) return J19_DP2_UNSUPPORTED;
    if (dst->used==dst->capacity) return J19_DP2_CAPACITY;
    if (dst->out) {
        j19_dp2_event *e=single(dst);
        e->target_handle=target;
        e->command_offset=pos;
        if (fill) {
            e->kind=J19_DP2_COLORFILL;
            e->data.clear.argb=dword(p+20);
            e->data.clear.rect=to;
            e->data.clear.planes=TARGET;
        } else {
            e->kind=tex?J19_DP2_TEXBLT:op==SURFACEBLT?J19_DP2_SURFACEBLT:J19_DP2_BLT;
            e->data.blt=(j19_dp2_blt){source,filter,from,to};
        }
    }
    ++dst->used;
    dst->fill=0;
    return J19_DP2_OK;
}

/* RECT fields are signed LONGs. Biasing their sign bit gives unsigned order
 * without implementation-defined casts. No signed-coordinate arithmetic. */
static int clear_rects(sink *dst, const j19_dp2_context *ctx, U pos,
                       const B *p, U count)
{
    U flags = dword(p), color = dword(p + 4), depth=dword(p+8), i;
    const j19_dp2_rect *vp = &ctx->viewport;
    if (!(flags&(TARGET|ZBUFFER)) || (flags&~(TARGET|ZBUFFER|COMPUTERECTS)))
        return J19_DP2_UNSUPPORTED;
    if (flags&ZBUFFER) {
        if (ctx->depth.kind==J19_Z_NONE) return J19_DP2_UNSUPPORTED;
        if (depth==SIGN) depth=0; /* -0 */
        if (depth>0x3f800000) return J19_DP2_BAD_STATE;
    }
    if (!count && !(flags & COMPUTERECTS)) return J19_DP2_BAD_COUNT;
    p += 16;
    for (i = 0; i < (count ? count : 1); ++i) {
        j19_dp2_rect r = *vp;
        if (count) {
            U l = dword(p), t = dword(p + 4), x = dword(p + 8), y = dword(p + 12);
            p += 16;
            if ((l ^ SIGN) >= (x ^ SIGN) || (t ^ SIGN) >= (y ^ SIGN))
                return J19_DP2_BAD_STATE;
            if (flags & COMPUTERECTS) {
                if ((x | y) & SIGN) continue;
                r.left = (l & SIGN) || l < vp->left ? vp->left : l;
                r.top = (t & SIGN) || t < vp->top ? vp->top : t;
                r.right = x > vp->right ? vp->right : x;
                r.bottom = y > vp->bottom ? vp->bottom : y;
                if (r.left >= r.right || r.top >= r.bottom) continue;
            } else {
                if (((l | t | x | y) & SIGN) || x > ctx->width || y > ctx->height)
                    return J19_DP2_BAD_STATE;
                r.left = l;
                r.top = t;
                r.right = x;
                r.bottom = y;
            }
        }
        if (!j19_scissor_clip(&r,&ctx->extra)) continue;
        if (dst->used == dst->capacity) return J19_DP2_CAPACITY;
        if (dst->out) {
            j19_dp2_event *event=single(dst);
            event->kind = J19_DP2_CLEAR;
            event->command_offset = pos;
            event->target_handle = ctx->target_handle;
            event->depth=ctx->depth;
            event->data.clear.planes=flags&(TARGET|ZBUFFER);
            event->data.clear.depth=(flags&ZBUFFER)?depth:0;
            event->data.clear.argb = color;
            event->data.clear.rect = r;
        }
        dst->fill=0;
        ++dst->used;
    }
    return J19_DP2_OK;
}

/* Each opcode has one state snapshot. Multiple records of that opcode may
 * share the last run but order() starts over for every list/strip/fan.
 * Capacity was bounded by UINT_MAX / sizeof(output unit) in decode(). */
static int reserve_draws(sink *dst,U pos,U n)
{
    U left=(dst->fill && pos==dst->last_pos)?dst->per_group-dst->fill:0;
    if (n>left+(dst->capacity-dst->used)*dst->per_group) return 0;
    if (!dst->out) {
        if (n<=left) dst->fill+=n;
        else {
            U last=n-left-1;
            dst->used+=1+last/dst->per_group;
            dst->fill=1+last%dst->per_group;
        }
        dst->last_pos=pos;
    }
    return 1;
}

/* Called only after all three vertex spans and capacity have been checked. */
static void unpack(sink *dst, const B *v, U stride, U pos, const U start[3],
                   U edges, const j19_dp2_context *ctx)
{
    U i;
    j19_dp2_triangle *t=0;
    j19_dp2_event *event=0;
    j19_dp2_vertex *verts=0;
    U (*uv)[2]=0;
    if (dst->events==2) {
        if (!dst->fill || pos!=dst->last_pos || dst->fill==dst->per_group) {
            ++dst->used;
            dst->fill=0;
            dst->last_pos=pos;
        }
        j19_dp2_group *g=(j19_dp2_group *)dst->out+(dst->used-1);
        if (!dst->fill) event=&g->first;
        else {
            j19_dp2_payload *more=g->more+(dst->fill-1);
            verts=more->v;
            uv=more->uv;
        }
        g->triangles=++dst->fill;
    } else if (dst->events) event=(j19_dp2_event *)dst->out+dst->used++;
    else t=(j19_dp2_triangle *)dst->out+dst->used++;
    if (event) {
        j19_dp2_draw *draw = &event->data.draw;
        event->kind = J19_DP2_DRAW;
        event->command_offset = pos;
        event->target_handle = ctx->target_handle;
        event->depth=ctx->depth;
        copy_bytes(&draw->extra, &ctx->extra, sizeof draw->extra);
        copy_bytes(&draw->transforms, &ctx->transforms, sizeof draw->transforms);
        copy_bytes(&draw->texture, &ctx->texture, sizeof draw->texture);
        draw->vertex_mode=0;
        zero_bytes(draw->vs_values,sizeof draw->vs_values);
        if (ctx->vertex_slot) {
            const j19_vs *vs=&ctx->functions[ctx->vertex_slot-1].program;
            draw->vertex_mode=vs->mode;
            if (vs->mode&J19_VS_DP4) for (U k=0;k<4;k++)
                copy_bytes(draw->vs_values+4*k,ctx->vs_constants[vs->reg[k]],4*sizeof(U));
        }
        zero_bytes(draw->ps_values,sizeof draw->ps_values);
        if (ctx->pixel_slot) {
            copy_bytes(&draw->pixel,&ctx->shaders[ctx->pixel_slot-1].program,sizeof draw->pixel);
            if (!draw->pixel.sample) draw->texture.handle=0;
            U mask=j19_ps_mask(&draw->pixel),n=0;
            for (U k=0;k<J19_PS_CONSTANTS;k++) if (mask&(1u<<k)) {
                const U *v=draw->pixel.defined==k+1?draw->pixel.literal:ctx->ps_constants[k];
                copy_bytes(draw->ps_values[n++],v,4*sizeof(U));
            }
        } else zero_bytes(&draw->pixel,sizeof draw->pixel);
        uv=draw->uv;
        draw->viewport = ctx->viewport;
        draw->edge_flags = edges;
        for (i = 0; i < 3; ++i) draw->vertex_offsets[i] = start[i];
        t = &draw->triangle;
    }
    if (t) {
        t->command_offset = pos;
        t->vertex_offset = start[0];
        t->fvf = dst->input_fvf|0x40u;
        t->state = ctx->state;
        verts=t->v;
    }
    for (i = 0; i < 3; ++i) {
        const B *p = v + start[i];
        verts[i].x = dword(p);
        verts[i].y = dword(p + 4);
        verts[i].z = dword(p + 8);
        int screen=j19_screen_space(dst->input_fvf|0x40u);
        verts[i].rhw = screen ? dword(p + 12) : 0;
        verts[i].argb = (dst->input_fvf&0x40)?dword(p+(screen?16:12)):0xffffffffu;
        if (uv) {
            uv[i][0]=(dst->input_fvf&0x100)?dword(p+stride-8):0;
            uv[i][1]=(dst->input_fvf&0x100)?dword(p+stride-4):0;
        }
    }
}

/* Preserve the Direct3D winding and the first vertex (flat-shading source).
 * One call per draw record resets both strip parity and the fan anchor.
 * The caller proves the full vertex span fits before any multiplication. */
static void order(U type,U j,U offsets[3])
{
    U first = type == PT_LIST ? 3 * j : j;
    if (type == PT_FAN) {
        offsets[0] = first + 1;
        offsets[1] = first + 2;
        offsets[2] = 0;
    } else {
        U odd = type == PT_STRIP && (j & 1u);
        offsets[0] = first;
        offsets[1] = first + 1 + odd;
        offsets[2] = first + 2 - odd;
    }
}

static void expand(sink *dst, const B *v, U stride, U pos, U start, U type,
                   U triangles, const B *indices, const j19_dp2_context *ctx)
{
    for (U j = 0; j < triangles; ++j) {
        U offsets[3];
        order(type,j,offsets);
        for (U k = 0; k < 3; ++k) {
            U index = indices ? word(indices + 2 * offsets[k]) : offsets[k];
            offsets[k] = start + index * stride;
        }
        unpack(dst, v, stride, pos, offsets, J19_EDGE_ALL, ctx);
    }
}

static const j19_dp2_buffer *find_buffer(const sink *dst,U handle,U kind)
{
    for (U i=0;i<dst->buffer_count;i++) {
        const j19_dp2_buffer *item=dst->buffers+i;
        if (item->handle==handle && item->kind==kind) return item;
    }
    return 0;
}
static int bind_stream(j19_dp2_context *ctx,const sink *dst,U op,const B *data,U stride)
{
    if (op==SET_INDICES) {
        U handle=dword(data), size=dword(data+4);
        if (handle && size!=2 && size!=4) return J19_DP2_STREAM;
        if (handle && !find_buffer(dst,handle,J19_INDEX_BUFFER)) return J19_DP2_NO_BUFFER;
        ctx->index_handle=handle;
        ctx->index_stride=handle?size:0;
    } else {
        U handle=dword(data+4);
        U offset=op==STREAM2?dword(data+8):0;
        U size=dword(data+(op==STREAM2?12:8));
        if (dword(data) || (handle && (size!=stride || (offset&3)))) return J19_DP2_STREAM;
        if (handle) {
            const j19_dp2_buffer *b=find_buffer(dst,handle,J19_VERTEX_BUFFER);
            if (!b) return J19_DP2_NO_BUFFER;
            if (offset>b->bytes) return J19_DP2_VERTEX_RANGE;
        }
        ctx->stream_handle=handle;
        ctx->stream_offset=handle?offset:0;
        ctx->stream_stride=handle?size:0;
    }
    return J19_DP2_OK;
}

/* BaseVertexIndex is signed in vertex units. BaseVertexOffset is signed
 * in bytes. Use a wide intermediate without 64-bit division or FP. */
static int byte_address(U index,U stride,U origin,U base,U byte_mode,U bytes,U *out)
{
    long long adjust=(base&SIGN)?-(long long)(0u-base):(long long)base;
    long long value=(long long)index*stride+origin+adjust*(byte_mode?1:stride);
    if (value<0 || value+stride>bytes) return 0;
    *out=(U)value;
    return 1;
}

static int indexed_primitive(sink *dst,const j19_dp2_context *ctx,U pos,U byte_mode,
                             const B *p,const B *vertices,U bytes,U stride)
{
    const j19_dp2_buffer *ib=find_buffer(dst,ctx->index_handle,J19_INDEX_BUFFER);
    U type=dword(p),base=dword(p+4),min=dword(p+8),count=dword(p+12);
    U first=dword(p+16),tris=dword(p+20),width=ctx->index_stride,available,unused;
    if (!ib || (width!=2 && width!=4)) return J19_DP2_NO_BUFFER;
    if (!ib->data) return J19_DP2_BUFFER_BUSY;
    if (type!=PT_LIST && type!=PT_STRIP && type!=PT_FAN) return J19_DP2_UNSUPPORTED;
    if (!count || !tris) return J19_DP2_BAD_COUNT;
    if (!reserve_draws(dst,pos,tris)) return J19_DP2_CAPACITY;
    if (byte_mode) {
        if ((first&(width-1)) || (base&3)) return J19_DP2_STREAM;
    } else {
        if (first>ib->bytes/width) return J19_DP2_VERTEX_RANGE;
        first*=width;
    }
    if (first>ib->bytes) return J19_DP2_VERTEX_RANGE;
    available=(ib->bytes-first)/width;
    /* Validate the entire advertised vertex range as well as every fetched
     * index. A wrap or an out-of-range unused endpoint rejects the draw. */
    if ((type==PT_LIST ? tris>available/3 : available<2 || tris>available-2) ||
        count-1>UINT_MAX-min ||
        !byte_address(min,stride,ctx->stream_offset,base,byte_mode,bytes,&unused) ||
        !byte_address(min+(count-1),stride,ctx->stream_offset,base,byte_mode,bytes,&unused))
        return J19_DP2_VERTEX_RANGE;
    for (U i=0;i<tris;i++) {
        U offsets[3];
        order(type,i,offsets);
        for (U j=0;j<3;j++) {
            const B *idx=ib->data+first+offsets[j]*width;
            U vertex=width==2?word(idx):dword(idx);
            if (vertex<min || vertex-min>=count ||
                !byte_address(vertex,stride,ctx->stream_offset,base,byte_mode,bytes,offsets+j))
                return J19_DP2_VERTEX_RANGE;
        }
        if (dst->out) unpack(dst,vertices,stride,pos,offsets,J19_EDGE_ALL,ctx);
    }
    return J19_DP2_OK;
}

static int change_depth(j19_dp2_context *ctx,const sink *dst,U handle)
{
    if (!handle) {
        ctx->depth=(j19_dp2_depth){J19_Z_NONE,0};
        return J19_DP2_OK;
    }
    for (U i=0;i<dst->target_count;i++) {
        const j19_dp2_target *t=dst->targets+i;
        if (t->role!=J19_TARGET_DEPTH || t->handle!=handle) continue;
        if (t->busy) return J19_DP2_BUFFER_BUSY;
        ctx->depth=(j19_dp2_depth){J19_Z_HANDLE,handle};
        return J19_DP2_OK;
    }
    return J19_DP2_NO_TARGET;
}
static int change_target(j19_dp2_context *ctx,const sink *dst,U op,const B *p)
{
    if (op==SET_DS) return change_depth(ctx,dst,dword(p));
    if (op==SET_RT2 && dword(p)) return J19_DP2_UNSUPPORTED;
    U handle=dword(p+(op==SET_RT?0:4));
    for (U i=0;i<dst->target_count;i++) {
        const j19_dp2_target *t=dst->targets+i;
        if (t->role!=J19_TARGET_RENDER || t->handle!=handle) continue;
        if (t->busy) return J19_DP2_BUFFER_BUSY;
        ctx->target_handle=handle;
        ctx->width=ctx->viewport.right=t->width;
        ctx->height=ctx->viewport.bottom=t->height;
        ctx->viewport.left=ctx->viewport.top=0;
        ctx->extra.scissor=ctx->viewport;
        return op==SET_RT?change_depth(ctx,dst,dword(p+4)):J19_DP2_OK;
    }
    return J19_DP2_NO_TARGET;
}

static int query_records(j19_queries *q,U op,U count,const B *c,U n,U *at,U jobs)
{
    U size=op==DELETE_QUERY?4:8;
    if (!q->epoch || (op!=CREATE_QUERY && op!=DELETE_QUERY && op!=ISSUE_QUERY))
        return J19_DP2_UNSUPPORTED;
    if (!count) return J19_DP2_BAD_COUNT;
    if (count>(n-*at)/size) return J19_DP2_TRUNCATED;
    if (q->count>J19_QUERY_LIMIT) return J19_DP2_BAD_QUERY;
    for (U k=0;k<count;k++,*at+=size) {
        U id=dword(c+*at),arg=size==4?0:dword(c+*at+4);
        U i=0;
        while (i<q->count && q->slots[i].id!=id) i++;
        if (op==CREATE_QUERY) {
            if (arg!=J19_QUERY_EVENT) return J19_DP2_UNSUPPORTED;
            if (i!=q->count) return J19_DP2_BAD_QUERY;
            if (i==J19_QUERY_LIMIT) return J19_DP2_CAPACITY;
            q->slots[q->count++]=(j19_query){id,J19_QUERY_IDLE,0};
            continue;
        }
        if (i==q->count) return J19_DP2_BAD_QUERY;
        if (op==ISSUE_QUERY) {
            if (!arg) continue; /* zero flags poll, without a new marker */
            if (arg!=1) return J19_DP2_BAD_STATE; /* EVENT only takes END */
        }
        /* Keep pending responses in issue order. Reissue supersedes any
         * earlier undelivered result, even at the same job boundary. */
        for (;i+1<q->count;i++) q->slots[i]=q->slots[i+1];
        if (op==DELETE_QUERY) q->slots[--q->count]=(j19_query){0,0,0};
        else q->slots[i]=(j19_query){id,J19_QUERY_NEW,jobs};
    }
    return J19_DP2_OK;
}

int j19_dp2_query_only(j19_queries *q,const B *c,U n,U *offset)
{
    U at=0;
    if (!q || !offset || (n && !c) || !q->epoch || !valid_queries(q)) return J19_DP2_ARGUMENT;
    while (at<n) {
        *offset=at;
        if (n-at<4) return J19_DP2_TRUNCATED;
        U op=c[at],count=word(c+at+2);
        if (!count && op!=CLEAR) return J19_DP2_BAD_COUNT;
        at+=4;
        int rc=query_records(q,op,count,c,n,&at,0);
        if (rc) return rc;
    }
    *offset=n;
    return J19_DP2_OK;
}

static int walk(const B *c, U n, const B *v, U bytes, U stride,
                j19_dp2_context *ctx, sink *dst, U *offset)
{
    U at = 0;
    dst->used=dst->fill=dst->last_pos=0;
    U output_stride=j19_fvf_stride(dst->input_fvf|0x40u);
    dst->per_group=dst->events==2?J19_GROUP_BYTES/(3*output_stride):1;
    while (at < n) {
        U op, count, i, records;
        int rc;
        *offset = at;
        if (n - at < 4) return J19_DP2_TRUNCATED;
        op = c[at];
        count = word(c + at + 2); /* bReserved is explicitly ignored. */
        at += 4;
        if (!count && op != CLEAR) return J19_DP2_BAD_COUNT;
        if (op==CREATE_QUERY || op==DELETE_QUERY || op==ISSUE_QUERY) {
            if (dst->events!=2) return J19_DP2_UNSUPPORTED;
            rc=query_records(&ctx->queries,op,count,c,n,&at,dst->used);
            if (rc) return rc;
            continue;
        }
        if (op==BLT || op==COLORFILL || op==SURFACEBLT || op==TEXBLT) {
            U size=op==COLORFILL?24:op==TEXBLT?36:52;
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (count>(n-at)/size) return J19_DP2_TRUNCATED;
            for (i=0;i<count;i++,at+=size) {
                rc=transfer(dst,op,*offset,c+at);
                if (rc!=J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op==SET_RT || op==SET_RT2 || op==SET_DS) {
            U size=op==SET_DS?4:8;
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (count>(n-at)/size) return J19_DP2_TRUNCATED;
            for (i=0;i<count;i++,at+=size) {
                rc=change_target(ctx,dst,op,c+at);
                if (rc!=J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op == RS || op == TSS) {
            if (count > (n - at) / 8) return J19_DP2_TRUNCATED;
            for (i = 0; i < count; ++i, at += 8) {
                rc = state_change(ctx, dst->events, op, c + at);
                if (rc != J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op == SETTRANSFORM) {
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (count > (n - at) / 68) return J19_DP2_TRUNCATED;
            for (i = 0; i < count; ++i, at += 68) {
                rc = set_transform(&ctx->transforms, c + at);
                if (rc != J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op == VIEWPORT || op == CLEAR || op==SCISSOR) {
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (n - at < 16) return J19_DP2_TRUNCATED;
            if (op==SCISSOR) {
                if (count!=1) return J19_DP2_BAD_COUNT;
                j19_dp2_rect s={dword(c+at),dword(c+at+4),dword(c+at+8),dword(c+at+12)};
                if (!j19_scissor_valid(&s,ctx->width,ctx->height)) return J19_DP2_BAD_STATE;
                ctx->extra.scissor=s;
                rc=J19_DP2_OK;
            } else if (op == VIEWPORT) {
                if (count != 1) return J19_DP2_BAD_COUNT;
                rc = viewport(ctx, c + at);
            } else {
                if (count > (n - at - 16) / 16) return J19_DP2_TRUNCATED;
                rc = clear_rects(dst, ctx, *offset, c + at, count);
                at += 16 * count;
            }
            if (rc != J19_DP2_OK) return rc;
            at += 16;
            continue;
        }
        if (op==SET_PS_CONST || op==SET_VS_CONST) {
            U limit=op==SET_PS_CONST?J19_PS_CONSTANTS:J19_VS_CONSTANTS;
            U (*bank)[4]=op==SET_PS_CONST?ctx->ps_constants:ctx->vs_constants;
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            for (i=0;i<count;i++) {
                if (n-at<8) return J19_DP2_TRUNCATED;
                U base=dword(c+at),nr=dword(c+at+4);
                at+=8;
                if (!nr) return J19_DP2_BAD_COUNT;
                if (nr>(n-at)/16) return J19_DP2_TRUNCATED;
                if (base>=limit || nr>limit-base) return J19_DP2_UNSUPPORTED;
                for (U k=0;k<nr;k++,at+=16) {
                    U *v=bank[base+k];
                    for (U j=0;j<4;j++) v[j]=dword(c+at+4*j);
                    if (!j19_ps_finite(v)) return J19_DP2_BAD_STATE;
                }
            }
            continue;
        }
        if (op==CREATE_DECL || op==DELETE_DECL || op==SET_DECL ||
            op==CREATE_FUNC || op==DELETE_FUNC || op==SET_FUNC ||
            op==CREATE_PS || op==DELETE_PS || op==SET_PS) {
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            for (i=0;i<count;i++) {
                U taken;
                if (op<=SET_PS || op>=CREATE_FUNC) rc=shader(ctx,op,c+at,n-at,&taken);
                else rc=declaration(ctx,op,c+at,n-at,&taken);
                if (rc) return rc;
                at+=taken;
            }
            continue;
        }
        if (op==STREAM_FREQ) {
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            U size=8;
            if (count>(n-at)/size) return J19_DP2_TRUNCATED;
            for (i=0;i<count;i++,at+=size)
                if (dword(c+at) || dword(c+at+4)!=1)
                    return J19_DP2_UNSUPPORTED;
            continue;
        }
        if (op == SET_VS) {
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (count > (n - at) / 4) return J19_DP2_TRUNCATED;
            for (i = 0; i < count; ++i, at += 4) {
                U handle = dword(c + at);
                ctx->declaration=0;
                if (!handle) {
                    ctx->stream_stride = 0;  /* unbind all streams */
                    ctx->stream_handle=ctx->stream_offset=0;
                    ctx->shader_fvf = UINT_MAX;
                } else {
                    if (!j19_input_stride(handle))
                        return J19_DP2_UNSUPPORTED;
                    if (handle != dst->input_fvf)
                        return J19_DP2_STREAM;
                    ctx->shader_fvf = handle;
                }
            }
            continue;
        }
        if (op==STREAM || op==STREAM2 || op==SET_INDICES) {
            U size=op==SET_INDICES?8:op==STREAM?12:16;
            if (!dst->events) return J19_DP2_UNSUPPORTED;
            if (count>(n-at)/size) return J19_DP2_TRUNCATED;
            for (i=0;i<count;++i,at+=size) {
                rc=bind_stream(ctx,dst,op,c+at,stride);
                if (rc!=J19_DP2_OK) return rc;
            }
            continue;
        }
        if (op == STREAM_UM) {
            if (count != 1) return J19_DP2_BAD_COUNT;
            if (n - at < 8) return J19_DP2_TRUNCATED;
            if (dword(c + at) || dword(c + at + 4) != stride)
                return J19_DP2_STREAM;
            ctx->stream_stride = stride;
            ctx->stream_handle=ctx->stream_offset=0;
            at += 8;
            continue;
        }
        if (ctx->vertex_slot) {
            const j19_vs *vs=&ctx->functions[ctx->vertex_slot-1].program;
            U expected=vs->mode&J19_VS_TEX?J19_XYZ_DIFFUSE_TEX1:J19_XYZ_DIFFUSE;
            if (dst->input_fvf!=expected || ctx->shader_fvf!=expected) return J19_DP2_STREAM;
        }
        if (ctx->shader_fvf &&
            ctx->shader_fvf != dst->input_fvf)
            return J19_DP2_STREAM;
        if (op == ISTRIP || op == IFAN) {
            U base;
            /* One DP2STARTVERTEX followed by count + 2 indices. No padding. */
            if (count + 3 > (n - at) / 2) return J19_DP2_TRUNCATED;
            if (!reserve_draws(dst,*offset,count)) return J19_DP2_CAPACITY;
            base = word(c + at);
            at += 2;
            for (i = 0; i < count + 2; ++i)
                if (base + word(c + at + 2 * i) >= bytes / stride)
                    return J19_DP2_VERTEX_RANGE;
            if (dst->out)
                expand(dst, v, stride, *offset, base * stride, op == ISTRIP ? PT_STRIP : PT_FAN,
                       count, c + at, ctx);
            at += 2 * (count + 2);
            continue;
        }
        if (op == INDEXED || op == INDEXED2) {
            U base = 0, step = 8;
            if (op == INDEXED2) {
                if (n - at < 2) return J19_DP2_TRUNCATED;
                base = word(c + at);
                at += 2;
                step = 6;
            }
            if (count > (n - at) / step) return J19_DP2_TRUNCATED;
            if (!reserve_draws(dst,*offset,count)) return J19_DP2_CAPACITY;
            for (i = 0; i < count; ++i, at += step) {
                U j, start[3];
                U edges = step == 8 ? word(c + at + 6) : J19_EDGE_ALL;
                if (edges & ~J19_EDGE_ALL) return J19_DP2_BAD_STATE;
                for (j = 0; j < 3; ++j) {
                    /* Add two WORDs as 32-bit indices before scaling. */
                    U index = base + word(c + at + 2 * j);
                    if (index >= bytes / stride) return J19_DP2_VERTEX_RANGE;
                    start[j] = index * stride;
                }
                if (dst->out) unpack(dst, v, stride, *offset, start, edges, ctx);
            }
            continue;
        }
        const B *stream=v;
        U span=bytes, origin=0;
        if (op == TRI || op == STRIP || op == FAN) {
            if (n - at < 2) return J19_DP2_TRUNCATED;
            records = 1;
        } else if (op == DRAW || op == DRAW2 || op == DRAW_INDEXED || op == DRAW_INDEXED2) {
            U indexed=op==DRAW_INDEXED || op==DRAW_INDEXED2;
            if (indexed && !dst->events) return J19_DP2_UNSUPPORTED;
            if (count > (n - at) / (indexed?24:12)) return J19_DP2_TRUNCATED;
            if (ctx->stream_stride != stride ||
                ((op==DRAW2 || op==DRAW_INDEXED2) && !j19_screen_space(dst->input_fvf|0x40u))) return J19_DP2_STREAM;
            if (ctx->stream_handle) {
                const j19_dp2_buffer *b=find_buffer(dst,ctx->stream_handle,J19_VERTEX_BUFFER);
                if (!b) return J19_DP2_NO_BUFFER;
                if (!b->data) return J19_DP2_BUFFER_BUSY;
                stream=b->data; span=b->bytes;
                origin=ctx->stream_offset;
                if (origin>span) return J19_DP2_VERTEX_RANGE;
            }
            if (indexed) {
                for (i=0;i<count;++i,at+=24) {
                    rc=indexed_primitive(dst,ctx,*offset,op==DRAW_INDEXED2,c+at,stream,span,stride);
                    if (rc!=J19_DP2_OK) return rc;
                }
                continue;
            }
            records = count;
        } else return J19_DP2_UNSUPPORTED;
        for (i = 0; i < records; ++i) {
            U start, tris, type, available;
            if (op == TRI || op == STRIP || op == FAN) {
                type = op == TRI ? PT_LIST : op == STRIP ? PT_STRIP : PT_FAN;
                start = word(c + at);
                tris = count;
                at += 2;
            } else {
                type = dword(c + at);
                if (type != PT_LIST && type != PT_STRIP && type != PT_FAN)
                    return J19_DP2_UNSUPPORTED;
                start = dword(c + at + 4);
                tris = dword(c + at + 8);
                if (!tris) return J19_DP2_BAD_COUNT;
                at += 12;
            }
            if (op != DRAW2) {
                if (start > (span - origin) / stride) return J19_DP2_VERTEX_RANGE;
                start *= stride;
            }
            if (start > span - origin) return J19_DP2_VERTEX_RANGE;
            start += origin;
            available = (span - start) / stride;
            /* Compare by division/subtraction: tris may be UINT_MAX. */
            if (type == PT_LIST ? tris > available / 3 :
                (available < 2 || tris > available - 2))
                return J19_DP2_VERTEX_RANGE;
            if (!reserve_draws(dst,*offset,tris)) return J19_DP2_CAPACITY;
            if (dst->out) expand(dst, stream, stride, *offset, start, type, tris, 0, ctx);
        }
    }
    *offset = at;
    return J19_DP2_OK;
}

static int plan(const j19_dp2_context *ctx,j19_dp2_context *scratch,U events, const B *commands, U command_bytes,
                  const B *vertices, U vertex_bytes, U fvf, void *out, U capacity,
                  const j19_dp2_resources *resources,
                  U *written, U *offset)
{
    U stride, unit = events==2 ? sizeof(j19_dp2_group) :
        events ? sizeof(j19_dp2_event) : sizeof(j19_dp2_triangle);
    int rc;
    sink dst;
    const j19_dp2_buffer *buffers=resources?resources->buffers:0;
    U buffer_count=resources?resources->buffer_count:0;
    if (!written || !offset || written == offset) return J19_DP2_ARGUMENT;
    *written = *offset = 0;
    if (buffer_count>J19_BUFFER_LIMIT || (buffer_count && !buffers)) return J19_DP2_ARGUMENT;
    for (U i=0;i<buffer_count;i++) {
        if (!buffers[i].handle || !buffers[i].bytes ||
            (buffers[i].kind!=J19_VERTEX_BUFFER && buffers[i].kind!=J19_INDEX_BUFFER))
            return J19_DP2_ARGUMENT;
        for (U j=0;j<i;j++)
            if (buffers[i].handle==buffers[j].handle) return J19_DP2_ARGUMENT;
    }
    dst.buffers=buffers;
    dst.buffer_count=buffer_count;
    dst.targets=resources?resources->targets:0;
    dst.target_count=resources?resources->target_count:0;
    if (dst.target_count>J19_TARGET_LIMIT || (dst.target_count && !dst.targets))
        return J19_DP2_ARGUMENT;
    for (U i=0;i<dst.target_count;i++) {
        const j19_dp2_target *t=dst.targets+i;
        if (!t->handle || !t->width || !t->height || ((t->width|t->height)&SIGN) || t->role>J19_TARGET_SYSTEM)
            return J19_DP2_ARGUMENT;
        for (U j=0;j<i;j++) if (dst.targets[j].handle==t->handle) return J19_DP2_ARGUMENT;
        for (U j=0;j<buffer_count;j++) if (buffers[j].handle==t->handle) return J19_DP2_ARGUMENT;
    }
    if (!ctx || !scratch || ctx==scratch || !valid_context(ctx) ||
        (!commands && command_bytes) || (!vertices && vertex_bytes) ||
        (!out && capacity) || capacity > UINT_MAX / unit)
        return J19_DP2_ARGUMENT;
    if (ctx->target_handle) {
        U i=0;
        while (i<dst.target_count && dst.targets[i].handle!=ctx->target_handle) i++;
        if (i==dst.target_count || dst.targets[i].role!=J19_TARGET_RENDER || dst.targets[i].width!=ctx->width ||
            dst.targets[i].height!=ctx->height) return J19_DP2_NO_TARGET;
        if (dst.targets[i].busy) return J19_DP2_BUFFER_BUSY;
    }
    if (ctx->depth.kind==J19_Z_HANDLE) {
        U i=0;
        while (i<dst.target_count && dst.targets[i].handle!=ctx->depth.handle) i++;
        if (i==dst.target_count || dst.targets[i].role!=J19_TARGET_DEPTH) return J19_DP2_NO_TARGET;
        if (dst.targets[i].busy) return J19_DP2_BUFFER_BUSY;
    }
    stride=j19_input_stride(fvf);
    if (!stride || (!events && fvf!=J19_XYZ_DIFFUSE && fvf!=J19_XYZRHW_DIFFUSE))
        return J19_DP2_UNSUPPORTED;
    dst.input_fvf=fvf;

    /* Validate up front, replay only immutable snapshots. Both passes start
     * with exactly the caller's original state. No callbacks are allowed. */
    dst.capacity = capacity;
    dst.events = events;
    dst.out = 0;
    j19_dp2_copy_context(scratch,ctx);
    rc = walk(commands, command_bytes, vertices, vertex_bytes, stride, scratch, &dst, offset);
    if (rc != J19_DP2_OK) return rc;
    if (dst.used) {
        dst.out = out;
        j19_dp2_copy_context(scratch,ctx);
        rc = walk(commands, command_bytes, vertices, vertex_bytes, stride, scratch, &dst, offset);
        if (rc != J19_DP2_OK) return rc;
    }
    *written = dst.used;
    return J19_DP2_OK;
}

/* The HAL owns nonpaged next and commits it only after dispatch succeeds.
 * On failure next may contain partial edits, never use it as live state. */
int j19_dp2_plan(const j19_dp2_context *ctx,j19_dp2_context *next,
                 const B *commands,U command_bytes,const B *vertices,U vertex_bytes,U fvf,
                 const j19_dp2_resources *resources,j19_dp2_group *out,U capacity,
                 U *written,U *offset)
{
    return plan(ctx,next,2,commands,command_bytes,vertices,vertex_bytes,fvf,out,
                capacity,resources,written,offset);
}

#ifndef J19_KERNEL
/* Standalone C helpers preserve the original single-context API. */
static int decode(j19_dp2_context *ctx,U events,const B *commands,U command_bytes,
                  const B *vertices,U vertex_bytes,U fvf,void *out,U capacity,
                  const j19_dp2_resources *resources,U *written,U *offset)
{
    j19_dp2_context scratch;
    int rc=plan(ctx,&scratch,events,commands,command_bytes,vertices,vertex_bytes,
                fvf,out,capacity,resources,written,offset);
    if (!rc && events) copy_bytes(ctx,&scratch,sizeof scratch);
    return rc;
}

int j19_dp2_decode(const B *commands, U command_bytes, const B *vertices,
                   U vertex_bytes, U fvf, j19_dp2_triangle *out, U capacity,
                   U *written, U *offset)
{
    j19_dp2_context fresh;
    j19_dp2_init(&fresh, 1, 1); /* Legacy API rejects VIEWPORT and CLEAR. */
    return decode(&fresh, 0, commands, command_bytes, vertices, vertex_bytes,
                  fvf, out, capacity, 0, written, offset);
}

int j19_dp2_decode_events(j19_dp2_context *ctx, const B *commands, U command_bytes,
                          const B *vertices, U vertex_bytes, U fvf,
                          j19_dp2_event *out, U capacity, U *written, U *offset)
{
    return decode(ctx, 1, commands, command_bytes, vertices, vertex_bytes,
                  fvf, out, capacity, 0, written, offset);
}

int j19_dp2_decode_streams(j19_dp2_context *ctx,const B *commands,U command_bytes,
                           const B *vertices,U vertex_bytes,U fvf,
                           const j19_dp2_buffer *buffers,U buffer_count,
                           j19_dp2_event *out,U capacity,U *written,U *offset)
{
    j19_dp2_resources r={buffers,buffer_count,0,0};
    return decode(ctx,1,commands,command_bytes,vertices,vertex_bytes,
                  fvf,out,capacity,&r,written,offset);
}

int j19_dp2_decode_resources(j19_dp2_context *ctx,const B *commands,U command_bytes,
                             const B *vertices,U vertex_bytes,U fvf,
                             const j19_dp2_resources *resources,
                             j19_dp2_event *out,U capacity,U *written,U *offset)
{
    return decode(ctx,1,commands,command_bytes,vertices,vertex_bytes,
                  fvf,out,capacity,resources,written,offset);
}

int j19_dp2_decode_groups(j19_dp2_context *ctx,const B *commands,U command_bytes,
                          const B *vertices,U vertex_bytes,U fvf,
                          const j19_dp2_resources *resources,
                          j19_dp2_group *out,U capacity,U *written,U *offset)
{
    return decode(ctx,2,commands,command_bytes,vertices,vertex_bytes,
                  fvf,out,capacity,resources,written,offset);
}
#endif

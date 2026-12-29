#ifndef J19_DP2_H
#define J19_DP2_H

/* XP DP2 subset. Pure decoding with no DDI pointers or GPU access. */
#include <limits.h>
#include "j19_ps.h"
#include "j19_vs.h"
#if CHAR_BIT != 8 || UINT_MAX != 0xffffffffu
#error Requires 8-bit bytes and 32-bit unsigned int.
#endif

typedef unsigned int j19_u32;
#define J19_XYZ            0x002u
#define J19_XYZRHW         0x004u
#define J19_XYZ_TEX1       0x102u
#define J19_XYZRHW_TEX1    0x104u
#define J19_XYZ_DIFFUSE    0x042u
#define J19_XYZRHW_DIFFUSE 0x044u
#define J19_XYZ_DIFFUSE_TEX1 0x142u
#define J19_XYZRHW_DIFFUSE_TEX1 0x144u

static inline j19_u32 j19_fvf_stride(j19_u32 fvf)
{
    switch (fvf) {
    case J19_XYZ_DIFFUSE: return 16;
    case J19_XYZRHW_DIFFUSE: return 20;
    case J19_XYZ_DIFFUSE_TEX1: return 24;
    case J19_XYZRHW_DIFFUSE_TEX1: return 28;
    default: return 0;
    }
}
/* The private VF always carries a color. The DP2 source need not have
 * one. Keep input bounds distinct from the packed GPU vertex stride. */
static inline j19_u32 j19_input_stride(j19_u32 fvf)
{
    j19_u32 gpu=j19_fvf_stride(fvf|0x40u);
    return gpu && !(fvf&0x40u)?gpu-4:gpu;
}
static inline int j19_screen_space(j19_u32 fvf)
{
    return fvf==J19_XYZRHW_DIFFUSE || fvf==J19_XYZRHW_DIFFUSE_TEX1;
}

#define J19_HAS_ZENABLE     1u
#define J19_HAS_CULLMODE    2u
#define J19_HAS_LIGHTING    4u
#define J19_HAS_SELECTARG1  8u
#define J19_HAS_DIFFUSE    16u

typedef struct j19_dp2_state {
    j19_u32 known; /* Unset bits mean unknown, not D3D defaults. */
    j19_u32 zenable, cullmode, lighting;
} j19_dp2_state;

typedef struct j19_dp2_vertex {
    j19_u32 x, y, z, rhw; /* IEEE-754 bit patterns. rhw=0 for XYZ. */
    j19_u32 argb;
} j19_dp2_vertex;

typedef struct j19_dp2_triangle {
    /* vertex_offset is the first vertex's byte offset, even for indexed draws. */
    j19_u32 command_offset, vertex_offset, fvf;
    j19_dp2_state state;
    j19_dp2_vertex v[3];
} j19_dp2_triangle;

enum j19_dp2_status {
    J19_DP2_OK, J19_DP2_ARGUMENT, J19_DP2_TRUNCATED, J19_DP2_UNSUPPORTED,
    J19_DP2_BAD_COUNT, J19_DP2_BAD_STATE, J19_DP2_STREAM,
    J19_DP2_VERTEX_RANGE, J19_DP2_CAPACITY, J19_DP2_NO_BUFFER, J19_DP2_BUFFER_BUSY,
    J19_DP2_NO_TARGET, J19_DP2_BAD_DECL, J19_DP2_BAD_QUERY
};

/* Immutable, disjoint, already captured slices. Offsets start at each slice's
 * first byte. Caller must guarantee all lengths, backing memory and alignment
 * of output objects. Never point this directly at user or device memory.
 * On failure *written=0, *offset=offending command header, out untouched.
 * On success *offset=command_bytes. Capacity counts triangles, not bytes. */
int j19_dp2_decode(const unsigned char *commands, j19_u32 command_bytes,
                   const unsigned char *vertices, j19_u32 vertex_bytes,
                   j19_u32 fvf, j19_dp2_triangle *out, j19_u32 capacity,
                   j19_u32 *written, j19_u32 *offset);

/* Extended interface preserves the original triangle ABI. */
#define J19_HAS_FILLMODE          0x01u
#define J19_HAS_SHADEMODE         0x02u
#define J19_HAS_ZWRITEENABLE      0x04u
#define J19_HAS_ZFUNC             0x08u
#define J19_HAS_ALPHABLENDENABLE  0x10u
#define J19_HAS_COLORWRITEENABLE  0x20u
#define J19_HAS_SRCBLEND          0x40u
#define J19_HAS_DESTBLEND         0x80u
#define J19_HAS_BLENDOP          0x100u
#define J19_HAS_ALPHATESTENABLE  0x200u
#define J19_HAS_ALPHAREF         0x400u
#define J19_HAS_ALPHAFUNC        0x800u
#define J19_HAS_SCISSORTEST     0x1000u
#define J19_EXTRA_MASK          0x1fffu
#define J19_EDGE_ALL              0x700u

typedef struct j19_dp2_rect {
    j19_u32 left, top, right, bottom; /* half open */
} j19_dp2_rect;

typedef struct j19_dp2_extra {
    j19_u32 known; /* Independent of j19_dp2_state.known. */
    j19_u32 fillmode, shademode, zwriteenable, zfunc, alphablendenable, colorwriteenable;
    j19_u32 srcblend, destblend, blendop;
    j19_u32 alphatestenable, alpharef, alphafunc, scissortest;
    j19_dp2_rect scissor; /* target-relative, valid even when disabled */
} j19_dp2_extra;

static inline int j19_scissor_valid(const j19_dp2_rect *s,j19_u32 width,j19_u32 height)
{
    return s->left<=s->right && s->top<=s->bottom && s->right<=width && s->bottom<=height;
}
/* Clip the coverage only. Never replace the viewport used by the VS/SF. */
static inline int j19_scissor_clip(j19_dp2_rect *r,const j19_dp2_extra *e)
{
    if ((e->known&J19_HAS_SCISSORTEST) && e->scissortest) {
        const j19_dp2_rect *s=&e->scissor;
        if (r->left<s->left) r->left=s->left;
        if (r->top<s->top) r->top=s->top;
        if (r->right>s->right) r->right=s->right;
        if (r->bottom>s->bottom) r->bottom=s->bottom;
    }
    return r->left<r->right && r->top<r->bottom;
}

#define J19_HAS_WORLD      0x01u
#define J19_HAS_VIEW       0x02u
#define J19_HAS_PROJECTION 0x04u

typedef struct j19_dp2_transforms {
    /* Bit set only for an explicit SETTRANSFORM. Each initial matrix is
     * identity. D3DMATRIX row-major IEEE-754 binary32 bits, no FP access. */
    j19_u32 known;
    j19_u32 world[16], view[16], projection[16];
} j19_dp2_transforms;

/* One fixed-function stage. handle is a per-DD-local runtime cookie, never
 * an address or GGTT slot. Only the resource owner can resolve it. */
typedef struct j19_dp2_texture {
    j19_u32 handle, color, arg1, arg2, alpha, alpha1, alpha2;
    j19_u32 address_u, address_v, min_filter, mag_filter;
} j19_dp2_texture;
/* Stage zero has only two independent inputs. No numeric input to this
 * table is a native opcode. Keep in the order of eu/stage_ops.asm. */
enum j19_combine {
    J19_C_T, J19_C_D, J19_C_MUL, J19_C_ADD, J19_C_T_MINUS_D, J19_C_D_MINUS_T,
    J19_C_MUL_DD, J19_C_MUL_TT, J19_C_ADD_DD, J19_C_ADD_TT, J19_C_ZERO,
    J19_C_COUNT
};
static inline unsigned j19_expression(unsigned op,unsigned a,unsigned b)
{
    if (a>2 || b>2) return J19_C_COUNT;
    /* D3DTA_CURRENT == D3DTA_DIFFUSE in the first stage. */
    a=(a==2); b=(b==2);
    switch (op) {
    case 2: return a ? J19_C_T : J19_C_D;
    case 3: return b ? J19_C_T : J19_C_D;
    case 4: return a!=b ? J19_C_MUL : a ? J19_C_MUL_TT : J19_C_MUL_DD;
    case 7: return a!=b ? J19_C_ADD : a ? J19_C_ADD_TT : J19_C_ADD_DD;
    case 10: return a==b ? J19_C_ZERO : a ? J19_C_T_MINUS_D : J19_C_D_MINUS_T;
    default: return J19_C_COUNT;
    }
}
enum j19_stage {
    J19_STAGE_INVALID, J19_DIFFUSE, J19_STAGE_TEX=0x100,
    J19_TEX_RGB=J19_STAGE_TEX|(J19_C_MUL<<4)|J19_C_T,
    J19_TEX_RGBA=J19_STAGE_TEX|(J19_C_MUL<<4)|J19_C_MUL
};
static inline int j19_sampler_valid(const j19_dp2_texture *t)
{
    return t->handle && t->address_u && t->address_u<=3 && t->address_v && t->address_v<=3 &&
           t->min_filter && t->min_filter<=2 && t->mag_filter && t->mag_filter<=2;
}
static inline unsigned j19_stage_mode(const j19_dp2_state *s,const j19_dp2_texture *t)
{
    if (!t->handle) {
        if (t->alpha && (t->alpha!=2 || t->alpha1>2)) return J19_STAGE_INVALID;
        return (s->known & (J19_HAS_SELECTARG1|J19_HAS_DIFFUSE)) ==
               (J19_HAS_SELECTARG1|J19_HAS_DIFFUSE) ? J19_DIFFUSE : J19_STAGE_INVALID;
    }
    unsigned rgb=j19_expression(t->color,t->arg1,t->arg2);
    unsigned alpha=j19_expression(t->alpha,t->alpha1,t->alpha2);
    if (rgb>=J19_C_COUNT || alpha>=J19_C_COUNT || !j19_sampler_valid(t))
        return J19_STAGE_INVALID;
    return J19_STAGE_TEX|(rgb<<4)|alpha;
}

static inline unsigned j19_pixel_mode(const j19_dp2_state *s,const j19_dp2_texture *t,const j19_ps *ps)
{
    if (!ps || !ps->count) return j19_stage_mode(s,t);
    if (!j19_ps_valid(ps)) return J19_STAGE_INVALID;
    if (!ps->sample) return J19_DIFFUSE;
    return j19_sampler_valid(t)?J19_STAGE_TEX:J19_STAGE_INVALID;
}

/* A DD callback can supply a surface before a runtime handle exists. Keep
 * the entry binding distinct from SETDEPTHSTENCIL(0), which unbinds it. */
enum { J19_Z_NONE, J19_Z_ENTRY, J19_Z_HANDLE };
typedef struct { j19_u32 kind,handle; } j19_dp2_depth;
/* Per-context fixed-function declarations. Never retain runtime arrays. */
#define J19_DECL_LIMIT 16u
typedef struct { j19_u32 handle,fvf; } j19_declaration;
/* An event marks a boundary between jobs, never a user-provided fence.
 * Epoch zero disables the entire protocol. IDs are opaque, including 0. */
#define J19_QUERY_LIMIT 8u
enum { J19_QUERY_IDLE, J19_QUERY_NEW, J19_QUERY_PENDING, J19_QUERY_EVENT=8 };
typedef struct { j19_u32 id, state, serial; } j19_query;
typedef struct {
    j19_u32 epoch, count;
    j19_query slots[J19_QUERY_LIMIT];
} j19_queries;
/* Operates on private scratch only. A query-only poll is allowed while the
 * previous batch is running. Discard the scratch on any error. */
int j19_dp2_query_only(j19_queries *,const unsigned char *,j19_u32,j19_u32 *);
typedef struct j19_dp2_context {
    j19_u32 width, height, stream_stride;
    j19_u32 target_handle; /* zero refers to the target held at entry */
    j19_dp2_depth depth;
    j19_u32 stream_handle, stream_offset, index_handle, index_stride;
    j19_u32 shader_fvf; /* 0 = supplied by caller, UINT_MAX = explicitly unbound */
    j19_u32 declaration; /* odd runtime handle, or zero for direct FVF */
    j19_declaration declarations[J19_DECL_LIMIT];
    j19_u32 vertex_slot;
    j19_vertex_function functions[J19_VS_LIMIT];
    j19_u32 vs_constants[J19_VS_CONSTANTS][4];
    j19_u32 pixel_slot; /* 1-based index, 0 for fixed function */
    j19_shader shaders[J19_PS_LIMIT];
    j19_u32 ps_constants[J19_PS_CONSTANTS][4];
    j19_dp2_rect viewport;
    j19_dp2_state state;
    j19_dp2_extra extra;
    j19_dp2_transforms transforms;
    j19_dp2_texture texture;
    j19_queries queries;
} j19_dp2_context;

/* Context snapshots are now several KiB. Force an inline integer copy
 * on x86 without importing a CRT helper or spilling a context to stack. */
static inline void j19_dp2_copy_context(j19_dp2_context *dst,const j19_dp2_context *src)
{
#if defined(J19_KERNEL) && defined(__clang__)
    __builtin_memcpy_inline(dst,src,sizeof *dst);
#else
    unsigned char *d=(unsigned char *)dst;
    const unsigned char *s=(const unsigned char *)src;
    for (unsigned i=0;i<sizeof *dst;i++) d[i]=s[i];
#endif
}

typedef struct j19_dp2_draw {
    j19_dp2_triangle triangle;
    j19_dp2_extra extra;
    j19_dp2_rect viewport;
    j19_u32 vertex_offsets[3]; /* source byte offsets */
    j19_u32 edge_flags;        /* D3DTRIFLAG_EDGEENABLE1/2/3 */
    j19_dp2_transforms transforms; /* independent snapshot, vertices unchanged */
    j19_dp2_texture texture;
    j19_u32 vertex_mode,vs_values[16]; /* output order, independent of fixed-function WVP */
    j19_u32 ps_values[J19_PS_UNIFORMS][4]; /* referenced constants, ascending order */
    j19_ps pixel; /* immutable per-draw IR, zero count for fixed function */
    j19_u32 uv[3][2]; /* little-endian IEEE-754 bits, TEX1 only */
} j19_dp2_draw;

typedef struct j19_dp2_clear {
    j19_u32 argb;
    j19_dp2_rect rect;         /* validated, nonempty target rectangle */
    j19_u32 planes,depth;      /* color=1, Z=2. Depth is binary32 bits. */
} j19_dp2_clear;

typedef struct j19_dp2_blt {
    j19_u32 source,filter;
    j19_dp2_rect from,to;
} j19_dp2_blt;
enum j19_dp2_kind { J19_DP2_DRAW = 1, J19_DP2_CLEAR = 2,
                    J19_DP2_BLT = 3, J19_DP2_COLORFILL = 4,
                    J19_DP2_SURFACEBLT = 5, J19_DP2_TEXBLT = 6 };
typedef struct j19_dp2_event {
    j19_u32 kind, command_offset, target_handle;
    j19_dp2_depth depth;
    union {
        j19_dp2_draw draw;
        j19_dp2_clear clear;
        j19_dp2_blt blt;
    } data;
} j19_dp2_event;

/* Initialize once per logical context. Render target sizes are trusted inputs.
 * Initial viewport = target, transforms = identity, other state unknown.
 * No vertex data is held. */
int j19_dp2_init(j19_dp2_context *ctx, j19_u32 width, j19_u32 height);

/* Same input contract as j19_dp2_decode. Use a private, initialized context,
 * disjoint from the other arguments. Do not share it across concurrent calls.
 * Capacity counts events. On any rejection, context and events stay untouched.
 * On success, retain ctx for subsequent calls, including state-only updates. */
int j19_dp2_decode_events(j19_dp2_context *ctx,
                          const unsigned char *commands, j19_u32 command_bytes,
                          const unsigned char *vertices, j19_u32 vertex_bytes,
                          j19_u32 fvf, j19_dp2_event *out, j19_u32 capacity,
                          j19_u32 *written, j19_u32 *offset);

/* Private immutable copies, valid for both passes. A null data pointer
 * marks a temporarily locked or unavailable buffer. Only handles persist. */
enum { J19_VERTEX_BUFFER=1, J19_INDEX_BUFFER=2, J19_BUFFER_LIMIT=8 };
typedef struct j19_dp2_buffer {
    j19_u32 handle, kind, bytes;
    const unsigned char *data;
} j19_dp2_buffer;
int j19_dp2_decode_streams(j19_dp2_context *,const unsigned char *,j19_u32,
                           const unsigned char *,j19_u32,j19_u32,
                           const j19_dp2_buffer *,j19_u32,
                           j19_dp2_event *,j19_u32,j19_u32 *,j19_u32 *);

/* A target handle is local to the same client as the buffer views. Width
 * and height are private, verified allocation metadata. No GPU addresses.
 * A successful call can rebase target_handle to zero once the owner has
 * retained the final target. Each event names its own destination. */
enum { J19_TARGET_RENDER=0, J19_TARGET_DEPTH, J19_TARGET_IMAGE, J19_TARGET_SYSTEM };
#define J19_TARGET_LIMIT 16u /* includes source-only system-memory registrations */
typedef struct j19_dp2_target {
    j19_u32 handle, width, height, busy, role;
} j19_dp2_target;
typedef struct j19_dp2_resources {
    const j19_dp2_buffer *buffers;
    j19_u32 buffer_count;
    const j19_dp2_target *targets;
    j19_u32 target_count;
} j19_dp2_resources;
int j19_dp2_decode_resources(j19_dp2_context *,const unsigned char *,j19_u32,
                             const unsigned char *,j19_u32,j19_u32,
                             const j19_dp2_resources *,j19_dp2_event *,
                             j19_u32,j19_u32 *,j19_u32 *);

/* Driver-private compact form, for solid triangles only. Each group holds
 * one shared state from a single DP2 command and at most 2 KiB of packed VF
 * data. The first triangle (or one clear) is a normal event. The remaining
 * triangles have no user addresses, render state or GPU commands. */
enum { J19_GROUP_BYTES=2048, J19_GROUP_MAX=J19_GROUP_BYTES/(3*16) };
typedef struct j19_dp2_payload {
    j19_dp2_vertex v[3];
    j19_u32 uv[3][2];
} j19_dp2_payload;
typedef struct j19_dp2_group {
    j19_dp2_event first;
    j19_u32 triangles; /* 0 for a clear or transfer */
    j19_dp2_payload more[J19_GROUP_MAX-1];
} j19_dp2_group;
/* Kernel entry. next must be a separate preallocated scratch area.
 * Original state is read-only. Only use next after J19_DP2_OK. */
int j19_dp2_plan(const j19_dp2_context *,j19_dp2_context *,const unsigned char *,j19_u32,
                 const unsigned char *,j19_u32,j19_u32,const j19_dp2_resources *,
                 j19_dp2_group *,j19_u32,j19_u32 *,j19_u32 *);
int j19_dp2_decode_groups(j19_dp2_context *,const unsigned char *,j19_u32,
                          const unsigned char *,j19_u32,j19_u32,
                          const j19_dp2_resources *,j19_dp2_group *,
                          j19_u32,j19_u32 *,j19_u32 *);
#endif

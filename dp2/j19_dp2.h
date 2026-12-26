#ifndef J19_DP2_H
#define J19_DP2_H

/* XP DP2 subset. Pure decoding with no DDI pointers or GPU access. */
#include <limits.h>
#if CHAR_BIT != 8 || UINT_MAX != 0xffffffffu
#error Requires 8-bit bytes and 32-bit unsigned int.
#endif

typedef unsigned int j19_u32;
#define J19_XYZ_DIFFUSE    0x042u
#define J19_XYZRHW_DIFFUSE 0x044u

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
    J19_DP2_VERTEX_RANGE, J19_DP2_CAPACITY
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
#define J19_EDGE_ALL              0x700u

typedef struct j19_dp2_extra {
    j19_u32 known; /* Independent of j19_dp2_state.known. */
    j19_u32 fillmode, shademode, zwriteenable, zfunc, alphablendenable, colorwriteenable;
    j19_u32 srcblend, destblend, blendop;
} j19_dp2_extra;

typedef struct j19_dp2_rect {
    j19_u32 left, top, right, bottom; /* half open */
} j19_dp2_rect;

#define J19_HAS_WORLD      0x01u
#define J19_HAS_VIEW       0x02u
#define J19_HAS_PROJECTION 0x04u

typedef struct j19_dp2_transforms {
    /* Bit set only for an explicit SETTRANSFORM. Each initial matrix is
     * identity. D3DMATRIX row-major IEEE-754 binary32 bits, no FP access. */
    j19_u32 known;
    j19_u32 world[16], view[16], projection[16];
} j19_dp2_transforms;

typedef struct j19_dp2_context {
    j19_u32 width, height, stream_stride;
    j19_u32 shader_fvf; /* 0 = supplied by caller, UINT_MAX = explicitly unbound */
    j19_dp2_rect viewport;
    j19_dp2_state state;
    j19_dp2_extra extra;
    j19_dp2_transforms transforms;
} j19_dp2_context;

typedef struct j19_dp2_draw {
    j19_dp2_triangle triangle;
    j19_dp2_extra extra;
    j19_dp2_rect viewport;
    j19_u32 vertex_offsets[3]; /* source byte offsets */
    j19_u32 edge_flags;        /* D3DTRIFLAG_EDGEENABLE1/2/3 */
    j19_dp2_transforms transforms; /* independent snapshot, vertices unchanged */
} j19_dp2_draw;

typedef struct j19_dp2_clear {
    j19_u32 argb;
    j19_dp2_rect rect;         /* validated, nonempty target rectangle */
} j19_dp2_clear;

enum j19_dp2_kind { J19_DP2_DRAW = 1, J19_DP2_CLEAR = 2 };
typedef struct j19_dp2_event {
    j19_u32 kind, command_offset;
    union {
        j19_dp2_draw draw;
        j19_dp2_clear clear;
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
#endif

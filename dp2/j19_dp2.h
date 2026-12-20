#ifndef J19_DP2_H
#define J19_DP2_H

/* Offline DP2 subset. No DDI callbacks, driver registration or GPU work. */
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
#endif

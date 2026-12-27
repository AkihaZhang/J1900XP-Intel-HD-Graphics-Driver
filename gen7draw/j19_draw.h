#ifndef J19_DRAW_H
#define J19_DRAW_H

#include "../dp2/j19_dp2.h"

/* Offline Gen7 / Valleyview vertex-fetch and primitive command fragments.
 * No render state, no payload upload, no command submission. */
#define J19_DRAW_DWORDS 17u
#define J19_DRAW_STRIDE 16u
#define J19_DRAW_VERTEX_BYTES (3u * J19_DRAW_STRIDE)

typedef struct j19_draw_region {
    j19_u32 gpu_base;     /* Trusted linear allocation, 4 KiB aligned. */
    j19_u32 mapped_bytes; /* Length of that allocation in whole pages. */
    j19_u32 gtt_bytes;    /* Exclusive GPU address limit, <= 2 GiB. */
    j19_u32 byte_offset;  /* Trusted 16-byte aligned slice inside allocation. */
} j19_draw_region;

typedef struct j19_draw_fragment {
    j19_u32 dw[J19_DRAW_DWORDS]; /* Numeric words. Not a complete batch. */
    unsigned char vertices[J19_DRAW_VERTEX_BYTES]; /* Separate upload data. */
} j19_draw_fragment;

enum j19_draw_status {
    J19_DRAW_OK, J19_DRAW_ARGUMENT, J19_DRAW_CAPACITY, J19_DRAW_RANGE,
    J19_DRAW_FORMAT, J19_DRAW_VERTEX
};

/* Inputs must be immutable driver-private snapshots, disjoint from the
 * writable, aligned output object. Capacity in bytes covers the whole object.
 * Never accept region fields from user mode, DP2, BARs or VBE. The caller
 * must guarantee ownership, pinning, protection and backing. The checks here
 * only prove numeric containment. Error leaves the output object unchanged.
 * This function deliberately does not resolve or apply DP2 render state. */
int j19_draw_encode(const j19_dp2_triangle *triangle,
                    const j19_draw_region *region,
                    j19_draw_fragment *out, j19_u32 capacity_bytes);
/* Extra two words are a third VF element (R32G32_FLOAT). */
enum { J19_TEX_STRIDE=24, J19_TEX_WORDS=19, J19_TEX_BYTES=3*J19_TEX_STRIDE };
typedef struct {
    j19_u32 dw[J19_TEX_WORDS];
    unsigned char vertices[J19_TEX_BYTES];
} j19_textured_fragment;
int j19_draw_textured(const j19_dp2_draw *, const j19_draw_region *,
                      j19_textured_fragment *, j19_u32 capacity_bytes);
/* Three screen-space float4 positions with packed diffuse and optional UV.
 * Keep the old XYZ output types and sizes unchanged. */
enum { J19_RHW_BYTES=3*28 };
typedef struct {
    j19_u32 dw[J19_TEX_WORDS];
    unsigned char vertices[J19_RHW_BYTES];
} j19_screen_fragment;
int j19_draw_screen(const j19_dp2_draw *,const j19_draw_region *,
                    j19_screen_fragment *,j19_u32 capacity_bytes);
int j19_draw_more(j19_u32 fvf,const j19_dp2_payload *more,j19_u32 count,
                  unsigned char *out,j19_u32 bytes);
#endif

#ifndef J19_BLT_H
#define J19_BLT_H

/* Valleyview / Gen7. Driver-private packet encoding, no device I/O.
 * Never expose the surface, output or raw packets through an escape or IOCTL.
 * C89-compatible, including old DDKs without <stdint.h>. */
#include <limits.h>
#if CHAR_BIT != 8 || UINT_MAX != 0xffffffffu
#error The BLT encoder requires an unsigned int of exactly 32 bits.
#endif

typedef unsigned int j19_blt_u32;
#define J19_BLT_LINEAR_XRGB8888 1u
#define J19_BLT_LINEAR_RGB565 16u
#define J19_BLT_FILL_DWORDS 6u
#define J19_BLT_COPY_DWORDS 8u
#define J19_BLT_KEY_DWORDS 10u

/* The caller MUST own the pinned, non-aliased surface and verify that the
 * blitter's address space resolves the whole mapping to that surface only.
 * These fields must be stable and from trusted driver state, never from a
 * request. gpu_base is a GPU offset, not a CPU pointer or PCI BAR address. */
typedef struct j19_blt_surface {
    j19_blt_u32 gpu_base;
    j19_blt_u32 mapped_bytes;
    j19_blt_u32 gtt_bytes;  /* exclusive upper limit for this address space */
    j19_blt_u32 width;
    j19_blt_u32 height;
    j19_blt_u32 pitch_bytes;
    j19_blt_u32 format;
} j19_blt_surface;

typedef struct j19_blt_rect {
    j19_blt_u32 x, y, width, height; /* pixels, top-left inclusive */
} j19_blt_rect;

/* Returns the exact DWORD count, or zero on rejection without writing out.
 * Use only the returned number of words, never reuse a rejected buffer.
 * out is private aligned scratch storage, not a mapping of a GPU ring.
 * The fill value is a packed native pixel, not a Windows COLORREF.
 * Writes all pixel bytes, including X for XRGB8888. Copy permits overlap within this FB. */
j19_blt_u32 j19_blt_fill(const j19_blt_surface *fb, j19_blt_rect dst,
                         j19_blt_u32 pixel, j19_blt_u32 *out,
                         j19_blt_u32 capacity_dwords);
j19_blt_u32 j19_blt_copy(const j19_blt_surface *fb, j19_blt_rect dst,
                         j19_blt_u32 sx, j19_blt_u32 sy, j19_blt_u32 *out,
                         j19_blt_u32 capacity_dwords);
/* Distinct allocations only. Caller must exclude physical aliases. */
j19_blt_u32 j19_blt_transfer(const j19_blt_surface *fb, j19_blt_rect dst,
                             const j19_blt_surface *src, j19_blt_u32 sx,
                             j19_blt_u32 sy, j19_blt_u32 *out,
                             j19_blt_u32 capacity_dwords);
/* One exact RGB source key. X is ignored on XRGB. Identical surface
 * pointers select an overlapping self-copy, otherwise grants are distinct. */
j19_blt_u32 j19_blt_key(const j19_blt_surface *,j19_blt_rect,
                        const j19_blt_surface *,j19_blt_u32,j19_blt_u32,
                        j19_blt_u32,j19_blt_u32 *,j19_blt_u32);
#endif

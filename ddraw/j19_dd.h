#ifndef J19_DD_H
#define J19_DD_H
#include "../gtt/j19_gtt.h"
#include "../gen7/j19_blt.h"

/* Trusted driver-private snapshots only. Do not expose handles to clients.
 * This is NOT DD_BLTDATA or a registered driver callback. */
typedef struct j19_dd_surface {
    j19_gtt_handle handle;
    unsigned width, height, pitch, format;
} j19_dd_surface;
typedef struct j19_dd_rect { unsigned left,top,right,bottom; } j19_dd_rect;

enum { J19_DD_FILL=1, J19_DD_COPY=2, J19_DD_KEY=3 };
/* Source and from must both be null for fill. No stretch, blending, clipping,
 * format conversion, system surfaces or user-provided ROPs. Color is a
 * fill pixel, zero for copy, or an exact RGB source key for J19_DD_KEY. */
unsigned j19_dd_encode(const j19_gtt_arena *arena, unsigned op,
                       const j19_dd_surface *dst, const j19_dd_rect *to,
                       const j19_dd_surface *src, const j19_dd_rect *from,
                       unsigned color, unsigned *out, unsigned dwords);
#endif

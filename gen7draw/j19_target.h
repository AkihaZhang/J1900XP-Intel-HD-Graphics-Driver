#ifndef J19_TARGET_H
#define J19_TARGET_H
#include "../dp2/j19_dp2.h"
#include "../gtt/j19_gtt.h"

/* State fragments only, for one 2D B8G8R8A8_UNORM render target at LOD 0.
 * The caller must hold distinct, pinned allocations and use the same state
 * page as the surface and dynamic state base. No STATE_BASE_ADDRESS emitted.
 * Positions are byte offsets within that page. The first 64 bytes stay zero. */
typedef struct j19_target_fragment {
    j19_u32 page[80];   /* 0x40 RT, 0x80 PS BT, 0xc0 SF, 0x100 CC, 0x120 scissor */
    j19_u32 pointers[12];
    j19_u32 state_base;
} j19_target_fragment;
int j19_target_encode(const j19_gtt_arena *arena, j19_gtt_handle target,
                      j19_gtt_handle states, j19_u32 width, j19_u32 height,
                      j19_u32 pitch, const j19_dp2_rect *vp,
                      j19_target_fragment *out, j19_u32 capacity);
#endif

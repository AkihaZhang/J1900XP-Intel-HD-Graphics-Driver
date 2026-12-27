#ifndef J19_TARGET_H
#define J19_TARGET_H
#include "../dp2/j19_dp2.h"
#include "../gtt/j19_gtt.h"

/* Encode exactly n / 2 without touching the host FPU in XP kernel mode.
 * Called with n <= 32768. All half-integers in this range are exact. */
static inline j19_u32 j19_half(j19_u32 n)
{
    j19_u32 e=126;
    if (!n) return 0;
    while (!(n & 0x800000u)) { n <<= 1; e--; }
    return ((e+23u)<<23) | (n & 0x7fffffu);
}

/* State fragments only, for one linear 2D target at LOD 0.
 * 4 bytes = B8G8R8A8_UNORM, 2 bytes = B5G6R5_UNORM.
 * The caller must hold distinct, pinned allocations and use the same state
 * page as the surface and dynamic state base. No STATE_BASE_ADDRESS emitted.
 * Positions are byte offsets within that page. The first 64 bytes stay zero. */
typedef struct j19_target_fragment {
    j19_u32 page[80];   /* 0x40 RT, 0x80 PS BT, 0xc0 SF, 0x100 CC, 0x120 scissor */
    j19_u32 pointers[12];
    j19_u32 state_base;
} j19_target_fragment;
int j19_target_color(const j19_gtt_arena *arena, j19_gtt_handle target,
                     j19_gtt_handle states, j19_u32 width, j19_u32 height,
                     j19_u32 pitch, j19_u32 bpp, const j19_dp2_rect *vp,
                     j19_target_fragment *out, j19_u32 capacity);
/* Original 32-bit entry point. */
int j19_target_encode(const j19_gtt_arena *arena, j19_gtt_handle target,
                      j19_gtt_handle states, j19_u32 width, j19_u32 height,
                      j19_u32 pitch, const j19_dp2_rect *vp,
                      j19_target_fragment *out, j19_u32 capacity);
#endif

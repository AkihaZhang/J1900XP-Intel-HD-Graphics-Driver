#ifndef J19_PIPE_H
#define J19_PIPE_H

#include "../gen7draw/j19_target.h"
#include "../gen7draw/j19_draw.h"
#include "../ddraw/j19_dd.h"

/* VLV, 1x, one B8G8R8A8 target, XYZ + diffuse, no depth or texturing.
 * One private page, immutable until completion. Constants may be relative
 * to DYNAMIC_STATE_BASE or absolute according to INSTPM. Never guess. */
enum j19_constant_mode { J19_CONSTANT_RELATIVE=1, J19_CONSTANT_ABSOLUTE=2 };
enum {
    J19_BLEND=0x140, J19_DEPTH=0x180, J19_CC=0x1c0, J19_MATRIX=0x200,
    J19_VS=0x300, J19_PS=0x440, J19_VB=0x600, J19_PIPE_WORDS=90
};
typedef struct j19_pipe_fragment {
    unsigned page[1024];
    unsigned dw[J19_PIPE_WORDS];
    unsigned base;
} j19_pipe_fragment;

/* The input is a trusted, isolated decoded event, NOT DP2 memory. A
 * successful fragment still requires pipeline selection, base addresses,
 * URB allocation, disabled stages and synchronization by the owner. */
int j19_pipe_encode(const j19_gtt_arena *arena,const j19_dd_surface *rt,
                    j19_gtt_handle page, unsigned constant_mode,
                    const j19_dp2_draw *draw,j19_pipe_fragment *out,unsigned bytes);
#endif

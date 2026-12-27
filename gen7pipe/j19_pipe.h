#ifndef J19_PIPE_H
#define J19_PIPE_H

#include "../gen7draw/j19_target.h"
#include "../gen7draw/j19_draw.h"
#include "../ddraw/j19_dd.h"

/* VLV, 1x, one B8G8R8A8 target, XYZ or XYZRHW + diffuse, optional TEX1. No depth.
 * One private page, immutable until completion. Constants may be relative
 * to DYNAMIC_STATE_BASE or absolute according to INSTPM. Never guess. */
enum j19_constant_mode { J19_CONSTANT_RELATIVE=1, J19_CONSTANT_ABSOLUTE=2 };
enum {
    J19_BLEND=0x140, J19_DEPTH=0x180, J19_CC=0x1c0, J19_MATRIX=0x200,
    J19_VS=0x300, J19_PS=0x440, J19_VB=0x600, J19_TEXTURE=0x700, J19_SAMPLER=0x740,
    J19_GROUP_VB=0x800, J19_PIPE_DIFFUSE=90, J19_PIPE_WORDS=92
};
typedef struct j19_pipe_fragment {
    unsigned page[1024];
    unsigned dw[J19_PIPE_WORDS];
    unsigned base, count;
} j19_pipe_fragment;

typedef struct j19_texture {
    j19_dd_surface image;
    unsigned alpha;
} j19_texture;

/* The input is a trusted, isolated decoded event, NOT DP2 memory. A
 * successful fragment still requires pipeline selection, base addresses,
 * URB allocation, disabled stages and synchronization by the owner. */
int j19_pipe_encode(const j19_gtt_arena *arena,const j19_dd_surface *rt,
                    j19_gtt_handle page, unsigned constant_mode,
                    const j19_dp2_draw *draw,j19_pipe_fragment *out,unsigned bytes);
int j19_pipe_with_texture(const j19_gtt_arena *,const j19_dd_surface *,
                          const j19_texture *,j19_gtt_handle,unsigned constant_mode,
                          const j19_dp2_draw *,j19_pipe_fragment *,unsigned bytes);
int j19_pipe_group(const j19_gtt_arena *,const j19_dd_surface *,const j19_texture *,
                   j19_gtt_handle,unsigned,const j19_dp2_group *,j19_pipe_fragment *,unsigned);
#endif

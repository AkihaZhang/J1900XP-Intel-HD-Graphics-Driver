#ifndef J19_ENGINE_H
#define J19_ENGINE_H
#include "../gen7pipe/j19_pipe.h"

/* Typed workload, never an IOCTL. The only writer is the driver. All
 * residency, access and ordering guarantees belong to a serialized owner.
 * No ring addresses, PTEs or MMIO are written here. */
enum { J19_RCS=1, J19_BCS=2, J19_INLINE=14, J19_BATCH_WORDS=256,
       J19_DRAW_PAGES=3, J19_DRAW_STORAGE=J19_DRAW_PAGES*4096 };
typedef struct j19_job {
    unsigned engine, address, serial, epoch, length;
    unsigned ring[J19_INLINE];
} j19_job;
typedef struct j19_batch {
    j19_pipe_fragment pipe;
    unsigned dw[J19_BATCH_WORDS], count;
} j19_batch;

/* The first page holds state, the second the commands. Leave one additional
 * zeroed resident page for RenderCS over-fetch (VLV PRM vol 2b p.450).
 * The guard pages are OUTSIDE this 12 KiB allocation. Status is a separate
 * writable allocation. Reprogramming URB requires >=16 KiB of usable URB. */
int j19_engine_render(const j19_gtt_arena *,const j19_dd_surface *,
                      j19_gtt_handle storage,j19_gtt_handle status,
                      unsigned mode,unsigned urb_kb,unsigned serial,
                      const j19_dp2_draw *,const j19_texture *,j19_batch *,j19_job *);
int j19_engine_group(const j19_gtt_arena *,const j19_dd_surface *,
                     j19_gtt_handle storage,j19_gtt_handle status,
                     unsigned mode,unsigned urb_kb,unsigned serial,
                     const j19_dp2_group *,const j19_texture *,const j19_dd_surface *depth,
                     j19_batch *,j19_job *);
/* A private textured quad for a non-aliasing SRCCOPY. Destination and
 * source carry native 32-bit pixels. Linear is limited to a full level. */
int j19_engine_stretch(j19_dp2_group *,const j19_dd_surface *,const j19_dd_rect *,
                       const j19_dd_surface *,const j19_dd_rect *,unsigned linear);
/* Convert a validated clear to a private two-triangle depth pass. */
int j19_engine_depth_clear(j19_dp2_group *);
int j19_engine_blt(const j19_gtt_arena *,const j19_dd_surface *,const j19_dd_rect *,
                   const j19_dd_surface *,const j19_dd_rect *,unsigned color,
                   j19_gtt_handle status,unsigned serial,j19_job *);
int j19_engine_blt_op(const j19_gtt_arena *,unsigned,const j19_dd_surface *,const j19_dd_rect *,
                      const j19_dd_surface *,const j19_dd_rect *,unsigned,
                      j19_gtt_handle,unsigned,j19_job *);

/* Transcribe only typed, previously accepted private state. Requires a
 * CPU-only scratch buffer. Does not publish to a device. */
int j19_engine_image(const j19_gtt_arena *,j19_gtt_handle storage,
                     const j19_batch *,const j19_job *,unsigned *,unsigned bytes);
#endif

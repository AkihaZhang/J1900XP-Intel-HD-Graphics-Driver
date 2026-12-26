#ifndef J19_SUBMIT_H
#define J19_SUBMIT_H

#include "../gen7/j19_blt.h"

/* CPU model only, single owner, never DMA or MMIO. The caller must keep this
 * object private, outside small kernel stacks and separate from all buffers. */
#define J19_RING_WORDS 1024u
typedef j19_blt_u32 j19_word;
typedef struct { j19_word seq, epoch; } j19_fence;
enum j19_q_result {
    J19_Q_OK = 0, J19_Q_BAD, J19_Q_FULL, J19_Q_PENDING, J19_Q_STALE,
    J19_Q_TIMEOUT, J19_Q_CORRUPT, J19_Q_LIMIT, J19_Q_IDLE
};
typedef struct {
    j19_blt_surface fb;
    j19_word ring_base, status_base, timeout_ms, last_progress_ms;
    j19_word head, tail; /* DWORD indices */
    j19_word sent, completed, epoch, fault;
    j19_word ring[J19_RING_WORDS];
    j19_blt_surface source;
    j19_word source_bound;
    /* Private operation kind at each possible QWord-aligned job start.
     * Keep same-surface and distinct-surface copies separate on replay. */
    unsigned char jobs[J19_RING_WORDS / 2u];
} j19_queue;

/* Return J19_Q_OK on success. All addresses are synthetic GPU offsets.
 * Reserve separate 4 KiB pages for the ring and the status write. */
int j19_submit_init(j19_queue *q, const j19_blt_surface *fb, j19_word ring_base,
                    j19_word status_base, j19_word timeout_ms);
int j19_submit_fill(j19_queue *q, j19_blt_rect dst, j19_word color,
                    j19_word now_ms, j19_fence *out);
int j19_submit_copy(j19_queue *q, j19_blt_rect dst, j19_word sx, j19_word sy,
                    j19_word now_ms, j19_fence *out);
/* Bind a distinct same-format source by value only when idle. Any queued
 * work returns PENDING. Recover drops the source as well as pending work. */
int j19_submit_set_source(j19_queue *q, const j19_blt_surface *source);
int j19_submit_transfer(j19_queue *q, j19_blt_rect dst, j19_word sx, j19_word sy,
                        j19_word now_ms, j19_fence *out);
int j19_submit_key(j19_queue *,j19_blt_rect,j19_word sx,j19_word sy,
                   j19_word key,j19_word external,j19_word now_ms,j19_fence *);
int j19_submit_poll(j19_queue *q, j19_fence fence, j19_word now_ms);
/* Execute at most one entry into private CPU scratch. pitch * height bytes
 * must fit in pixel_bytes. Never pass video memory or a user address. */
int j19_submit_step(j19_queue *q, j19_word now_ms, j19_word *pixels,
                    j19_word pixel_bytes);
/* Disjoint private buffers. RGB565 uses two little-endian bytes per pixel.
 * Missing/short/overlapping buffers return BAD without consuming work.
 * The existing step() can run fills and self copies, never transfers. */
int j19_submit_step_pair(j19_queue *q, j19_word now_ms,
                         j19_word *dst_pixels, j19_word dst_bytes,
                         const j19_word *src_pixels, j19_word src_bytes);
/* Drop every pending entry and invalidate all fences. No hardware reset. */
int j19_submit_recover(j19_queue *q);
#endif

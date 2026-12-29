#pragma once
#include "j19_d3d.h"
#include "../engine/j19_window.h"

/* Privileged nonpaged objects only. No DDI, escape or IOCTL may supply
 * any part of this interface. Serialize ALL entries, including teardown. */
typedef struct {
    /* With bpp=2, urb_kb=0 selects BCS only. A valid URB also enables
     * private DD point stretches, never D3D callbacks. */
    unsigned width,height,pitch,bpp,budget,timeout_ms,constant_mode,urb_kb;
} j19_config;
typedef struct {
    unsigned epoch,ring[2],hwsp[2]; /* trusted engine initialization only */
} j19_layout;
typedef struct {
    void *cookie;
    /* A separate, page-aligned, private nonpaged area the size of the DMA
     * grant. These are distinct *physical* pages. Only the requested slice
     * may be aliased during a successful lock. Never map the DMA grant. */
    unsigned char *stage;
    unsigned bytes;
    unsigned (*process)(void *);
    unsigned (*milliseconds)(void *);
    /* Validate process lifetime and base against the runtime. Return the
     * user address of the mapping or zero with NO alias on failure. hide
     * must synchronously revoke it, even during process exit or teardown. */
    ULONG_PTR (*expose)(void *,unsigned pid,ULONG_PTR base,unsigned offset,
                        unsigned length,DWORD flags);
    BOOL (*hide)(void *,unsigned pid,unsigned offset,unsigned length);
    /* Trusted immutable capture. Must be stable until the DDI returns. */
    const unsigned char *(*capture)(void *,unsigned pid,unsigned kind,
                                     const void *token,unsigned start,unsigned size);
    /* Resolve the live local-object handle and process, recheck the
     * registered metadata, then capture only the rectangle into stable
     * tightly packed private rows. No user aliases or borrowed runtime data.
     * The copy is consumed before returning to the next platform call. */
    const unsigned char *(*snapshot)(void *,const j19_system *,const j19_dp2_rect *);
    /* Recheck the live destination, current process and writable range.
     * Copy exactly the private packed rows synchronously, or fail. Neither
     * service may retain the buffer or expose it to a user mapping. */
    BOOL (*store)(void *,const j19_system *,const j19_dp2_rect *,const unsigned char *);
    /* A single bounded event wait. Never fabricate completion. */
    BOOL (*wait)(void *,unsigned engine,unsigned remaining_ms);
    /* Idempotent stop. Retain the leases and keep BAR access valid until
     * j19_owner_close succeeds, even after a failure. */
    BOOL (*stop)(void *,unsigned epoch);
    /* Optional query responses. Resolve only a live runtime command
     * surface owned by this PID. Probe (NULL,0) returns available bytes
     * from offset, independent of input length. Before copying, revalidate
     * the same identity, process, range and write permission. Return bytes
     * synchronously, zero on failure. Never write the immutable capture. */
    unsigned (*reply)(void *,unsigned pid,const void *token,unsigned offset,
                      const void *data,unsigned bytes);
} j19_platform;

typedef struct {
    j19_dd_rect rect;
    unsigned flags,exposed;
} j19_lock;
typedef struct {
    j19_device device; /* first, private dispatch cookie */
    j19_render render;
    j19_window window;
    j19_platform host;
    j19_lock locks[J19_SURFACES];
    j19_pool *pool;
    j19_link *link;
    j19_gtt_handle boot[5];
    unsigned count,prepared,closed;
} j19_owner;

/* Caller supplies a fresh zeroed owner, an exclusive pool containing only
 * the scratch block and a scratch-backed GGTT grant. Only publish the link
 * AFTER trusted platform initialization of both fresh, empty engines.
 * Close is required even on partial prepare/connect failure. Keep scratch
 * and its translations outside the owner's lifetime. */
BOOL j19_owner_prepare(j19_owner *,j19_pool *,const j19_aperture *,j19_gtt_handle,
                       const j19_platform *,const j19_config *,j19_layout *);
BOOL j19_owner_connect(j19_owner *,j19_link *);
BOOL j19_owner_close(j19_owner *);

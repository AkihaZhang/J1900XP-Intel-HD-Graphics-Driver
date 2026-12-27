#pragma once
#include "j19_hal.h"
#include "../gen7pipe/j19_pipe.h"

/* One serialized adapter. A backend provides this separately allocated
 * private scratch; never allocate the submission on an XP kernel stack. */
enum { J19_COMMANDS=1, J19_VERTICES=2, J19_UM_VERTICES=3, J19_CLEAR_RECTS=4 };
typedef struct {
    unsigned kind;
    j19_batch batch; /* RCS only */
    j19_job job;
    unsigned target_slot;
} j19_plan;
/* Association only. The identity values are opaque, never dereference a
 * saved runtime pointer. The OS must validate and copy at upload time. */
typedef struct {
    DD_DIRECTDRAW_LOCAL *client;
    unsigned id,owner,caps,width,height,pitch,alpha;
    ULONG_PTR local,global,token;
} j19_system;
typedef struct j19_render {
    /* Resolve a token to a trusted immutable copy. Never use it as an address.
     * All returned copies must stay stable until the callback returns. */
    const unsigned char *(*capture)(j19_device *,unsigned,const void *,unsigned,unsigned);
    /* Last complete private copy, zero at creation. Capture on Unlock
     * after revoking any writable alias. Stable for both decode passes. */
    const unsigned char *(*buffer)(j19_device *,j19_surface *);
    /* Allocate read-only, distinct, bound and pinned state pages. */
    BOOL (*acquire)(j19_device *,j19_gtt_handle *);
    BOOL (*release)(j19_device *,j19_gtt_handle);
    /* On success, fill the private read-only staging allocation before
     * PTE installation. Return a live handle even on a post-allocation
     * failure so a stop can recover it. Zero handle means no allocation. */
    HRESULT (*upload)(j19_device *,const j19_system *,const j19_dp2_rect *,j19_dd_surface *);
    BOOL (*release_upload)(j19_device *,j19_gtt_handle);
    /* Materialize every batch before the first tail write. Never post here. */
    HRESULT (*prepare)(j19_device *,const j19_plan *,unsigned);
    unsigned mode, urb_kb, count, pages, uploads;
    j19_system system[J19_SURFACES];
    j19_gtt_handle sources[J19_EVENTS];
    j19_context contexts[J19_CONTEXTS];
    /* Decode scratch is private to the serialized callback. The views
     * expire at the end of decoding. No batch stores a borrowed pointer. */
    j19_dp2_context next;
    j19_dp2_buffer views[J19_SURFACES];
    j19_dp2_target targets[J19_TARGET_LIMIT];
    j19_gtt_handle state[J19_EVENTS];
    j19_dp2_group groups[J19_EVENTS];
    j19_plan plan[J19_EVENTS];
} j19_render;

BOOL j19_d3d_available(j19_device *);
BOOL j19_d3d_attach(j19_device *);
void j19_d3d_forget(j19_device *,j19_surface *);
void j19_d3d_detach(j19_device *);
void j19_d3d_info(DD_HALINFO *);
BOOL j19_d3d_retire(j19_device *);
HRESULT j19_d3d_stretch(j19_device *,j19_surface *,const j19_dd_rect *,
                        j19_surface *,const j19_dd_rect *);

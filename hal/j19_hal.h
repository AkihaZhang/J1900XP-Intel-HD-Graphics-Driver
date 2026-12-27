#pragma once
#include <windef.h>
#include <wingdi.h>
#include <winddi.h>
#include "../ddraw/j19_dd.h"
#include "../dp2/j19_dp2.h"
#include "../engine/j19_flow.h"
#include "../gtt/j19_resident.h"

/* Serialized per-adapter owner. These objects are NEVER passed to clients.
 * All bindings come from a trusted backend. The GDI driver has none yet. */
#define J19_SURFACES 8u
#define J19_CONTEXTS 4u
#define J19_EVENTS 16u
typedef struct j19_device j19_device;
typedef struct { j19_device *device; } j19_link;
typedef struct {
    j19_dd_surface image;
    unsigned offset, bytes;        /* process aperture offset, NOT a pointer */
    unsigned serial, owner, caps, alpha, locked, refs;
    unsigned key_valid, source_key, backed;
    DD_DIRECTDRAW_GLOBAL *dd;
    DD_SURFACE_LOCAL *local;
    DD_SURFACE_GLOBAL *global;
    DD_DIRECTDRAW_LOCAL *client;
    unsigned runtime_id, buffer_kind;
} j19_surface;

typedef struct {
    unsigned serial, owner;
    DD_DIRECTDRAW_GLOBAL *dd;
    DD_DIRECTDRAW_LOCAL *client;
    j19_surface *target,*depth;
    j19_dp2_context dp2;
} j19_context;

typedef struct {
    /* Only read from the current OS process / private adapter state. */
    unsigned (*process)(j19_device *);
    /* Acquire a bound, pinned, zeroed allocation of at least bytes.
     * Do not install PTEs. HAL manages the additional residency pin.
     * On failure roll back completely. On release invalidate CPU aliases. */
    BOOL (*allocate)(j19_device *,j19_surface *);
    /* A failed release or unmap retains ownership for a later stop retry.
     * The implementation must tolerate retry after a partial teardown. */
    BOOL (*release)(j19_device *,j19_surface *);
    /* Validate process and mapping lifetime. Return surface start in USER
     * space or zero. Never pass a kernel address back to the runtime. */
    ULONG_PTR (*map)(j19_device *,j19_surface *,ULONG_PTR,DWORD,const j19_dd_rect *);
    BOOL (*unmap)(j19_device *,j19_surface *);
    /* Prepare private storage only. No callbacks below may publish work
     * before post(). An uncertain post quarantines the device and pins. */
    HRESULT (*blt)(j19_device *,j19_surface *,j19_surface *,const j19_job *);
    unsigned (*milliseconds)(j19_device *);
    BOOL (*post)(j19_device *,const j19_post *);
    BOOL (*sample)(j19_device *,unsigned engine,BOOL wait,j19_sample *);
    /* Stop all DMA and revoke aliases before freeing any mappings. If this
     * fails the device is quarantined and the owner retains every grant. */
    BOOL (*quiesce)(j19_device *);
} j19_backend;

/* Association only. The identity values are opaque, never dereference a
 * saved runtime pointer. The OS must validate and copy at upload time. */
typedef struct {
    DD_DIRECTDRAW_LOCAL *client;
    unsigned id,owner,caps,width,height,pitch,alpha;
    ULONG_PTR local,global,token;
} j19_system;

/* Optional, trusted system-memory operations. Allocate before installing
 * any PTE. A nonzero output handle on failure requires owner recovery. */
typedef struct {
    HRESULT (*upload)(j19_device *,const j19_system *,const j19_dp2_rect *,j19_dd_surface *);
    BOOL (*readback)(j19_device *,unsigned bytes,j19_gtt_handle *);
    HRESULT (*deliver)(j19_device *,const j19_system *,const j19_dp2_rect *,const j19_dd_surface *);
    BOOL (*release)(j19_device *,j19_gtt_handle,BOOL download);
    j19_gtt_handle pending; /* serialized, synchronous DirectDraw transfer */
    BOOL download;
} j19_exchange;

struct j19_device {
    j19_exchange exchange;
    const j19_backend *ops;
    j19_gtt_arena *arena;
    j19_page_table *table;
    struct j19_render *render;
    unsigned width, height, pitch, bpp, budget, used;
    j19_gtt_handle status;
    j19_flow flow;
    unsigned last_serial, submitted, enabled, lost, retiring;
    j19_surface surfaces[J19_SURFACES];
    j19_surface *writing, *reading;
    unsigned held; /* all 3D targets and sources, held until all jobs retire */
};
static inline void j19_zero(void *p,unsigned n) {
    unsigned char *b=p;
    while (n--) *b++=0;
}
static inline void j19_copy(void *dst,const void *src,unsigned n) {
    const unsigned char *s=src;
    unsigned char *d=dst;
    while (n--) *d++=*s++;
}
#define HANDLED(p,hr) ((p)->ddRVal=(hr),1u)
HRESULT j19_system_info(j19_device *,DD_SURFACE_LOCAL *,DD_DIRECTDRAW_LOCAL *,unsigned,j19_system *);
HRESULT j19_system_blt(j19_device *,const DD_BLTDATA *);
BOOL j19_system_retire(j19_device *);
BOOL j19_native_format(const j19_device *,const DDPIXELFORMAT *,unsigned);
BOOL j19_shutdown(DHPDEV);
j19_device *j19_from_pdev(DHPDEV);
j19_surface *j19_lookup(j19_device *,DD_DIRECTDRAW_GLOBAL *,DD_SURFACE_LOCAL *);
HRESULT j19_dispatch(j19_device *,j19_surface *,j19_surface *,const j19_job *const *,unsigned);
HRESULT j19_ready(j19_device *,j19_surface *,BOOL wait);

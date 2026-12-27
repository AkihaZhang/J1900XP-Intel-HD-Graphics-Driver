#ifndef J19_WINDOW_H
#define J19_WINDOW_H
#include "j19_port.h"
#include "../gtt/j19_resident.h"
#include "../gtt/j19_pool.h"

/* A trusted platform owner must supply a claimed, uncached BAR0 and
 * verified DMA pages. Never install these addresses from a DDI or IOCTL.
 * All operations run under the same non-reentrant adapter lease. */
enum { J19_W_PAGES=1, J19_W_ENGINES, J19_W_FAILED, J19_W_STOPPED, J19_W_CLOSED };
enum { J19_GT_ACCESS=1, J19_GT_IDLE, J19_GT_STOPPED };
enum { J19_BAR_UC=1, J19_BAR_CLAIMED=2, J19_VLV_B0_PLUS=4, J19_PTE_PROTECTED=8,
       J19_GGTT_EXCLUSIVE=16, J19_WINDOW_REQUIRED=31, J19_BAR0_BYTES=0x400000 };
typedef struct {
    volatile unsigned *mmio;
    unsigned bytes,pci_id,epoch,flags,start,end;
    void *cookie;
    /* Confirm ownership and forcewake throughout. IDLE also guarantees
     * no device access across a GGTT update. STOPPED is stronger: all DMA
     * stopped and engines cannot resume use of this epoch. */
    int (*confirm)(void *,unsigned epoch,unsigned reason);
    /* Mandatory platform ordering of UC accesses and DMA visibility. */
    int (*barrier)(void *,unsigned direction);
} j19_aperture;
typedef struct {
    j19_gtt_handle storage,target,source,depth;
    unsigned serial;
} j19_upload;
typedef struct {
    j19_aperture map;
    j19_pool *pool;
    unsigned state;
    j19_page_table table;
    j19_port port;
    const j19_flow *flow;
    j19_gtt_handle receipts;
    j19_channel channels[2];
    j19_upload ready[J19_GTT_MAX_SLOTS];
    unsigned image[J19_DRAW_STORAGE/4]; /* nonpaged scratch, never on stack */
} j19_window;

/* A fresh zeroed window. The owner supplies scratch-backed translations,
 * installs typed pages via the table, initializes both engines outside
 * this module, and only then opens the checked port. Never adopt a ring. */
int j19_window_open(j19_window *,const j19_aperture *,j19_pool *,j19_gtt_handle scratch);
int j19_window_engines(j19_window *,j19_gtt_handle,const j19_channel [2],const j19_flow *);
int j19_window_upload(j19_window *,j19_gtt_handle,const j19_batch *,const j19_job *);
int j19_window_post(j19_window *,const j19_post *);
int j19_window_sample(j19_window *,unsigned engine,j19_sample *);
/* Never stops DMA itself. The platform must prove the stop first. */
int j19_window_stop(j19_window *);
int j19_window_close(j19_window *);
#endif

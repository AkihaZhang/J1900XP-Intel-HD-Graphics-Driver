#ifndef J19_RESIDENT_H
#define J19_RESIDENT_H
#include "j19_gtt.h"

/* Private, serialized Valleyview global table. The owner supplies a verified
 * 4 MiB GTTMMADR mapping and an exclusive, idle GGTT grant. Never expose
 * this interface, PFNs, offsets or the callback table through a public DDI.
 * An arena slot by itself is not evidence of physical ownership. */
enum { J19_PT_OK, J19_PT_BAD, J19_PT_BUSY, J19_PT_CONFLICT, J19_PT_IO, J19_PT_LOST };
enum { J19_PT_ACTIVE=1, J19_PT_FROZEN, J19_PT_CLOSED };
enum { J19_GTTADR=0x200000, J19_GFX_FLSH_CNTL=0x101008 };
typedef struct j19_pt_ops {
    /* May return true only under exclusive idle-device ownership, with
     * forcewake held, access through unsnooped mappings, no CPU aliases,
     * and GT write protection verified. The grant includes guard pages.
     * The caller holds this lease throughout each operation. */
    int (*idle_owner)(void *,unsigned epoch,unsigned start,unsigned end);
    int (*read32)(void *,unsigned bar0_offset,unsigned *word);
    int (*write32)(void *,unsigned bar0_offset,unsigned word);
    /* Drain all CPU writes to GGTT before issuing the invalidation. */
    int (*publish)(void *);
} j19_pt_ops;
typedef struct j19_pt_span {
    j19_gtt_handle handle;
    unsigned first, pages, pte;
} j19_pt_span;
typedef struct j19_page_table {
    const j19_pt_ops *ops;
    void *owner;
    j19_gtt_arena *arena;
    unsigned epoch,start,end,state,count;
    j19_pt_span scratch,span[J19_GTT_MAX_SLOTS];
} j19_page_table;

/* Start with a fresh zeroed table. The owner must already back unused PTEs
 * with its own pinned, zeroed, read-only 4 KiB scratch page. That external
 * pin must outlive the table and the last translation using it. A free
 * interval is never inferred from a register value or an empty PTE. */
int j19_pt_open(j19_page_table *,j19_gtt_arena *,j19_gtt_handle,
                const j19_pt_ops *,void *);
/* Install takes an additional pin. Keep the caller's original pin, DMA
 * allocation and reference until removal succeeds. If an operation fails
 * after a possible store, the table freezes and RETAINS the extra pin.
 * Stop new submissions and call drain only with verified device ownership. */
int j19_pt_install(j19_page_table *,j19_gtt_handle);
/* A private metadata check is safe even while busy. Verification also
 * reads back hardware translations and therefore requires an idle lease. */
int j19_pt_bound(j19_page_table *,j19_gtt_handle);
int j19_pt_verify(j19_page_table *,j19_gtt_handle);
int j19_pt_verify_all(j19_page_table *);
int j19_pt_remove(j19_page_table *,j19_gtt_handle);
/* Can be retried. Never overwrites a foreign entry or edits guard pages.
 * The caller reclaims the scratch mapping separately after closing. */
int j19_pt_drain(j19_page_table *);
#endif

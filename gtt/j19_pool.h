#ifndef J19_POOL_H
#define J19_POOL_H
#include "j19_gtt.h"

/* Private backing store. One trusted serialized owner supplies a separately
 * acquired CPU mapping and contiguous GPU DMA grant. Neither address space
 * nor its ownership can be derived from a PCI BAR or a user request.
 * No user aliases. Runtime locks must use separate staging storage. */
enum { J19_DMA_SCRATCH=1, J19_DMA_RING, J19_DMA_HWSP, J19_DMA_RECEIPTS,
       J19_DMA_BATCH, J19_DMA_COLOR, J19_DMA_DEPTH, J19_DMA_UPLOAD, J19_DMA_READBACK };
enum { J19_MAP_UC=1, J19_MAP_EXCLUSIVE=2, J19_MAP_BELOW4G=4,
       J19_MAP_NO_USER_ALIAS=8, J19_MAP_REQUIRED=15 };
enum { J19_POOL_OPEN=1, J19_POOL_CLOSED=2 };

typedef struct {
    volatile unsigned *cpu;
    unsigned low, high, bytes; /* device-visible DMA byte address */
    unsigned epoch, flags;
    /* Remain true and retain the full mapping throughout each operation.
     * No call from an untrusted client can install or alter this lease. */
    void *cookie;
    int (*held)(void *,unsigned epoch);
} j19_dma_grant;

typedef struct {
    unsigned role,offset,mapped,requested,generation;
} j19_block;
typedef struct {
    j19_gtt_arena *arena;
    j19_dma_grant grant;
    unsigned state,count,used;
    j19_block blocks[J19_GTT_MAX_SLOTS];
} j19_pool;

/* Fresh zeroed pool; existing reservations (but no live bindings) allowed.
 * Sizes are bytes. No PTE changes here. The owner must order all writes
 * before device access, and stop DMA and revoke mappings before release. */
int j19_pool_open(j19_pool *,j19_gtt_arena *,const j19_dma_grant *);
int j19_pool_new(j19_pool *,unsigned role,unsigned bytes,j19_gtt_handle *);
int j19_pool_free(j19_pool *,j19_gtt_handle,unsigned role);
int j19_pool_close(j19_pool *);
/* Kernel-only, temporary view for a trusted role. Whole DWORDs inside the
 * original request. Never expose the address or mapped padding via a DDI. */
volatile unsigned *j19_pool_view(const j19_pool *,j19_gtt_handle,unsigned role,
                                 unsigned offset,unsigned bytes);
#endif

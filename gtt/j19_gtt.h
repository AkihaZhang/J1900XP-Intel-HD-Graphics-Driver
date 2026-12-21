#ifndef J19_GTT_H
#define J19_GTT_H

/* Offline Valleyview global-GTT interval allocator and PTE planner.
 * All objects are private to one serialized owner. This API neither grants
 * physical memory nor modifies hardware. No user-supplied handles or PFNs. */
#include <limits.h>
#if CHAR_BIT != 8 || UINT_MAX != 0xffffffffu
#error Requires 8-bit bytes and 32-bit unsigned int.
#endif
typedef unsigned int j19_gtt_u32;
#define J19_GTT_PAGE 4096u
#define J19_GTT_MAX_SLOTS 64u
#define J19_GTT_LIMIT 0x80000000u

enum j19_gtt_status {
    J19_GTT_OK, J19_GTT_ARGUMENT, J19_GTT_RANGE, J19_GTT_NO_SPACE,
    J19_GTT_OVERLAP, J19_GTT_STALE, J19_GTT_BUSY, J19_GTT_STATE,
    J19_GTT_OVERFLOW, J19_GTT_CAPACITY, J19_GTT_BAD_PTE
};

typedef struct j19_gtt_handle {
    j19_gtt_u32 epoch, slot, generation;
} j19_gtt_handle;

typedef struct j19_gtt_region {
    j19_gtt_u32 gpu_base, mapped_bytes, gtt_bytes;
    j19_gtt_u32 requested_bytes, writable;
} j19_gtt_region;

/* Storage layout only. Never modify these members outside j19_gtt.c.
 * Each slot describes one permanent reservation or one guarded allocation. */
typedef struct j19_gtt_slot {
    j19_gtt_u32 base, bytes, requested, generation;
    j19_gtt_u32 refs, pins, first_pfn, writable;
} j19_gtt_slot;
typedef struct j19_gtt_arena {
    j19_gtt_u32 epoch, start, end;
    j19_gtt_slot slots[J19_GTT_MAX_SLOTS];
} j19_gtt_arena;

typedef struct j19_gtt_page {
    j19_gtt_u32 pfn, writable, gfdt;
} j19_gtt_page;
typedef struct j19_gtt_entry {
    j19_gtt_u32 index, pte; /* Absolute GGTT index, never an MMIO address. */
} j19_gtt_entry;

/* The owner supplies a fresh nonzero epoch and a page-aligned, exclusive
 * GPU address grant [gpu_base, gpu_base+bytes). Never reinitialize a live
 * arena, share grants or reuse epochs even after destroying an arena. */
int j19_gtt_init(j19_gtt_arena *a, j19_gtt_u32 epoch,
                 j19_gtt_u32 gpu_base, j19_gtt_u32 bytes);
int j19_gtt_reserve(j19_gtt_arena *a, j19_gtt_u32 gpu_base, j19_gtt_u32 bytes);
/* alignment is a power of two >= 4096 bytes. One guard page on EACH side.
 * An allocation starts with one reference. The last release frees it and
 * requires zero pins and no binding. A pin freezes the binding. */
int j19_gtt_alloc(j19_gtt_arena *a, j19_gtt_u32 bytes, j19_gtt_u32 alignment,
                  j19_gtt_handle *out);
int j19_gtt_retain(j19_gtt_arena *a, j19_gtt_handle h);
int j19_gtt_release(j19_gtt_arena *a, j19_gtt_handle h);
int j19_gtt_pin(j19_gtt_arena *a, j19_gtt_handle h);
int j19_gtt_unpin(j19_gtt_arena *a, j19_gtt_handle h);

/* Bind an explicit, trusted, contiguous DMA grant (PFN units, below 4 GiB).
 * Caller owns all pages including any padding and guarantees residency,
 * lifetime, allowed access, and exclusion of all other memory owners.
 * writable is exactly 0 or 1. No PTEs are installed. */
int j19_gtt_bind(j19_gtt_arena *a, j19_gtt_handle h,
                 j19_gtt_u32 first_pfn, j19_gtt_u32 pages, j19_gtt_u32 writable);
int j19_gtt_unbind(j19_gtt_arena *a, j19_gtt_handle h);

/* Read-only, bound and pinned handles only. Hold the pin for the full
 * consumer lifetime. gtt_bytes is the exclusive upper bound of this grant.
 * Limit operations to requested_bytes even though mapped_bytes includes
 * tail padding. Plan offsets/count and capacity are in pages/entries.
 * On error no output is written. All output objects must be disjoint from
 * the arena and inputs, correctly aligned and backed by private memory. */
int j19_gtt_describe(const j19_gtt_arena *a, j19_gtt_handle h, j19_gtt_region *out);
int j19_gtt_plan(const j19_gtt_arena *a, j19_gtt_handle h,
                 j19_gtt_u32 first_page, j19_gtt_u32 pages,
                 j19_gtt_entry *out, j19_gtt_u32 capacity);

/* Pure codec for valid 4 KiB entries. 28-bit page frame number = physical
 * address bits 39:12. Codec field width is not a platform DMA guarantee. */
int j19_gtt_pte_encode(j19_gtt_u32 pfn, j19_gtt_u32 writable, j19_gtt_u32 gfdt,
                       j19_gtt_u32 *pte);
int j19_gtt_pte_decode(j19_gtt_u32 pte, j19_gtt_page *out);
#endif

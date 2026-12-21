/* Private memory accounting only. No MMIO, physical memory, firmware or OS I/O. */
#include "j19_gtt.h"

typedef j19_gtt_u32 U;
typedef j19_gtt_arena Arena;
typedef j19_gtt_handle Handle;
typedef j19_gtt_slot Slot;
#define PAGE J19_GTT_PAGE
#define MASK (PAGE - 1u)
#define DMA_PAGES (1u << 20) /* conservative 32-bit DMA planning policy */

static int valid(const Arena *a)
{
    return a && a->epoch && a->start < a->end && a->end <= J19_GTT_LIMIT &&
           !((a->start | a->end) & MASK);
}

/* Slot is either free (bytes == 0), reserved (bytes != 0, refs == 0)
 * or live (bytes != 0, refs != 0). Retire exhausted generations forever. */
static U vacant(const Arena *a)
{
    U i;
    for (i = 0; i < J19_GTT_MAX_SLOTS; ++i)
        if (!a->slots[i].bytes && a->slots[i].generation != UINT_MAX) break;
    return i;
}

static const Slot *lookup(const Arena *a, Handle h)
{
    const Slot *s;
    if (!valid(a) || h.epoch != a->epoch || h.slot >= J19_GTT_MAX_SLOTS ||
        !h.generation) return 0;
    s = &a->slots[h.slot];
    if (!s->refs || s->generation != h.generation || !s->requested ||
        !s->bytes || s->requested > s->bytes ||
        s->bytes - s->requested >= PAGE || ((s->base | s->bytes) & MASK) ||
        s->base < a->start + PAGE || s->base >= a->end ||
        s->bytes > J19_GTT_LIMIT || s->bytes + PAGE > a->end - s->base)
        return 0;
    return s;
}

static int bound(const Slot *s)
{
    return s->first_pfn && s->first_pfn < DMA_PAGES &&
           s->bytes / PAGE <= DMA_PAGES - s->first_pfn && s->writable <= 1;
}

/* All endpoints are exclusive. An allocation includes two guard pages for
 * placement, but neither guard ever belongs to a returned mapping. */
static U conflict_end(const Arena *a, U lo, U hi)
{
    U i;
    for (i = 0; i < J19_GTT_MAX_SLOTS; ++i) {
        const Slot *s = &a->slots[i];
        U guard = s->refs ? PAGE : 0;
        if (s->bytes && s->base - guard < hi && lo < s->base + s->bytes + guard)
            return s->base + s->bytes + guard;
    }
    return 0;
}

int j19_gtt_init(Arena *a, U epoch, U gpu_base, U bytes)
{
    U i;
    if (!a || !epoch) return J19_GTT_ARGUMENT;
    if (!bytes || ((gpu_base | bytes) & MASK) || gpu_base >= J19_GTT_LIMIT ||
        bytes > J19_GTT_LIMIT - gpu_base) return J19_GTT_RANGE;
    a->epoch = epoch;
    a->start = gpu_base;
    a->end = gpu_base + bytes;
    for (i = 0; i < J19_GTT_MAX_SLOTS; ++i) {
        Slot *s = &a->slots[i];
        s->base = s->bytes = s->requested = s->generation = 0;
        s->refs = s->pins = s->first_pfn = s->writable = 0;
    }
    return J19_GTT_OK;
}

int j19_gtt_reserve(Arena *a, U base, U bytes)
{
    U index;
    if (!valid(a)) return J19_GTT_ARGUMENT;
    if (!bytes || ((base | bytes) & MASK) || base < a->start || base >= a->end ||
        bytes > a->end - base) return J19_GTT_RANGE;
    if (conflict_end(a, base, base + bytes)) return J19_GTT_OVERLAP;
    index = vacant(a);
    if (index == J19_GTT_MAX_SLOTS) return J19_GTT_NO_SPACE;
    a->slots[index].base = base;
    a->slots[index].bytes = bytes;
    return J19_GTT_OK;
}

int j19_gtt_alloc(Arena *a, U bytes, U alignment, Handle *out)
{
    U index, length, cursor, attempt;
    if (!valid(a) || !out) return J19_GTT_ARGUMENT;
    if (!bytes || bytes > J19_GTT_LIMIT || alignment < PAGE ||
        alignment > J19_GTT_LIMIT || (alignment & (alignment - 1u)))
        return J19_GTT_RANGE;
    length = (bytes + MASK) & ~MASK;
    index = vacant(a);
    if (index == J19_GTT_MAX_SLOTS) return J19_GTT_NO_SPACE;
    cursor = a->start;
    for (attempt = 0; attempt < J19_GTT_MAX_SLOTS; ++attempt) {
        U base, next;
        Slot *s;
        if (cursor > a->end - PAGE) break;
        /* cursor + PAGE <= 2^31; alignment - 1 <= 2^31 - 1. */
        base = (cursor + PAGE + (alignment - 1u)) & ~(alignment - 1u);
        if (base >= a->end || length + PAGE > a->end - base) break;
        next = conflict_end(a, base - PAGE, base + length + PAGE);
        if (next) {
            /* Skip at least one occupied interval on each iteration. */
            cursor = next;
            continue;
        }
        s = &a->slots[index];
        s->base = base;
        s->bytes = length;
        s->requested = bytes;
        ++s->generation;
        s->refs = 1;
        s->pins = s->first_pfn = s->writable = 0;
        out->epoch = a->epoch;
        out->slot = index;
        out->generation = s->generation;
        return J19_GTT_OK;
    }
    return J19_GTT_NO_SPACE;
}

int j19_gtt_retain(Arena *a, Handle h)
{
    if (!lookup(a, h)) return J19_GTT_STALE;
    if (a->slots[h.slot].refs == UINT_MAX) return J19_GTT_OVERFLOW;
    ++a->slots[h.slot].refs;
    return J19_GTT_OK;
}

int j19_gtt_release(Arena *a, Handle h)
{
    Slot *s;
    if (!lookup(a, h)) return J19_GTT_STALE;
    s = &a->slots[h.slot];
    if (s->refs == 1 && (s->pins || s->first_pfn)) return J19_GTT_BUSY;
    if (!--s->refs) s->base = s->bytes = s->requested = 0;
    return J19_GTT_OK;
}

int j19_gtt_bind(Arena *a, Handle h, U pfn, U pages, U writable)
{
    U i;
    Slot *s;
    if (!lookup(a, h)) return J19_GTT_STALE;
    s = &a->slots[h.slot];
    if (s->pins || s->first_pfn) return J19_GTT_BUSY;
    if (!pfn || pfn >= DMA_PAGES || pages != s->bytes / PAGE ||
        pages > DMA_PAGES - pfn || writable > 1) return J19_GTT_RANGE;
    for (i = 0; i < J19_GTT_MAX_SLOTS; ++i) {
        const Slot *other = &a->slots[i];
        if (other->first_pfn && other->first_pfn < pfn + pages &&
            pfn < other->first_pfn + other->bytes / PAGE) return J19_GTT_OVERLAP;
    }
    s->first_pfn = pfn;
    s->writable = writable;
    return J19_GTT_OK;
}

int j19_gtt_unbind(Arena *a, Handle h)
{
    Slot *s;
    if (!lookup(a, h)) return J19_GTT_STALE;
    s = &a->slots[h.slot];
    if (s->pins) return J19_GTT_BUSY;
    if (!s->first_pfn) return J19_GTT_STATE;
    s->first_pfn = s->writable = 0;
    return J19_GTT_OK;
}

int j19_gtt_pin(Arena *a, Handle h)
{
    const Slot *s = lookup(a, h);
    if (!s) return J19_GTT_STALE;
    if (!bound(s)) return J19_GTT_STATE;
    if (s->pins == UINT_MAX) return J19_GTT_OVERFLOW;
    ++a->slots[h.slot].pins;
    return J19_GTT_OK;
}

int j19_gtt_unpin(Arena *a, Handle h)
{
    if (!lookup(a, h)) return J19_GTT_STALE;
    if (!a->slots[h.slot].pins) return J19_GTT_STATE;
    --a->slots[h.slot].pins;
    return J19_GTT_OK;
}

int j19_gtt_describe(const Arena *a, Handle h, j19_gtt_region *out)
{
    const Slot *s = lookup(a, h);
    if (!out) return J19_GTT_ARGUMENT;
    if (!s) return J19_GTT_STALE;
    if (!s->pins || !bound(s)) return J19_GTT_STATE;
    out->gpu_base = s->base;
    out->mapped_bytes = s->bytes;
    out->requested_bytes = s->requested;
    out->writable = s->writable;
    out->gtt_bytes = a->end;
    return J19_GTT_OK;
}

/* VLV PRM vol. 5 pp. 21-22. Move PA[39:32] into PTE[11:4]. */
static U pack(U pfn, U writable, U gfdt)
{
    return ((pfn & 0xfffffu) << 12) | ((pfn >> 20) << 4) |
           (gfdt << 3) | (writable << 1) | 1u;
}

int j19_gtt_pte_encode(U pfn, U writable, U gfdt, U *pte)
{
    if (!pte) return J19_GTT_ARGUMENT;
    if (pfn >= (1u << 28) || writable > 1 || gfdt > 1) return J19_GTT_RANGE;
    *pte = pack(pfn, writable, gfdt);
    return J19_GTT_OK;
}

int j19_gtt_pte_decode(U pte, j19_gtt_page *out)
{
    if (!out) return J19_GTT_ARGUMENT;
    if (!(pte & 1u) || (pte & 4u)) return J19_GTT_BAD_PTE;
    out->pfn = (pte >> 12) | (((pte >> 4) & 0xffu) << 20);
    out->writable = (pte >> 1) & 1u;
    out->gfdt = (pte >> 3) & 1u;
    return J19_GTT_OK;
}

int j19_gtt_plan(const Arena *a, Handle h, U first, U pages,
                 j19_gtt_entry *out, U capacity)
{
    const Slot *s = lookup(a, h);
    U i, length;
    if (!out) return J19_GTT_ARGUMENT;
    if (!s) return J19_GTT_STALE;
    if (!s->pins || !bound(s)) return J19_GTT_STATE;
    length = s->bytes / PAGE;
    if (!pages || first >= length || pages > length - first) return J19_GTT_RANGE;
    if (pages > capacity) return J19_GTT_CAPACITY;
    for (i = 0; i < pages; ++i) {
        out[i].index = s->base / PAGE + first + i;
        out[i].pte = pack(s->first_pfn + first + i, s->writable, 0);
    }
    return J19_GTT_OK;
}

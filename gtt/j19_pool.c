#include "j19_pool.h"
#include <stdint.h>
#include <stddef.h>
typedef unsigned U;
typedef j19_gtt_handle H;
#define PAGE J19_GTT_PAGE
#define MASK (PAGE-1u)
#define LIMIT J19_GTT_MAX_SLOTS
static int lease(const j19_dma_grant *g,const j19_gtt_arena *a)
{
    return g && a && g->epoch && g->epoch==a->epoch && g->cpu &&
        !((uintptr_t)g->cpu&MASK) && g->flags==J19_MAP_REQUIRED &&
        g->low && !g->high && g->bytes && g->bytes<=J19_GTT_LIMIT &&
        !((g->low|g->bytes)&MASK) && g->low<=UINT_MAX-(g->bytes-1) &&
        (uintptr_t)g->cpu<=UINTPTR_MAX-(g->bytes-1) &&
        g->held && g->held(g->cookie,g->epoch);
}
static int active(const j19_pool *p)
{
    return p && p->state==J19_POOL_OPEN && p->used<=p->grant.bytes &&
           p->count<=LIMIT && lease(&p->grant,p->arena);
}
static int allowed(U role,U bytes)
{
    if (!bytes || bytes>J19_GTT_LIMIT) return 0;
    switch (role) {
    case J19_DMA_RING: case J19_DMA_HWSP: case J19_DMA_SCRATCH: case J19_DMA_RECEIPTS:
        return bytes==PAGE;
    case J19_DMA_BATCH: return bytes==3*PAGE;
    case J19_DMA_DEPTH: return !(bytes&MASK);
    case J19_DMA_COLOR: case J19_DMA_UPLOAD: case J19_DMA_READBACK: return !(bytes&3);
    default: return 0;
    }
}
static U writable(U role)
{
    return role==J19_DMA_HWSP || role==J19_DMA_RECEIPTS ||
           role==J19_DMA_COLOR || role==J19_DMA_DEPTH || role==J19_DMA_READBACK;
}
static void clear(j19_pool *p,U at,U bytes)
{
    volatile U *v=p->grant.cpu+at/4;
    for (U i=0;i<bytes/4;i++) v[i]=0;
}
int j19_pool_open(j19_pool *p,j19_gtt_arena *a,const j19_dma_grant *g)
{
    if (!p || p->state || !lease(g,a) || a->start>=a->end ||
        a->end>J19_GTT_LIMIT || ((a->start|a->end)&MASK)) return 0;
    for (U i=0;i<LIMIT;i++)
        if (a->slots[i].refs || a->slots[i].first_pfn || a->slots[i].pins) return 0;
    p->grant=*g; p->arena=a;
    for (U i=0;i<LIMIT;i++) p->blocks[i].role=0;
    p->count=p->used=0;
    p->state=J19_POOL_OPEN;
    return 1;
}
static int first_fit(const j19_pool *p,U size,U *out)
{
    U at=0;
    for (U attempt=0;attempt<LIMIT;attempt++) {
        U next=at;
        if (at>p->grant.bytes-size) return 0;
        for (U i=0;i<LIMIT;i++) {
            const j19_block *b=p->blocks+i;
            if (!b->role) continue;
            if (!b->mapped || b->mapped>p->grant.bytes || b->offset>p->grant.bytes-b->mapped ||
                ((b->mapped|b->offset)&MASK)) return 0;
            if (b->offset<at+size && b->offset+b->mapped>next)
                next=b->offset+b->mapped;
        }
        if (next==at) { *out=at; return 1; }
        at=next;
    }
    return 0;
}
int j19_pool_new(j19_pool *p,U role,U bytes,H *out)
{
    if (!out || !allowed(role,bytes) || !active(p) || p->count==LIMIT) return 0;
    U n=(bytes+MASK)&~MASK,at;
    H h;
    if (n>p->grant.bytes-p->used || !first_fit(p,n,&at) ||
        j19_gtt_alloc(p->arena,bytes,PAGE,&h)) return 0;
    j19_block *b=p->blocks+h.slot;
    if (b->role || j19_gtt_bind(p->arena,h,(p->grant.low+at)>>12,n>>12,writable(role)))
        goto fail;
    if (j19_gtt_pin(p->arena,h)) {
        j19_gtt_unbind(p->arena,h);
        goto fail;
    }
    clear(p,at,n);
    *b=(j19_block){role,at,n,bytes,h.generation};
    p->used+=n; ++p->count;
    *out=h;
    return 1;
fail:
    j19_gtt_release(p->arena,h);
    return 0;
}
static const j19_block *find(const j19_pool *p,H h,U role)
{
    j19_gtt_region r;
    j19_gtt_entry entry;
    if (h.slot>=LIMIT || !active(p) || !p->count ||
        j19_gtt_describe(p->arena,h,&r)) return NULL;
    const j19_block *b=p->blocks+h.slot;
    if (b->generation!=h.generation || b->role!=role || !allowed(role,b->requested) ||
        b->mapped!=r.mapped_bytes || b->requested!=r.requested_bytes ||
        b->mapped>p->used || b->offset>p->grant.bytes-b->mapped || (b->offset&MASK) ||
        r.writable!=writable(role) || j19_gtt_plan(p->arena,h,0,1,&entry,1) ||
        entry.index!=r.gpu_base>>12 ||
        entry.pte!=((p->grant.low+b->offset)|1u|(r.writable<<1))) return NULL;
    return b;
}
volatile U *j19_pool_view(const j19_pool *p,H h,U role,U offset,U bytes)
{
    const j19_block *b=find(p,h,role);
    if (!b || !bytes || ((offset|bytes)&3) || bytes>b->requested ||
        offset>b->requested-bytes) return NULL;
    return p->grant.cpu+(b->offset+offset)/4;
}
int j19_pool_free(j19_pool *p,H h,U role)
{
    const j19_block *b=find(p,h,role);
    if (!b) return 0;
    /* Additional pins include PTE residency. Never zero a live mapping,
     * and never decrement an extra pin to see if the slot is busy. */
    const j19_gtt_slot *s=p->arena->slots+h.slot;
    if (s->refs!=1 || s->pins!=1) return 0;
    if (j19_gtt_unpin(p->arena,h) || j19_gtt_unbind(p->arena,h) ||
        j19_gtt_release(p->arena,h)) return 0;
    clear(p,b->offset,b->mapped);
    p->used-=b->mapped; --p->count;
    p->blocks[h.slot].role=0;
    return 1;
}
int j19_pool_close(j19_pool *p)
{
    if (!active(p) || p->count || p->used) return 0;
    for (U i=0;i<LIMIT;i++)
        if (p->blocks[i].role || p->arena->slots[i].refs ||
            p->arena->slots[i].first_pfn || p->arena->slots[i].pins) return 0;
    p->state=J19_POOL_CLOSED;
    p->grant.cpu=NULL; p->grant.cookie=NULL; p->grant.held=NULL;
    p->arena=NULL;
    return 1;
}

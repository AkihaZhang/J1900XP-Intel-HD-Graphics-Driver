#include "j19_resident.h"
typedef unsigned U;
typedef j19_gtt_handle H;
typedef j19_page_table PT;
typedef j19_pt_span Span;
enum { BEFORE, MAPPED, EITHER };

static int same(H x,H y)
{
    return x.epoch==y.epoch && x.slot==y.slot && x.generation==y.generation;
}

static int describe(j19_gtt_arena *a,H h,Span *s)
{
    j19_gtt_region g;
    j19_gtt_entry first,last;
    if (j19_gtt_describe(a,h,&g) || g.gpu_base<a->start+4096 ||
        g.mapped_bytes>a->end-g.gpu_base-4096 || !g.mapped_bytes) return 0;
    U pages=g.mapped_bytes>>12;
    if (j19_gtt_plan(a,h,0,1,&first,1) || j19_gtt_plan(a,h,pages-1,1,&last,1) ||
        first.index!=(g.gpu_base>>12) || last.index!=first.index+pages-1 ||
        (first.pte&4095)!=(1u|g.writable<<1) || !(first.pte>>12) ||
        (first.pte>>12)>0x100000-pages || last.pte!=first.pte+((pages-1)<<12)) return 0;
    s->handle=h;
    s->first=first.index;
    s->pages=pages;
    s->pte=first.pte;
    return 1;
}
static int consistent(PT *t,const Span *s)
{
    Span now;
    return describe(t->arena,s->handle,&now) && now.first==s->first &&
           now.pages==s->pages && now.pte==s->pte;
}
static int lease(PT *t)
{
    return t->epoch==t->arena->epoch && t->start==t->arena->start &&
           t->end==t->arena->end && consistent(t,&t->scratch) &&
           t->ops->idle_owner(t->owner,t->epoch,t->start,t->end);
}
static int freeze(PT *t,int status)
{
    t->state=J19_PT_FROZEN;
    return status;
}
int j19_pt_open(PT *t,j19_gtt_arena *a,H scratch,const j19_pt_ops *ops,void *owner)
{
    Span tmp;
    j19_gtt_region region;
    if (!t || t->state || !ops || !ops->idle_owner || !ops->read32 ||
        !ops->write32 || !ops->publish || !describe(a,scratch,&tmp) ||
        j19_gtt_describe(a,scratch,&region) || region.writable ||
        region.requested_bytes!=4096) return J19_PT_BAD;
    if (!ops->idle_owner(owner,a->epoch,a->start,a->end)) return J19_PT_BUSY;
    if (j19_gtt_pin(a,scratch)) return J19_PT_BAD;
    t->arena=a;
    t->owner=owner;
    t->ops=ops;
    t->start=a->start;
    t->end=a->end;
    t->epoch=a->epoch;
    t->scratch=tmp;
    for (U i=0;i<J19_GTT_MAX_SLOTS;i++) t->span[i].pages=0;
    t->count=0;
    t->state=J19_PT_ACTIVE;
    return J19_PT_OK;
}

/* The contiguous DMA grant is below 4 GiB. In this subset every PTE has
 * the same low flags and a consecutive 20-bit physical page number. */
static U address(U index) { return J19_GTTADR+(index<<2); }
static int check(PT *t,const Span *s,U mode)
{
    U value;
    if (!consistent(t,s)) return J19_PT_LOST;
    for (U i=0;i<=s->pages+1;i++) {
        if (!t->ops->read32(t->owner,address(s->first+i-1),&value)) return J19_PT_IO;
        if (!i || i>s->pages || mode==BEFORE) {
            if (value!=t->scratch.pte) return J19_PT_CONFLICT;
        } else if (value!=s->pte+((i-1)<<12) &&
                   !(mode==EITHER && value==t->scratch.pte)) return J19_PT_CONFLICT;
    }
    return J19_PT_OK;
}
static int write_span(PT *t,const Span *s,int install)
{
    if (!lease(t) || !consistent(t,s)) return J19_PT_LOST;
    for (U i=0;i<s->pages;i++) {
        U pte=install?s->pte+(i<<12):t->scratch.pte;
        if (!t->ops->write32(t->owner,address(s->first+i),pte)) return J19_PT_IO;
    }
    return J19_PT_OK;
}
static int flush(PT *t)
{
    /* i915 gen6_ggtt_invalidate: flush enable and posted MMIO readback.
     * The readback is a posting barrier, never a render completion. */
    U posted;
    if (!lease(t)) return J19_PT_LOST;
    if (!t->ops->publish(t->owner) ||
        !t->ops->write32(t->owner,J19_GFX_FLSH_CNTL,1) ||
        !t->ops->read32(t->owner,J19_GFX_FLSH_CNTL,&posted) || posted==UINT_MAX)
        return J19_PT_IO;
    return lease(t)?J19_PT_OK:J19_PT_LOST;
}

int j19_pt_install(PT *t,H h)
{
    Span s;
    if (!t || t->state!=J19_PT_ACTIVE || h.slot>=J19_GTT_MAX_SLOTS ||
        t->span[h.slot].pages || h.slot==t->scratch.handle.slot ||
        !describe(t->arena,h,&s)) return J19_PT_BAD;
    if (!lease(t)) return J19_PT_BUSY;
    int rc=check(t,&s,BEFORE);
    if (rc) return freeze(t,rc); /* never adopt pre-existing translations */
    if (j19_gtt_pin(t->arena,h)) return J19_PT_BAD;
    /* Record the entire possible exposure BEFORE issuing the first store.
     * A failed write callback may have already changed the device. */
    t->span[h.slot]=s;
    ++t->count;
    rc=write_span(t,&s,1);
    if (!rc) rc=flush(t);
    if (!rc) rc=check(t,&s,MAPPED);
    if (rc) return freeze(t,rc);
    return J19_PT_OK;
}
int j19_pt_bound(PT *t,H h)
{
    return t && t->state==J19_PT_ACTIVE && h.slot<J19_GTT_MAX_SLOTS &&
        t->span[h.slot].pages && same(h,t->span[h.slot].handle) &&
        consistent(t,t->span+h.slot) && t->arena->slots[h.slot].pins>=2;
}
int j19_pt_verify(PT *t,H h)
{
    if (!j19_pt_bound(t,h)) return J19_PT_BAD;
    if (!lease(t)) return J19_PT_BUSY;
    int rc=check(t,t->span+h.slot,MAPPED);
    return rc?freeze(t,rc):J19_PT_OK;
}
int j19_pt_verify_all(PT *t)
{
    U count=0;
    if (!t || t->state!=J19_PT_ACTIVE) return J19_PT_BAD;
    if (!lease(t)) return J19_PT_BUSY;
    for (U i=0;i<J19_GTT_MAX_SLOTS;i++) if (t->span[i].pages) {
        Span *s=t->span+i;
        if (s->handle.slot!=i || !j19_pt_bound(t,s->handle)) return freeze(t,J19_PT_LOST);
        int rc=check(t,s,MAPPED);
        if (rc) return freeze(t,rc);
        ++count;
    }
    return count==t->count && lease(t)?J19_PT_OK:freeze(t,J19_PT_LOST);
}
static int retire(PT *t,Span *s)
{
    if (j19_gtt_unpin(t->arena,s->handle)) return freeze(t,J19_PT_LOST);
    s->pages=0;
    --t->count;
    return J19_PT_OK;
}
int j19_pt_remove(PT *t,H h)
{
    int rc=j19_pt_verify(t,h);
    if (rc) return rc;
    Span *s=t->span+h.slot;
    rc=write_span(t,s,0);
    if (!rc) rc=flush(t);
    if (!rc) rc=check(t,s,BEFORE);
    if (rc) return freeze(t,rc);
    return retire(t,s);
}

int j19_pt_drain(PT *t)
{
    if (!t || (t->state!=J19_PT_ACTIVE && t->state!=J19_PT_FROZEN)) return J19_PT_BAD;
    if (!lease(t)) return J19_PT_BUSY;
    U found=0;
    t->state=J19_PT_FROZEN;
    /* Validate ALL spans before touching even the first entry. A mixed
     * scratch/planned span is permitted only during a drain retry. */
    for (U i=0;i<J19_GTT_MAX_SLOTS;i++) if (t->span[i].pages) {
        if (t->span[i].handle.slot!=i) return J19_PT_LOST;
        int rc=check(t,t->span+i,EITHER);
        if (rc) return rc;
        ++found;
    }
    if (found!=t->count) return J19_PT_LOST;
    if (found) {
        for (U i=0;i<J19_GTT_MAX_SLOTS;i++) if (t->span[i].pages) {
            int rc=write_span(t,t->span+i,0);
            if (rc) return rc;
        }
        int rc=flush(t);
        if (rc) return rc;
        for (U i=0;i<J19_GTT_MAX_SLOTS;i++) if (t->span[i].pages) {
            rc=check(t,t->span+i,BEFORE);
            if (rc) return rc;
        }
        if (!lease(t)) return J19_PT_LOST;
        for (U i=0;i<J19_GTT_MAX_SLOTS;i++) if (t->span[i].pages) {
            rc=retire(t,t->span+i);
            if (rc) return rc;
        }
    }
    if (j19_gtt_unpin(t->arena,t->scratch.handle)) return J19_PT_LOST;
    t->state=J19_PT_CLOSED;
    return J19_PT_OK;
}

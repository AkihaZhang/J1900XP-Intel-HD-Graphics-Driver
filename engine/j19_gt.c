/* Valleyview dual forcewake. Platform power sequencing, PCI ownership
 * and a clean engine context are prerequisites, not performed here. */
#include "j19_gt.h"
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
typedef unsigned U;
typedef j19_forcewake G;
typedef j19_aperture M;
enum {
    GTLC_WAKE=0x130090/4, GTLC_STATUS=0x130094/4,
    FIFO_DEBUG=0x120000/4, FIFO_CONTROL=0x120008/4,
    KERNEL=1, MASK=1u<<16, RESERVED=20, ACK_POLLS=50, FIFO_POLLS=10
};
/* Unlike IVB, BCS accesses on VLV belong to the media domain. */
static const U request[]={0x1300b0/4,0x1300b8/4};
static const U ack[]={0x1300b4/4,0x1300bc/4};
static int owned(const M *m)
{
    return m && m->mmio && m->wake && m->epoch && m->bytes==J19_BAR0_BYTES &&
        m->pci_id==0x0f318086 && m->flags==J19_WINDOW_REQUIRED &&
        !((uintptr_t)m->mmio&4095) && (uintptr_t)m->mmio<=UINTPTR_MAX-(m->bytes-1) &&
        m->pause && m->barrier && m->confirm && m->confirm(m->cookie,m->epoch,J19_GT_POWER);
}
static int allowed(const M *m)
{
    /* Do not change GTLC policy or clear sticky diagnostic evidence. */
    U wake=m->mmio[GTLC_WAKE],status=m->mmio[GTLC_STATUS];
    return wake!=UINT_MAX && (wake&1) && (status&3)==1 && !(m->mmio[FIFO_DEBUG]&0x7f);
}
static int confirmed(const M *m,U i,U expected)
{
    for (U tries=0;;tries++) {
        if (!owned(m)) return 0;
        U value=m->mmio[ack[i]];
        if (value==UINT_MAX) return 0;
        if ((value&KERNEL)==expected) return 1;
        if (tries==ACK_POLLS || !m->pause(m->cookie)) return 0;
    }
}
int j19_gt_begin(const M *m)
{
    if (!owned(m) || m->wake->state || m->wake->requested || m->wake->window ||
        !allowed(m)) return 0;
    G *g=m->wake;
    g->owner=*m;
    g->state=J19_FW_STARTING;
    /* Never adopt an existing request. Only touch bit 0, via its write
     * mask. Remember each attempted write before any further access. */
    for (U i=0;i<2;i++) {
        if (!confirmed(m,i,0) || !allowed(m) || (m->mmio[request[i]]&KERNEL))
            return 0;
        g->requested|=1u<<i;
        m->mmio[request[i]]=MASK|KERNEL;
    }
    for (U i=0;i<2;i++) if (!confirmed(m,i,KERNEL)) return 0;
    if (!owned(m) || !allowed(m)) return 0;
    g->state=J19_FW_HELD;
    if (j19_gt_live(m)) return 1;
    g->state=J19_FW_STARTING;
    return 0;
}
int j19_gt_live(const M *m)
{
    if (!m || !m->wake) return 0;
    const G *g=m->wake;
    const M *a=&g->owner;
    if (g->state!=J19_FW_HELD || g->requested!=3 || a->wake!=g ||
        m->mmio!=a->mmio || m->epoch!=a->epoch || m->cookie!=a->cookie ||
        m->confirm!=a->confirm || m->pause!=a->pause || m->barrier!=a->barrier ||
        m->start!=a->start || m->end!=a->end || !owned(m) || !allowed(m)) return 0;
    for (U i=0;i<2;i++) {
        U value=m->mmio[ack[i]];
        if (value==UINT_MAX || !(value&KERNEL)) return 0;
    }
    return 1;
}
int j19_gt_fifo(const M *m,U wait)
{
    /* No cached credits. Hardware can also consume these entries. */
    for (U tries=0;;tries++) {
        if (!j19_gt_live(m)) return 0;
        U free=m->mmio[FIFO_CONTROL];
        if (free==UINT_MAX) return 0;
        if ((free&0x7f)>RESERVED) return 1;
        if (!wait || tries==FIFO_POLLS || !m->pause(m->cookie)) return 0;
    }
}
int j19_gt_end(G *g)
{
    if (!g || g->window) return 0;
    if (!g->state || g->state==J19_FW_CLOSED) return !g->requested;
    M *m=&g->owner;
    if (m->wake!=g || (g->requested&~3u)) return 0;
    g->state=J19_FW_RELEASING;
    for (U i=2;i--;) {
        U bit=1u<<i;
        if (!(g->requested&bit)) continue;
        if (!owned(m)) return 0;
        m->mmio[request[i]]=MASK;
        if (!confirmed(m,i,0)) return 0;
        g->requested&=~bit;
    }
    g->state=J19_FW_CLOSED;
    m->mmio=NULL; m->cookie=NULL;
    return 1;
}

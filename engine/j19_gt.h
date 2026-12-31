#ifndef J19_GT_H
#define J19_GT_H

/* Internal VLV-only BAR. Neither this object nor its address may be
 * supplied by a client, an escape or an IOCTL. One serialized owner. */
enum { J19_GT_ACCESS=1, J19_GT_IDLE, J19_GT_STOPPED, J19_GT_POWER };
enum { J19_BAR_UC=1, J19_BAR_CLAIMED=2, J19_VLV_B0_PLUS=4, J19_PTE_PROTECTED=8,
       J19_GGTT_EXCLUSIVE=16, J19_WINDOW_REQUIRED=31, J19_BAR0_BYTES=0x400000 };
typedef struct j19_forcewake j19_forcewake;
typedef struct {
    volatile unsigned *mmio;
    unsigned bytes,pci_id,epoch,flags,start,end;
    void *cookie;
    /* POWER guarantees a stable powered BAR and exclusive ownership of
     * the two kernel forcewake bits, even during failure recovery. IDLE
     * excludes device access across a GGTT change. STOPPED additionally
     * rules out resumption of DMA for this epoch. */
    int (*confirm)(void *,unsigned epoch,unsigned reason);
    int (*barrier)(void *,unsigned direction);
    /* A single bounded observation interval, at most 1 ms. Must not
     * reenter the driver or release ownership. May abort by returning 0. */
    int (*pause)(void *);
    j19_forcewake *wake;
} j19_aperture;
enum { J19_FW_STARTING=1,J19_FW_HELD,J19_FW_RELEASING,J19_FW_CLOSED };
struct j19_forcewake {
    j19_aperture owner;
    const void *window;
    unsigned state,requested;
};

/* Call end even after partial acquisition. Keep the platform claims and
 * the fixed BAR mapping until it succeeds. Do not reuse closed objects. */
int j19_gt_begin(const j19_aperture *);
int j19_gt_end(j19_forcewake *);
int j19_gt_live(const j19_aperture *);
int j19_gt_fifo(const j19_aperture *,unsigned wait);
#endif

#ifndef J19_PORT_H
#define J19_PORT_H
#include "j19_flow.h"

/* Private, non-reentrant owner of two already initialized VLV engines.
 * No user-supplied addresses, MMIO offsets, callbacks or command bytes.
 * On a failed I/O the owner must keep every grant until DMA is proven idle. */
enum { J19_PORT_READY=1, J19_PORT_STATE, J19_PORT_REVOKED, J19_PORT_IO,
       J19_PORT_CONFIG, J19_PORT_ORDER, J19_PORT_KICK };
enum { J19_RELEASE=1, J19_ACQUIRE=2 };
typedef struct {
    /* Owner must hold exclusive engines, forcewake, uncached ring mappings,
     * active GGTT bindings and initialized default render context throughout.
     * A pre-existing firmware/other driver's ring cannot be adopted here. */
    int (*owned)(void *cookie, unsigned epoch);
    int (*read)(void *,unsigned reg,unsigned *value);
    /* Ring byte offset, DWORD count. Only writes private, uncached storage. */
    int (*put)(void *,unsigned engine,unsigned offset,const unsigned *,unsigned count);
    /* RELEASE must finish and order all pending CPU writes before publishing.
     * ACQUIRE must make DMA writes visible before each receipt read. */
    int (*sync)(void *,unsigned direction);
    int (*tail)(void *,unsigned reg,unsigned offset);
    int (*receipt)(void *,unsigned byte_offset,unsigned *serial,unsigned *epoch);
} j19_bus;
typedef struct {
    j19_gtt_handle ring, hwsp;
} j19_channel;
typedef struct {
    j19_channel handles;
    unsigned start, status, tail, wraps;
} j19_cursor;
typedef struct {
    const j19_bus *io;
    void *cookie;
    const j19_gtt_arena *arena;
    j19_gtt_handle receipts;
    j19_cursor cursor[2];
    unsigned epoch, next, busy, state;
    unsigned published, progress; /* private tail and forward byte distance */
} j19_port;

/* A fresh zeroed port, zeroed receipt page and fresh epoch only. The
 * HWS pages are separate from both software completion cache lines. */
int j19_port_open(j19_port *,const j19_bus *,void *,const j19_gtt_arena *,
                  j19_gtt_handle receipts,const j19_channel channels[2],const j19_flow *);
int j19_port_post(j19_port *,const j19_flow *,const j19_post *);
int j19_port_sample(j19_port *,const j19_flow *,unsigned engine,j19_sample *);
#endif

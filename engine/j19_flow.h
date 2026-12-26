#ifndef J19_FLOW_H
#define J19_FLOW_H
#include "j19_engine.h"

/* One exclusive, serialized owner, two initially empty dedicated 4 KiB
 * rings. All offsets are in BYTES. The backend must actually publish the
 * returned writes in order, fence CPU writes and notify hardware separately. */
enum { J19_FLOW_LIMIT=16, J19_FLOW_OK=0, J19_FLOW_WAIT, J19_FLOW_BAD,
       J19_FLOW_TIMEOUT, J19_FLOW_FAULT };
typedef struct {
    unsigned engine, start, pad, count, tail; /* pad in bytes, count in DWORDs */
    unsigned words[J19_INLINE];
} j19_post;
typedef struct {
    unsigned engine, head, serial, epoch, serial_again, epoch_again;
} j19_sample;
typedef struct {
    unsigned epoch, address, next, count, index, fault;
    unsigned tail[2], since, timeout;
    j19_job jobs[J19_FLOW_LIMIT];
} j19_flow;

/* Reinitialization is legal only with stopped engines and a NEW arena epoch.
 * Use a dedicated status page. An uncertain doorbell or hang requires
 * quarantine until a separate owner proves that all DMA has stopped. */
int j19_flow_init(j19_flow *,const j19_gtt_arena *,j19_gtt_handle status,
                  unsigned rcs_tail,unsigned bcs_tail,unsigned timeout_ms);
int j19_flow_start(j19_flow *,const j19_job *const *,unsigned count,
                   unsigned now_ms,j19_post *first);
/* A WAIT result with out->count!=0 means post the next entry now. WAIT with
 * count==0 means poll again. OK means the last entry has retired. */
int j19_flow_advance(j19_flow *,const j19_sample *,unsigned now_ms,j19_post *out);
int j19_flow_abort(j19_flow *);
#endif

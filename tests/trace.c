/* Freestanding x86 integration test. All addresses are synthetic. */
#include "../gen7draw/j19_draw.h"
#include "../gen7draw/j19_target.h"
#include "../submit/j19_submit.h"

enum { FB, RING, STATUS, VB, STATES, RESOURCES };
typedef struct {
    unsigned clear[10];
    j19_draw_fragment draw;
    j19_target_fragment target;
    unsigned pixels[80*64];
} trace_result;
static j19_queue queue;
static j19_gtt_arena arena;
static unsigned epoch;

int __stdcall trace(const unsigned char *dp, unsigned n, const unsigned char *vb,
                    unsigned vbsize, trace_result *out, unsigned bytes)
{
    static const unsigned lengths[]={20480,4096,4096,4096,4096};
    static const unsigned writable[]={1,0,1,0,0};
    unsigned i, written, end, steps=0, rc=1;
    static j19_dp2_context context,next;
    /* Single-threaded test entry. Keep growing decoded events off the stack. */
    static j19_dp2_group events[2];
    const j19_dp2_draw *d=&events[1].first.data.draw;
    const j19_dp2_clear *c=&events[0].first.data.clear;
    j19_gtt_handle handle[RESOURCES];
    j19_gtt_region region[RESOURCES];
    j19_gtt_entry plan[5];
    j19_blt_surface fb;
    j19_fence f;
    j19_draw_region vertex;
    j19_blt_rect rect;
    if (!out || bytes<sizeof *out || epoch==~0u ||
        j19_dp2_init(&context,64,64) ||
        j19_dp2_plan(&context,&next,dp,n,vb,vbsize,J19_XYZ_DIFFUSE,0,events,2,&written,&end) ||
        end!=n || written!=2 || events[0].first.kind!=J19_DP2_CLEAR || events[1].first.kind!=J19_DP2_DRAW || events[1].triangles!=1 ||
        d->triangle.state.known!=31 || d->triangle.state.lighting || d->triangle.state.zenable ||
        d->triangle.state.cullmode!=1 || d->extra.known) return 1;

    if (j19_gtt_init(&arena,++epoch,0x100000,0x1000000) ||
        j19_gtt_reserve(&arena,0x100000,0x100000)) return 2;
    rc=3;
    for (i=0;i<RESOURCES;i++) {
        unsigned count=lengths[i]/4096, pfn=0x2000+16*i, j;
        if (j19_gtt_alloc(&arena,lengths[i],4096,&handle[i])) goto done;
        steps++;
        if (j19_gtt_bind(&arena,handle[i],pfn,count,writable[i])) goto done;
        steps++;
        if (j19_gtt_pin(&arena,handle[i])) goto done;
        steps++;
        if (j19_gtt_describe(&arena,handle[i],&region[i]) ||
            j19_gtt_plan(&arena,handle[i],0,count,plan,5)) goto done;
        for (j=0;j<count;j++)
            if (plan[j].index!=region[i].gpu_base/4096+j ||
                plan[j].pte!=((pfn+j)*4096u+2*writable[i]+1)) goto done;
    }
    fb.gpu_base=region[FB].gpu_base; fb.mapped_bytes=region[FB].requested_bytes;
    fb.gtt_bytes=region[FB].gtt_bytes; fb.width=64; fb.height=64;
    fb.pitch_bytes=320; fb.format=J19_BLT_LINEAR_XRGB8888;
    vertex.gpu_base=region[VB].gpu_base; vertex.mapped_bytes=region[VB].mapped_bytes;
    vertex.gtt_bytes=region[VB].gtt_bytes; vertex.byte_offset=64;
    rect.x=c->rect.left; rect.y=c->rect.top;
    rect.width=c->rect.right-rect.x; rect.height=c->rect.bottom-rect.y;
    rc=4;
    if (!region[STATUS].writable || !region[FB].writable ||
        j19_submit_init(&queue,&fb,region[RING].gpu_base,region[STATUS].gpu_base,50) ||
        j19_draw_encode(&d->triangle,&vertex,&out->draw,sizeof out->draw) ||
        !j19_target_encode(&arena,handle[FB],handle[STATES],64,64,320,&d->viewport,
                           &out->target,sizeof out->target)) goto done;
    rc=5;
    for (i=0;i<80*64;i++) out->pixels[i]=0xa5a5a5a5;
    if (j19_submit_fill(&queue,rect,c->argb,1,&f) ||
        j19_submit_poll(&queue,f,1)!=J19_Q_PENDING) goto done;
    for (i=0;i<10;i++) out->clear[i]=queue.ring[i];
    if (j19_submit_step(&queue,2,out->pixels,sizeof out->pixels) ||
        j19_submit_poll(&queue,f,2)) goto done;
    rc=0;
done:
    if (rc==5) j19_submit_recover(&queue);
    while (steps) {
        --steps;
        j19_gtt_handle h=handle[steps/3];
        int err=steps%3==2 ? j19_gtt_unpin(&arena,h) : steps%3==1 ?
            j19_gtt_unbind(&arena,h) : j19_gtt_release(&arena,h);
        if (err) return 6;
    }
    return rc;
}

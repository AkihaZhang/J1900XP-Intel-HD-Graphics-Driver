/* Test-only x86 adapter from an immutable DD7 Blt snapshot to a packet.
 * Nothing in this module refers to real DirectDraw or hardware addresses. */
#include "../ddraw/j19_dd.h"
static j19_gtt_arena a;
static unsigned epoch;
unsigned __stdcall encode_dd(unsigned bytes,unsigned index,const j19_dd_rect *to,
                              const j19_dd_rect *from,unsigned color,unsigned keyed,unsigned *out)
{
    j19_dd_surface surface[2];
    unsigned i,n=0,steps=0;
    if ((bytes!=2 && bytes!=4) || index>1 || (from && index!=1) || epoch==~0u ||
        j19_gtt_init(&a,++epoch,0x100000,0x100000)) return 0;
    for (i=0;i<2;i++) {
        j19_dd_surface *s=&surface[i];
        s->pitch=64*(bytes+i); s->width=64; s->height=64;
        s->format=bytes==2 ? J19_BLT_LINEAR_RGB565 : J19_BLT_LINEAR_XRGB8888;
        if (j19_gtt_alloc(&a,s->pitch*64,4096,&s->handle)) goto done;
        steps++;
        if (j19_gtt_bind(&a,s->handle,0x2000+i*8,bytes+i,1)) goto done;
        steps++;
        if (j19_gtt_pin(&a,s->handle)) goto done;
        steps++;
    }
    n=j19_dd_encode(&a,keyed?J19_DD_KEY:from?J19_DD_COPY:J19_DD_FILL,&surface[index],to,
                    from ? &surface[0] : 0,from,color,out,10);
done:
    while (steps) {
        --steps;
        j19_gtt_handle h=surface[steps/3].handle;
        if (steps%3==2 ? j19_gtt_unpin(&a,h) : steps%3==1 ?
            j19_gtt_unbind(&a,h) : j19_gtt_release(&a,h)) return 0;
    }
    return n;
}

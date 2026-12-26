/* Test-only register bank. Does not emulate command execution or memory
 * ordering. It checks which actions happen before and after a TAIL write. */
#ifndef J19_MODEL_BUS_H
#define J19_MODEL_BUS_H
#include "../engine/j19_port.h"
typedef struct {
    unsigned memory[2][1024],head[2],tail[2],done[2][2],ring[2],hw[2],ctl[2];
    unsigned epoch,steps,stop_at,puts,kicks,reads,release,acquire,receipts;
    unsigned dirty,posted,armed,torn,drop,move;
} j19_model;
static int bus_step(j19_model *m) { return ++m->steps!=m->stop_at; }
static int owns(void *cookie,unsigned epoch)
{
    j19_model *m=cookie;
    return bus_step(m) && m->epoch==epoch;
}
static int reg_read(void *cookie,unsigned reg,unsigned *out)
{
    j19_model *m=cookie;
    if (!bus_step(m)) return 0;
    m->reads++;
    if (reg==0x4080 || reg==0x4280) *out=m->hw[reg==0x4280];
    else {
        unsigned i=reg>=0x22000;
        switch (reg-(i?0x22000u:0x2000u)) {
        case 0x30: *out=m->tail[i]; m->posted=0; break;
        case 0x34: *out=m->head[i]; break;
        case 0x38: *out=m->ring[i]; break;
        case 0x3c: *out=m->ctl[i]; break;
        default: return 0;
        }
    }
    return 1;
}
static int reg_put(void *cookie,unsigned engine,unsigned off,const unsigned *p,unsigned count)
{
    j19_model *m=cookie;
    if (!bus_step(m) || engine<1 || engine>2 || !count || off>=4096 || (off&7) ||
        (count&1) || count>(4096-off)/4 || m->posted) return 0;
    m->puts++;
    for (unsigned i=0;i<count;i++) m->memory[engine-1][off/4+i]=p[i];
    m->dirty=engine;
    m->armed=0;
    return 1;
}
static int reg_sync(void *cookie,unsigned how)
{
    j19_model *m=cookie;
    if (!bus_step(m)) return 0;
    if (how==J19_ACQUIRE) { m->acquire++; return 1; }
    if (how!=J19_RELEASE || !m->dirty) return 0;
    m->release++;
    m->armed=m->dirty;
    if (m->move) m->ring[m->dirty-1]+=4096;
    m->dirty=0;
    return 1;
}
static int reg_tail(void *cookie,unsigned reg,unsigned offset)
{
    j19_model *m=cookie;
    if (!bus_step(m) || (reg!=0x2030 && reg!=0x22030) || m->dirty ||
        m->posted || (offset&7) || offset>=4096) return 0;
    unsigned i=reg==0x22030;
    if (m->armed!=i+1) return 0;
    m->armed=0; m->posted=1; m->kicks++;
    if (!m->drop) m->tail[i]=offset;
    return 1;
}
static int receipt(void *cookie,unsigned off,unsigned *serial,unsigned *generation)
{
    j19_model *m=cookie;
    if (!bus_step(m) || m->posted || (off!=0 && off!=64) || m->receipts>=m->acquire)
        return 0;
    ++m->receipts;
    *serial=m->done[off/64][0]+(m->torn && !(m->receipts&1));
    *generation=m->done[off/64][1];
    return 1;
}
static const j19_bus bus_ops={owns,reg_read,reg_put,reg_sync,reg_tail,receipt};
static int page_for_test(j19_gtt_arena *a,unsigned pfn,unsigned rw,
                         j19_gtt_handle *h,unsigned *base)
{
    j19_gtt_region g;
    if (j19_gtt_alloc(a,4096,0x20000,h) || j19_gtt_bind(a,*h,pfn,1,rw) ||
        j19_gtt_pin(a,*h) || j19_gtt_describe(a,*h,&g)) return 0;
    *base=g.gpu_base;
    return 1;
}
static int bus_setup(j19_model *m,j19_gtt_arena *a,j19_channel channels[2],const j19_flow *q)
{
    m->epoch=a->epoch;
    for (unsigned i=0;i<2;i++) {
        if (!page_for_test(a,0x2100+2*i,0,&channels[i].ring,m->ring+i) ||
            !page_for_test(a,0x2101+2*i,1,&channels[i].hwsp,m->hw+i)) return 0;
        m->tail[i]=q->tail[i];
        m->head[i]=(0x7ffu<<21)|m->tail[i]; /* force 11-bit rollover */
        m->ctl[i]=1;
    }
    return 1;
}
static void bus_finish(j19_model *m,unsigned ix,unsigned serial,unsigned epoch)
{
    unsigned wrap=(m->head[ix]&0xffe00000u)+((m->tail[ix]<(m->head[ix]&4095))<<21);
    m->head[ix]=wrap|m->tail[ix];
    m->done[ix][0]=serial;
    m->done[ix][1]=epoch;
}
#endif

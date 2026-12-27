#ifndef J19_MODEL_PT_H
#define J19_MODEL_PT_H
#include "../gtt/j19_resident.h"
/* Separate CPU and translated views. The new entries are visible to the
 * simulated GT only after a CPU barrier and posted invalidation read. */
enum { PT_ENTRIES=512, PT_BASE=0x100000, PT_LIMIT=0x300000, PT_SCRATCH=0x7000001 };
typedef struct j19_pt_model {
    unsigned epoch,idle,stores,flushes,steps,fail,before,dirty,posted,bad;
    unsigned cpu[PT_ENTRIES],gpu[PT_ENTRIES];
} j19_pt_model;
static void pt_init(j19_pt_model *m,unsigned epoch)
{
    m->epoch=epoch;
    m->idle=1;
    m->stores=m->flushes=m->steps=m->fail=m->before=m->dirty=m->posted=m->bad=0;
    for (unsigned i=0;i<PT_ENTRIES;i++) m->cpu[i]=m->gpu[i]=PT_SCRATCH;
}
static int pt_idle(void *p,unsigned epoch,unsigned start,unsigned end)
{
    j19_pt_model *m=p;
    return ++m->steps!=m->fail && m->idle && epoch==m->epoch &&
        start==PT_BASE && end==PT_LIMIT;
}
static int pt_index(j19_pt_model *m,unsigned reg,unsigned *i)
{
    const unsigned base=0x200000+PT_BASE/1024;
    if (reg<base || reg>=base+4*PT_ENTRIES || (reg&3)) {
        ++m->bad;
        return 0;
    }
    *i=(reg-base)/4;
    return 1;
}
static int pt_read(void *p,unsigned reg,unsigned *value)
{
    j19_pt_model *m=p;
    unsigned i;
    if (!m->idle || (++m->steps==m->fail && m->before)) return 0;
    if (reg==0x101008) {
        if (!m->posted || m->dirty) { ++m->bad; return 0; }
        for (i=0;i<PT_ENTRIES;i++) m->gpu[i]=m->cpu[i];
        m->posted=0;
        ++m->flushes;
        *value=0;
    } else {
        if (!pt_index(m,reg,&i)) return 0;
        *value=m->cpu[i];
    }
    return m->steps!=m->fail;
}
static int pt_write(void *p,unsigned reg,unsigned value)
{
    j19_pt_model *m=p;
    unsigned i;
    if (!m->idle || (++m->steps==m->fail && m->before)) return 0;
    if (reg==0x101008) {
        if (value!=1 || m->dirty) { ++m->bad; return 0; }
        m->posted=1;
    } else {
        if (!pt_index(m,reg,&i)) return 0;
        m->cpu[i]=value;
        ++m->stores;
        m->dirty=1;
    }
    return m->steps!=m->fail;
}
static int pt_publish(void *p)
{
    j19_pt_model *m=p;
    if (!m->idle || (++m->steps==m->fail && m->before)) return 0;
    m->dirty=0;
    return m->steps!=m->fail;
}
static const j19_pt_ops pt_ops={pt_idle,pt_read,pt_write,pt_publish};
#endif

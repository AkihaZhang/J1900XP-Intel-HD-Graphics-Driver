/* Exercise exactly the port used by the x86 HAL, with a bounded test bus.
 * Tests do not program hardware. Each injected error must latch permanently. */
#include "../tests/model_bus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned U;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"port %d: %s\n",__LINE__,#x); exit(1); } } while (0)

static j19_model m;
static j19_port p;
static j19_channel channels[2];
static j19_flow q;
static j19_post post;
static j19_gtt_arena arena;
static j19_gtt_handle status;
static j19_sample sample;
static U epochs;

static void setup(void)
{
    U base;
    memset(&m,0,sizeof m);
    memset(&p,0,sizeof p);
    memset(&sample,0,sizeof sample);
    memset(m.memory,0xcc,sizeof m.memory);
    CHECK(!j19_gtt_init(&arena,++epochs,0x100000,0x200000));
    CHECK(page_for_test(&arena,0x2000,1,&status,&base));
    CHECK(!j19_flow_init(&q,&arena,status,4088,4080,50));
    CHECK(bus_setup(&m,&arena,channels,&q));
    CHECK(q.address==base);
}

static int attach(void)
{
    return j19_port_open(&p,&bus_ops,&m,&arena,status,channels,&q);
}

static void stage_blt(U engine,U now,U keyed)
{
    /* One private, structurally valid fixture. No blit or render execution. */
    j19_job j={0};
    const j19_job *list[]={&j};
    j.engine=engine;
    j.address=q.address+64*(engine-1);
    j.serial=q.next;
    j.epoch=arena.epoch;
    if (engine==J19_RCS) {
        j.length=2;
        j.ring[0]=0x18800000;
        j.ring[1]=0x190000;
    } else if (keyed) {
        j.length=14;
        j.ring[0]=0x5cf20008; j.ring[1]=0x03cc0100;
        j.ring[3]=0x400040; j.ring[4]=0x1b0000;
        j.ring[6]=0x100; j.ring[7]=0x1c0000;
        j.ring[8]=j.ring[9]=0x00ff00ff;
        j.ring[10]=0x13004002; j.ring[11]=j.address|4;
        j.ring[12]=j.serial; j.ring[13]=j.epoch;
    } else {
        j.length=10;
        j.ring[0]=0x54300004; j.ring[1]=0x03f00100;
        j.ring[3]=0x400040; j.ring[4]=0x1b0000; j.ring[5]=0xff123456;
        j.ring[6]=0x13004002; j.ring[7]=j.address|4;
        j.ring[8]=j.serial; j.ring[9]=j.epoch;
    }
    CHECK(!j19_flow_start(&q,list,1,now,&post));
}
static void stage(U engine,U now) { stage_blt(engine,now,0); }

static void latched(void)
{
    U steps=m.steps,state=p.state;
    CHECK(state>J19_PORT_READY && !attach());
    CHECK(!j19_port_post(&p,&q,&post));
    CHECK(!j19_port_sample(&p,&q,post.engine,&sample));
    CHECK(m.steps==steps && state==p.state);
}

static void inject(void)
{
    setup(); CHECK(attach());
    U opened=m.steps;
    stage(J19_BCS,0);
    CHECK(j19_port_post(&p,&q,&post));
    U posted=m.steps;
    bus_finish(&m,1,q.next,q.epoch);
    CHECK(j19_port_sample(&p,&q,J19_BCS,&sample));
    U total=m.steps;
    CHECK(opened>0 && posted>opened && total>posted);
    for (U i=1;i<=total;i++) {
        setup();
        m.stop_at=i;
        int ok=attach();
        if (i<=opened) {
            CHECK(!ok && !m.puts && !m.kicks);
        } else {
            CHECK(ok);
            stage(J19_BCS,0);
            ok=j19_port_post(&p,&q,&post);
            if (i<=posted) {
                CHECK(!ok && m.kicks==(i==posted));
                if (i>=posted-1) CHECK(p.state==J19_PORT_KICK && p.busy);
            } else {
                CHECK(ok && m.kicks==1);
                bus_finish(&m,1,q.next,q.epoch);
                CHECK(!j19_port_sample(&p,&q,J19_BCS,&sample));
            }
        }
        CHECK(m.steps==i && q.next==1 && p.next==1);
        latched();
    }
    printf("PASS: port faults at all %u bus operations (%u attach, %u post, %u sample)\n",
           total,opened,posted-opened,total-posted);
}

static void bad_attach(void)
{
    for (U i=0;i<16;i++) {
        setup();
        switch (i) {
        case 0: channels[0].hwsp=status; break;
        case 1: channels[1].hwsp=channels[0].hwsp; m.hw[1]=m.hw[0]; break;
        case 2: channels[1].ring=channels[0].ring; m.ring[1]=m.ring[0]; break;
        case 3: m.ctl[0]=0; break;
        case 4: m.ctl[1]=0x1001; break; /* 8 KiB */
        case 5: m.ctl[0]|=1u<<11; break;
        case 6: m.ctl[1]|=1u<<10; break;
        case 7: m.ring[0]+=4096; break;
        case 8: m.hw[1]+=4096; break;
        case 9: m.head[0]^=8; break;
        case 10: m.head[0]|=1; break;
        case 11: m.tail[1]|=4; break;
        case 12: m.done[1][0]=1; break;
        case 13: m.done[0][1]=arena.epoch; break;
        case 14: m.epoch=0; break;
        case 15: CHECK(!j19_gtt_unpin(&arena,channels[0].ring)); break;
        }
        CHECK(!attach() && !m.puts && !m.kicks);
        latched();
    }
}
static void bad_post(void)
{
    for (U i=0;i<17;i++) {
        setup(); CHECK(attach());
        stage(J19_BCS,0);
        switch (i) {
        case 0: post.start-=8; break;
        case 1: post.count=UINT_MAX; break;
        case 2: post.pad=0; break;
        case 3: post.tail=24; break;
        case 4: post.engine=0; break;
        case 5: post.words[4]^=4096; break;
        case 6: q.next=2; break;
        case 7: m.ctl[1]=3; break;
        case 8: m.hw[1]^=4096; break;
        case 9: m.head[1]^=1u<<21; break;
        case 10: m.tail[1]-=8; break;
        case 11: CHECK(!j19_gtt_unpin(&arena,status)); break;
        case 12: CHECK(!j19_gtt_unpin(&arena,channels[1].hwsp)); break;
        case 13: m.epoch=0; break;
        case 14: m.move=1; break;
        case 15: m.drop=1; break;
        case 16: q.index=UINT_MAX; break;
        }
        CHECK(!j19_port_post(&p,&q,&post));
        CHECK(m.kicks==(i==15) && m.puts==((i==14 || i==15)?2u:0u));
        latched();
    }
}
static void bad_sample(void)
{
    for (U i=0;i<11;i++) {
        setup(); CHECK(attach());
        stage(J19_BCS,0);
        CHECK(j19_port_post(&p,&q,&post));
        U engine=J19_BCS;
        bus_finish(&m,1,q.next,q.epoch);
        switch (i) {
        case 0: m.head[1]^=1u<<21; break;
        case 1: m.head[1]+=4; break;
        case 2: m.tail[1]+=8; break;
        case 3: m.epoch=0; break;
        case 4: m.hw[1]=q.address; break;
        case 5: engine=J19_RCS; break;
        case 6: CHECK(!j19_gtt_unpin(&arena,channels[1].ring)); break;
        case 7: q.jobs[0].serial++; break;
        case 8: m.head[1]|=2; break;
        case 9: /* Agreement of two changed tails is insufficient. */
            q.tail[1]=m.tail[1]=m.head[1]=16; break;
        case 10: /* A sampled HEAD cannot step backwards within a job. */
            m.head[1]=16;
            CHECK(j19_port_sample(&p,&q,engine,&sample));
            CHECK(j19_flow_advance(&q,&sample,1,&post)==J19_FLOW_WAIT);
            m.head[1]=12;
            break;
        }
        CHECK(!j19_port_sample(&p,&q,engine,&sample));
        CHECK(p.next==1 && p.busy==J19_BCS && m.kicks==1);
        latched();
    }
}

static void wrap_and_receipts(void)
{
    U wraps[2]={0,0};
    setup(); CHECK(attach());
    for (U i=0;i<40000;i++) {
        U ix=(i%3)!=2,engine=ix+1;
        U start=m.tail[ix],n=q.next,now=UINT_MAX-16+13*i;
        stage_blt(engine,now,i&1);
        U tail=post.tail;
        if (tail<start) ++wraps[ix];
        CHECK(j19_port_post(&p,&q,&post));
        CHECK(m.kicks==i+1 && m.release==i+1 && !m.dirty && !m.posted);
        U at=post.pad?0:start/4;
        for (U j=0;j<post.pad/4;j++) CHECK(!m.memory[ix][start/4+j]);
        CHECK(!memcmp(m.memory[ix]+at,post.words,4*post.count));
        /* Observe stale receipt, updated HEAD only, stale epoch, a torn
         * receipt, then the real event. Do not post another job early. */
        CHECK(j19_port_sample(&p,&q,engine,&sample) && sample.head==start);
        CHECK(j19_flow_advance(&q,&sample,now+1,&post)==J19_FLOW_WAIT && !post.count);
        bus_finish(&m,ix,n-1,q.epoch);
        CHECK(j19_port_sample(&p,&q,engine,&sample) && sample.head==tail);
        CHECK(j19_flow_advance(&q,&sample,now+2,&post)==J19_FLOW_WAIT);
        m.done[ix][0]=n; m.done[ix][1]=q.epoch-1;
        CHECK(j19_port_sample(&p,&q,engine,&sample));
        CHECK(j19_flow_advance(&q,&sample,now+3,&post)==J19_FLOW_WAIT);
        m.done[ix][1]=q.epoch; m.torn=1;
        CHECK(j19_port_sample(&p,&q,engine,&sample) && sample.serial!=sample.serial_again);
        CHECK(j19_flow_advance(&q,&sample,now+4,&post)==J19_FLOW_WAIT);
        CHECK(p.next==n && q.next==n && p.busy==engine);
        m.torn=0;
        CHECK(j19_port_sample(&p,&q,engine,&sample));
        CHECK(!j19_flow_advance(&q,&sample,now+5,&post));
        CHECK(!p.busy && p.next==q.next && q.next==n+1 && p.cursor[ix].tail==tail);
        CHECK(p.cursor[ix].wraps==((wraps[ix]+0x7ff)&0x7ff));
    }
    CHECK(wraps[0]>20 && wraps[1]>250 && m.kicks==40000);
    printf("PASS: %u serialized MMIO posts, %u RCS and %u BCS wraps, stale/torn receipts\n",
           m.kicks,wraps[0],wraps[1]);
}

int main(void)
{
    inject(); bad_attach(); bad_post(); bad_sample(); wrap_and_receipts();
    return 0;
}

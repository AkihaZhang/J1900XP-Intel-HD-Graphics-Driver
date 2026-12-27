/* Synthetic owner for the exact HAL objects linked into j19disp.dll.
 * This file and the CPU queue never enter the installed driver. */
#include "../hal/j19_d3d.h"
#include "../submit/j19_submit.h"
#include "model_bus.h"
#include "model_pt.h"
enum { SLOT_BYTES=65536, RING=0x100000, STATUS=0x101000 };
static j19_link link;
static j19_device device;
static j19_render render;
static unsigned char snapshots[4][65536];
static unsigned lengths[4], owner[4], planned, pages, posts;
static j19_port port;
static j19_model bank;
static unsigned upload[J19_EVENTS][J19_DRAW_STORAGE/4];
static j19_gtt_arena arena;
static j19_page_table table;
static j19_pt_model translations;
static j19_queue queue;
static j19_fence fence;
static unsigned pixels[J19_SURFACES][SLOT_BYTES/4];
static unsigned char frozen[J19_SURFACES][SLOT_BYTES];
static unsigned now, pid, live, maps, jobs, fault, process_base, bad, epoch;

static unsigned process(j19_device *d)
{
    (void)d;
    return pid;
}
static unsigned index_of(j19_device *d,j19_surface *s)
{
    return (unsigned)(s-d->surfaces);
}
static BOOL allocate(j19_device *d,j19_surface *s)
{
    unsigned i=index_of(d,s), n=(s->bytes+4095)>>12;
    j19_gtt_handle h;
    j19_gtt_entry plan[SLOT_BYTES/4096];
    if (s->bytes>SLOT_BYTES || j19_gtt_alloc(d->arena,s->bytes,4096,&h)) return FALSE;
    if (fault==1 || j19_gtt_bind(d->arena,h,0x3000+i*16,n,1)) goto fail_bind;
    if (fault==2 || j19_gtt_pin(d->arena,h)) goto fail_pin;
    if (j19_gtt_plan(d->arena,h,0,n,plan,SLOT_BYTES/4096)) {
        j19_gtt_unpin(d->arena,h);
        goto fail_pin;
    }
    s->image.handle=h;
    s->offset=0x10000+i*SLOT_BYTES+(fault==19);
    j19_zero(pixels[i],s->bytes);
    if (s->buffer_kind) j19_zero(frozen[i],s->bytes);
    ++live;
    return TRUE;
fail_pin:
    j19_gtt_unbind(d->arena,h);
fail_bind:
    j19_gtt_release(d->arena,h);
    return FALSE;
}
static BOOL release(j19_device *d,j19_surface *s)
{
    j19_gtt_handle h=s->image.handle;
    if (fault==17 || fault==19) return FALSE;
    if (!live || j19_gtt_unpin(d->arena,h) || j19_gtt_unbind(d->arena,h) ||
        j19_gtt_release(d->arena,h)) ++bad;
    else --live;
    return TRUE;
}
static ULONG_PTR map(j19_device *d,j19_surface *s,ULONG_PTR base,DWORD flags,const j19_dd_rect *r)
{
    (void)flags; (void)r;
    if (!pid || pid!=s->owner || base!=process_base) return 0;
    ++maps;
    return (fault==3 || fault==20) ? 0x90000000u : (ULONG_PTR)pixels[index_of(d,s)];
}
static BOOL unmap(j19_device *d,j19_surface *s)
{
    if (fault==16 || fault==20) return FALSE;
    if (!maps) ++bad;
    else --maps;
    unsigned i=index_of(d,s);
    if (s->buffer_kind && s->locked) j19_copy(frozen[i],pixels[i],s->bytes);
    return TRUE;
}
static const unsigned char *buffer_copy(j19_device *d,j19_surface *s)
{
    if (!s->buffer_kind || s->locked || s->bytes>SLOT_BYTES || s->owner!=pid) {
        ++bad;
        return NULL;
    }
    return frozen[index_of(d,s)];
}
static BOOL snapshot(j19_device *d,j19_surface *v,j19_blt_surface *b)
{
    j19_gtt_region g;
    if (j19_gtt_describe(d->arena,v->image.handle,&g)) return FALSE;
    b->gpu_base=g.gpu_base; b->mapped_bytes=g.mapped_bytes; b->gtt_bytes=g.gtt_bytes;
    b->width=v->image.width; b->height=v->image.height;
    b->pitch_bytes=v->image.pitch; b->format=v->image.format;
    return TRUE;
}
static HRESULT blt(j19_device *d,j19_surface *dst,j19_surface *src,
                   const j19_job *job)
{
    const unsigned *cmd=job->ring;
    unsigned n=job->length-4;
    if (job->engine!=J19_BCS || job->serial!=d->submitted+1 || job->epoch!=epoch ||
        cmd[n]!=0x13004002 || cmd[n+1]!=(job->address|4) ||
        cmd[n+2]!=job->serial || cmd[n+3]!=epoch) return DDERR_SURFACELOST;
    j19_blt_surface b;
    j19_blt_rect r;
    unsigned sx=cmd[5]&65535, sy=cmd[5]>>16;
    if (fault==4) return DDERR_WASSTILLDRAWING;
    if ((src?(n!=8 && n!=10):n!=6) || d->writing || !snapshot(d,dst,&b) ||
        j19_submit_init(&queue,&b,RING,STATUS,50)) return DDERR_SURFACELOST;
    r.x=cmd[2]&65535; r.y=cmd[2]>>16;
    r.width=(cmd[3]&65535)-r.x; r.height=(cmd[3]>>16)-r.y;
    if (!src) {
        if (j19_submit_fill(&queue,r,cmd[5],now,&fence)) return DDERR_SURFACELOST;
    } else if (n==10) {
        if (src!=dst && (!snapshot(d,src,&b) || j19_submit_set_source(&queue,&b)))
            return DDERR_SURFACELOST;
        if (j19_submit_key(&queue,r,sx,sy,cmd[8],src!=dst,now,&fence))
            return DDERR_SURFACELOST;
    } else if (src==dst) {
        if (j19_submit_copy(&queue,r,sx,sy,now,&fence)) return DDERR_SURFACELOST;
    } else if (!snapshot(d,src,&b) || j19_submit_set_source(&queue,&b) ||
               j19_submit_transfer(&queue,r,sx,sy,now,&fence)) return DDERR_SURFACELOST;
    for (unsigned i=0;i<n;i++) if (cmd[i]!=queue.ring[i]) return DDERR_SURFACELOST;
    ++jobs;
    if (fault==5) queue.ring[4]^=4096;
    return DD_OK;
}
static unsigned milliseconds(j19_device *d) { (void)d; return now; }
static BOOL post(j19_device *d,const j19_post *p)
{
    if (translations.dirty || translations.posted || translations.bad) return FALSE;
    if (!j19_port_post(&port,&d->flow,p)) return FALSE;
    translations.idle=0;
    ++posts;
    return fault!=12 && !(fault==13 && d->flow.index);
}
static BOOL sample(j19_device *d,unsigned engine,BOOL wait,j19_sample *s)
{
    unsigned ix=engine-1;
    if (ix>=2 || fault==11) return FALSE;
    const j19_job *j=d->flow.jobs+d->flow.index;
    if (wait || fault==15) {
        if (!render.count) {
            j19_surface *dst=d->writing, *src=d->reading;
            if (dst==src) src=NULL;
            if (j19_submit_step_pair(&queue,now,pixels[index_of(d,dst)],dst->bytes,
                    src?pixels[index_of(d,src)]:NULL,src?src->bytes:0) ||
                j19_submit_poll(&queue,fence,now)) return FALSE;
        }
        /* For 3D the only thing simulated here is status writeback.
         * Read it from the staged packet, never from expected results. */
        unsigned at=(bank.tail[ix]/4+1024-j->length)%1024;
        const unsigned *data=bank.memory[ix]+at;
        if (j->engine==J19_RCS) {
            const j19_batch *b=&render.plan[d->flow.index].batch;
            if (data[0]!=0x18800000 || data[1]!=b->pipe.base+4096) return FALSE;
            data=upload[d->flow.index]+1024+b->count-4;
            if (data[0]!=j->address) return FALSE;
            bus_finish(&bank,ix,data[1],data[2]);
        } else {
            if (data[j->length-3]!=(j->address|4)) return FALSE;
            bus_finish(&bank,ix,data[j->length-2],data[j->length-1]);
        }
        translations.idle=1;
    }
    bank.torn=fault==14;
    return j19_port_sample(&port,&d->flow,engine,s);
}
static BOOL quiesce(j19_device *d)
{
    if (fault==6) return FALSE;
    if (!render.count && d->writing && j19_submit_recover(&queue)) return FALSE;
    translations.idle=1;
    return TRUE;
}
static const j19_backend ops={process,allocate,release,map,unmap,blt,milliseconds,post,sample,quiesce};

static const unsigned char *capture(j19_device *d,unsigned kind,const void *token,
                                     unsigned off,unsigned n)
{
    unsigned i=kind-1;
    if (i>=4 || (unsigned)token!=0x90000000u+kind || owner[i]!=d->ops->process(d) ||
        off>lengths[i] || n>lengths[i]-off) return NULL;
    return snapshots[i]+off;
}
static BOOL acquire_page(j19_device *d,j19_gtt_handle *h)
{
    if (fault==7 || (fault==8 && pages) || j19_gtt_alloc(d->arena,J19_DRAW_STORAGE,4096,h)) return FALSE;
    if (j19_gtt_bind(d->arena,*h,0x4000+pages*J19_DRAW_PAGES,J19_DRAW_PAGES,0)) goto bind_error;
    if (j19_gtt_pin(d->arena,*h)) goto pin_error;
    ++pages;
    return TRUE;
pin_error:
    j19_gtt_unbind(d->arena,*h);
bind_error:
    j19_gtt_release(d->arena,*h);
    return FALSE;
}
static BOOL release_page(j19_device *d,j19_gtt_handle h)
{
    if (fault==18) return FALSE;
    if (!pages || j19_gtt_unpin(d->arena,h) || j19_gtt_unbind(d->arena,h) ||
        j19_gtt_release(d->arena,h)) ++bad;
    else --pages;
    return TRUE;
}
static HRESULT prepare_plan(j19_device *d,const j19_plan *plans,unsigned n)
{
    if (!n || plans!=render.plan || d->writing || fault==10) return DDERR_SURFACELOST;
    if (fault==9) return DDERR_WASSTILLDRAWING;
    for (unsigned i=0,k=0;i<n;i++) {
        unsigned slot=plans[i].target_slot;
        if (slot>=J19_SURFACES || !(d->held&(1u<<slot)) ||
            !(d->surfaces[slot].caps&(DDSCAPS_3DDEVICE|DDSCAPS_OFFSCREENPLAIN|DDSCAPS_TEXTURE))) return DDERR_SURFACELOST;
        if (plans[i].kind!=J19_DP2_DRAW) continue;
        if (!j19_engine_image(&arena,render.state[k++],&plans[i].batch,&plans[i].job,
                              upload[i],sizeof upload[i])) return DDERR_SURFACELOST;
    }
    for (unsigned i=0;i<n;i++)
        if (plans[i].job.epoch!=epoch || plans[i].job.serial!=d->submitted+1+i)
            return DDERR_SURFACELOST;
    planned+=n;
    return DD_OK;
}
DWORD APIENTRY fixture(unsigned action,unsigned arg,unsigned *out)
{
    j19_device *d=&device;
    switch (action) {
    case 0: {
        j19_channel channels[2];
        j19_gtt_handle scratch;
        unsigned unused;
        if (live || maps || pages || d->enabled || (arg!=4 && arg!=2 && arg!=32) ||
            j19_gtt_init(&arena,++epoch,RING,0x200000) ||
            j19_gtt_reserve(&arena,RING,8192)) return 0;
        j19_zero(d,sizeof *d);
        d->ops=&ops; d->arena=&arena; d->table=&table;
        if (j19_gtt_alloc(&arena,4096,4096,&d->status) ||
            j19_gtt_bind(&arena,d->status,0x2000,1,1) ||
            j19_gtt_pin(&arena,d->status) ||
            j19_flow_init(&d->flow,&arena,d->status,0,0,50)) return 0;
        posts=0;
        j19_zero(&bank,sizeof bank);
        j19_zero(&port,sizeof port);
        j19_zero(&table,sizeof table);
        pt_init(&translations,epoch);
        if (!bus_setup(&bank,&arena,channels,&d->flow) ||
            !page_for_test(&arena,PT_SCRATCH>>12,0,&scratch,&unused) ||
            j19_pt_open(&table,&arena,scratch,&pt_ops,&translations) ||
            j19_pt_install(&table,d->status)) return 0;
        for (unsigned i=0;i<2;i++)
            if (j19_pt_install(&table,channels[i].ring) ||
                j19_pt_install(&table,channels[i].hwsp)) return 0;
        if (!j19_port_open(&port,&bus_ops,&bank,&arena,d->status,channels,&d->flow)) return 0;
        planned=0;
        j19_zero(lengths,sizeof lengths);
        if (arg==32) {
            arg=4;
            d->render=&render;
            render.mode=J19_CONSTANT_ABSOLUTE; render.urb_kb=16;
            render.buffer=buffer_copy;
            render.acquire=acquire_page; render.release=release_page;
            render.capture=capture; render.prepare=prepare_plan;
        }
        d->bpp=arg; d->width=800; d->height=600; d->pitch=800*arg;
        d->budget=SLOT_BYTES*J19_SURFACES;
        pid=77; now=jobs=fault=bad=0;
        link.device=d;
        process_base=(unsigned)pixels-0x10000;
        out[0]=(unsigned)&link; out[1]=(unsigned)DrvGetDirectDrawInfo;
        out[2]=(unsigned)DrvEnableDirectDraw; out[3]=(unsigned)DrvDisableDirectDraw;
        out[4]=process_base;
        return 1;
    }
    case 1: now+=arg; return j19_ready(d,NULL,TRUE);
    case 2:
        out[0]=live; out[1]=maps; out[2]=jobs; out[3]=d->used;
        out[4]=d->lost; out[5]=d->enabled; out[6]=bad;
        out[7]=(unsigned)queue.ring;
        return 1;
    case 3: pid=arg; return 1;
    case 4: fault=arg; return 1;
    case 5: { /* Test-only copy. Only an input snapshot index is exposed to DP2. */
        unsigned n=out[0];
        if (!arg || arg>4 || n>65536) return 0;
        j19_copy(snapshots[arg-1],out+1,n);
        lengths[arg-1]=n;
        owner[arg-1]=pid;
        return 0x90000000u+arg;
    }
    case 6:
        out[0]=planned; out[1]=pages; out[2]=render.count; out[3]=bad;
        return 1;
    case 7:
        if (arg>=render.count) return 0;
        return (unsigned)&render.plan[arg];
    case 8:
        if (arg>=render.count) return 0;
        return (unsigned)&render.plan[arg].job;
    case 9: {
        if (arg>=render.count || render.plan[arg].kind!=J19_DP2_DRAW) return 0;
        j19_copy(out,upload[arg],J19_DRAW_STORAGE);
        return 1;
    }
    case 10:
        out[0]=posts; out[1]=d->flow.index; out[2]=d->flow.count;
        out[3]=bank.done[0][0]; out[4]=bank.done[1][0]; out[5]=d->submitted;
        out[6]=d->flow.fault;
        return 1;
    case 11: return j19_gtt_unpin(&arena,d->status)==J19_GTT_OK;
    case 12: return j19_gtt_pin(&arena,d->status)==J19_GTT_OK;
    case 13:
        out[0]=table.state; out[1]=table.count; out[2]=translations.stores;
        out[3]=translations.flushes; out[4]=translations.steps; out[5]=translations.bad;
        out[6]=translations.idle; out[7]=posts;
        return 1;
    case 14:
        translations.fail=arg?translations.steps+arg:0;
        return 1;
    case 15: {
        if (arg>=J19_SURFACES || !d->surfaces[arg].backed) return 0;
        const j19_pt_span *s=table.span+d->surfaces[arg].image.handle.slot;
        if (!s->pages) return 0;
        translations.cpu[s->first-(PT_BASE>>12)]^=0x4000;
        return 1;
    }
    default: return 0;
    }
}

#include "j19_target.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static j19_gtt_arena arena;
static j19_gtt_handle get(unsigned bytes,unsigned page,unsigned write)
{
    j19_gtt_handle h;
    assert(!j19_gtt_alloc(&arena,bytes,4096,&h));
    assert(!j19_gtt_bind(&arena,h,page,(bytes+4095)/4096,write));
    assert(!j19_gtt_pin(&arena,h));
    return h;
}

int main(void)
{
    j19_target_fragment t, before;
    j19_gtt_handle fb, state, small;
    j19_dp2_rect r={1,2,4,9};
    unsigned i;
    assert(!j19_gtt_init(&arena,1,0x100000,0x1000000));
    fb=get(320*64,0x1000,1); state=get(4096,0x1010,0); small=get(319,0x1020,0);
    assert(j19_target_encode(&arena,fb,state,64,64,320,&r,&t,sizeof t));
    assert(t.page[16]==0x23000000 && t.page[17]==0x101000 && t.page[18]==0x3f003f);
    assert(t.page[19]==319 && t.page[21]==65536 && t.page[32]==64);
    assert(t.page[48]==0x3fc00000 && t.page[49]==0xc0600000);
    assert(t.page[51]==0x40200000 && t.page[52]==0x40b00000);
    assert(t.page[72]==0x20001 && t.page[73]==0x80003);
    assert(t.state_base==0x108000 && t.pointers[10]==0x003f003f);
    assert(j19_target_color(&arena,fb,state,64,64,128,2,&r,&t,sizeof t));
    assert(t.page[16]==0x24000000 && t.page[19]==127);
    before=t;
    assert(!j19_target_color(&arena,fb,state,64,64,128,4,&r,&t,sizeof t));
    assert(!j19_target_color(&arena,fb,state,64,64,128,1,&r,&t,sizeof t));
    assert(!j19_target_color(&arena,fb,state,65,64,128,2,&r,&t,sizeof t));
    assert(!j19_target_color(&arena,fb,state,64,161,128,2,&r,&t,sizeof t));
    for (i=0;i<sizeof t;i++) assert(!j19_target_encode(&arena,fb,state,64,64,320,&r,&t,i));
    assert(!j19_target_encode(&arena,fb,small,64,64,320,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,state,fb,64,64,320,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,fb,fb,64,64,320,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,fb,state,64,65,320,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,fb,state,64,64,192,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,fb,state,64,64,319,&r,&t,sizeof t));
    assert(!j19_target_encode(&arena,fb,state,~0u,64,320,&r,&t,sizeof t));
    r.right=65;
    assert(!j19_target_encode(&arena,fb,state,64,64,320,&r,&t,sizeof t));
    assert(!memcmp(&t,&before,sizeof t));
    for (i=1;i<=64;i++) {
        float x=i*0.5f;
        r.left=0; r.right=i;
        assert(j19_target_encode(&arena,fb,state,64,64,320,&r,&t,sizeof t));
        assert(!memcmp(t.page+48,&x,4) && !memcmp(t.page+51,&x,4));
    }
    assert(!j19_gtt_unpin(&arena,fb));
    assert(!j19_target_encode(&arena,fb,state,64,64,320,&r,&t,sizeof t));
    puts("PASS: Gen7 linear render target, binding table, viewport, scissor and bounds");
    return 0;
}

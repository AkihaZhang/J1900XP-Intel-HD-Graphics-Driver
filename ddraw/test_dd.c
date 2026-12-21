#include "j19_dd.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    static j19_gtt_arena a;
    j19_dd_surface s[3];
    j19_dd_rect to={11,9,43,33},from={2,3,34,27};
    unsigned i,buf[8],saved[8];
    assert(!j19_gtt_init(&a,1,0x100000,0x100000));
    for (i=0;i<3;i++) {
        assert(!j19_gtt_alloc(&a,20480-(i==2),4096,&s[i].handle));
        assert(!j19_gtt_bind(&a,s[i].handle,0x1000+5*i,5,i!=1));
        assert(!j19_gtt_pin(&a,s[i].handle));
        s[i].width=s[i].height=64; s[i].pitch=i==1 ? 256 : 320;
        s[i].format=J19_BLT_LINEAR_XRGB8888;
    }
    assert(j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,8)==8);
    assert(buf[0]==0x54f00006 && buf[1]==0x03cc0140 && buf[4]==0x101000 &&
           buf[5]==0x30002 && buf[6]==256 && buf[7]==0x108000);
    assert(j19_dd_encode(&a,2,s,&to,s,&from,0,buf,8)==8 && buf[4]==buf[7]);
    s[0].format=s[1].format=J19_BLT_LINEAR_RGB565;
    assert(j19_dd_encode(&a,1,s,&to,NULL,NULL,0xf81f,buf,6)==6);
    assert(buf[0]==0x54000004 && buf[1]==0x01f00140 && buf[5]==0xf81f);
    assert(j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,8)==8);
    assert(buf[0]==0x54c00006 && buf[1]==0x01cc0140);
    memcpy(saved,buf,sizeof buf);
    assert(!j19_dd_encode(&a,1,s,&to,NULL,NULL,65536,buf,6));
    assert(!j19_dd_encode(&a,1,s+1,&to,NULL,NULL,0,buf,6));
    assert(!j19_dd_encode(&a,1,s+2,&to,NULL,NULL,0,buf,6));
    assert(!j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,7));
    assert(!j19_dd_encode(&a,7,s,&to,s+1,&from,0,buf,8));
    from.right++;
    assert(!j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,8));
    from.right--;
    s[1].format=J19_BLT_LINEAR_XRGB8888;
    assert(!j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,8));
    s[1].format=s[0].format;
    assert(!j19_gtt_unpin(&a,s[1].handle));
    assert(!j19_dd_encode(&a,2,s,&to,s+1,&from,0,buf,8));
    assert(!memcmp(buf,saved,sizeof buf));
    puts("PASS: pinned DirectDraw fill/copy plan, RGB565 and XRGB8888, no DDI registered");
    return 0;
}

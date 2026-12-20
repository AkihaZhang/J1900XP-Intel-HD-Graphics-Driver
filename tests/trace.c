/* Test-only freestanding x86 entry point called inside Unicorn. Synthetic
 * DP2 and vertex buffers, fixed dummy allocations. Never linked to XP. */
#include "../gen7draw/j19_draw.h"
#include "../gen7/j19_blt.h"

int __stdcall trace(const unsigned char *dp, unsigned n, const unsigned char *vb,
                    unsigned color, unsigned *clear, j19_draw_fragment *draw)
{
    static const j19_draw_region region={0x123000,4096,0x10000000,64};
    static const j19_blt_surface fb={0x220000,20480,0x10000000,64,64,320,J19_BLT_LINEAR_XRGB8888};
    static const j19_blt_rect all={0,0,64,64};
    unsigned written, end;
    j19_dp2_triangle tri;
    if (j19_dp2_decode(dp,n,vb,48,J19_XYZ_DIFFUSE,&tri,1,&written,&end) ||
        written!=1 || end!=n || tri.state.known!=31 || tri.state.lighting ||
        tri.state.zenable || tri.state.cullmode!=1) return 1;
    if (j19_blt_fill(&fb,all,color,clear,6)!=6) return 2;
    if (j19_draw_encode(&tri,&region,draw,sizeof *draw)) return 3;
    return 0;
}

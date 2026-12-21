#include "j19_target.h"
typedef j19_u32 U;

/* Encode exactly n / 2 without touching the host FPU in XP kernel mode.
 * Called with n <= 32768. All half-integers in this range are exact. */
static U half(U n)
{
    U e=126;
    if (!n) return 0;
    while (!(n & 0x800000u)) { n <<= 1; e--; }
    return ((e+23u)<<23) | (n & 0x7fffffu);
}

int j19_target_encode(const j19_gtt_arena *arena, j19_gtt_handle target,
                      j19_gtt_handle states, U w, U h, U pitch,
                      const j19_dp2_rect *vp, j19_target_fragment *out, U capacity)
{
    j19_gtt_region fb, state;
    U *p,*dw,i;
    if (!arena || !vp || !out || capacity<sizeof *out ||
        !w || !h || w>16384 || h>16384 || pitch<w*4 || pitch>65536 || (pitch&63) ||
        vp->left>=vp->right || vp->top>=vp->bottom || vp->right>w || vp->bottom>h ||
        j19_gtt_describe(arena,target,&fb) || !fb.writable ||
        j19_gtt_describe(arena,states,&state) || state.writable ||
        state.gpu_base==fb.gpu_base || state.requested_bytes<4096 ||
        pitch*((h+1)&~1u)>fb.requested_bytes) return 0;

    p=out->page; dw=out->pointers;
    out->state_base=state.gpu_base;
    for (i=0;i<80;i++) p[i]=0;
    /* Linear, HALIGN_4, VALIGN_2, no auxiliary surface, 1 sample.
     * MOCS 1 as in the VF fragment. PTE snooping remains disabled. */
    p[16]=(1u<<29)|(192u<<18);
    p[17]=fb.gpu_base;
    p[18]=((h-1)<<16)|(w-1);
    p[19]=pitch-1;
    p[21]=1u<<16;
    p[32]=0x40;                  /* BT[0] -> render target */
    p[48]=half(vp->right-vp->left);
    p[49]=half(vp->bottom-vp->top)|0x80000000u;
    p[50]=0x3f800000u;           /* clip-space Z in [0,1] */
    p[51]=half(vp->left+vp->right);
    p[52]=half(vp->top+vp->bottom);
    p[56]=p[58]=0xbf800000u;
    p[57]=p[59]=p[65]=0x3f800000u;
    p[72]=(vp->top<<16)|vp->left;
    p[73]=((vp->bottom-1)<<16)|(vp->right-1);

    dw[0]=0x782a0000; dw[1]=0x80;    /* PS binding table */
    dw[2]=0x78210000; dw[3]=0xc0;    /* SF and clip viewport */
    dw[4]=0x78230000; dw[5]=0x100;   /* CC viewport */
    dw[6]=0x780f0000; dw[7]=0x120;   /* scissor */
    dw[8]=0x79000002; dw[9]=0;       /* drawing rectangle, inclusive */
    dw[10]=p[18]; dw[11]=0;
    return 1;
}

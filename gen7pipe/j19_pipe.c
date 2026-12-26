/* Valleyview PRM 2b, 2d and 7. No MMIO, floating point or user shaders. */
#include "j19_pipe.h"
#include "eu/programs.h"
typedef unsigned U;
_Static_assert(sizeof diffuse_vs==17*16 && sizeof diffuse_ps==5*16,"EU lengths");
_Static_assert(J19_VS+sizeof diffuse_vs<=J19_PS && J19_PS+sizeof diffuse_ps<=J19_VB &&
               J19_VB+J19_DRAW_VERTEX_BYTES<=4096,"state page overflow");

static void words(U *dst,const U *source,U n)
{
    for (U i=0;i<n;i++) dst[i]=source[i];
}
static int finite_matrix(const U *m)
{
    for (U i=0;i<16;i++) if ((m[i]&0x7f800000u)==0x7f800000u) return 0;
    return 1;
}
static void columns(U *out,const U *m)
{
    /* DP4 of a D3D row vector with each column, two columns per GRF. */
    for (U r=0;r<4;r++) for (U c=0;c<4;c++) out[4*c+r]=m[4*r+c];
}
static int settings(const j19_dp2_draw *d,U *blend,U *mask)
{
    static const U factors[]={0,17,1,2,18,3,19,4,20,5,21};
    const j19_dp2_state *s=&d->triangle.state;
    const j19_dp2_extra *e=&d->extra;
    U src=e->known&J19_HAS_SRCBLEND ? e->srcblend : 2;
    U dst=e->known&J19_HAS_DESTBLEND ? e->destblend : 1;
    U op=e->known&J19_HAS_BLENDOP ? e->blendop : 1;
    U color=e->known&J19_HAS_COLORWRITEENABLE ? e->colorwriteenable : 15;
    U enable=e->known&J19_HAS_ALPHABLENDENABLE ? e->alphablendenable : 0;
    if (d->triangle.fvf!=J19_XYZ_DIFFUSE || s->known!=31 || s->lighting || s->zenable ||
        s->cullmode<1 || s->cullmode>3 || (e->known&~511u) ||
        ((e->known&J19_HAS_FILLMODE) && e->fillmode!=3) ||
        ((e->known&J19_HAS_SHADEMODE) && e->shademode!=1 && e->shademode!=2) ||
        !src || src>10 || !dst || dst>10 || !op || op>5 || color>15 || enable>1 ||
        (d->transforms.known&~7u) || !finite_matrix(d->transforms.world) ||
        !finite_matrix(d->transforms.view) || !finite_matrix(d->transforms.projection))
        return 0;
    if (op>=4) src=dst=2; /* MIN/MAX use unscaled colors */
    *blend=(enable<<31)|((op-1)<<11)|(factors[src]<<5)|factors[dst];
    /* D3DCOLORWRITEENABLE is RGBA, HW write-disable bits are BGRA. */
    color^=15;
    *mask=3u | (((color&10)|((color&1)<<2)|((color&4)>>2))<<24);
    return 1;
}

int j19_pipe_encode(const j19_gtt_arena *a,const j19_dd_surface *rt,
                    j19_gtt_handle page,U mode,const j19_dp2_draw *d,
                    j19_pipe_fragment *out,U bytes)
{
    j19_gtt_region state;
    j19_draw_region vb;
    j19_draw_fragment draw;
    j19_target_fragment target;
    U blend,mask,*p,*cmd,cull;
    if (!a || !rt || !d || !out || bytes<sizeof *out ||
        (mode!=J19_CONSTANT_RELATIVE && mode!=J19_CONSTANT_ABSOLUTE) ||
        rt->format!=J19_BLT_LINEAR_XRGB8888 || !settings(d,&blend,&mask) ||
        j19_gtt_describe(a,page,&state) ||
        !j19_target_encode(a,rt->handle,page,rt->width,rt->height,rt->pitch,
                           &d->viewport,&target,sizeof target)) return 0;
    vb.gpu_base=state.gpu_base; vb.mapped_bytes=state.mapped_bytes;
    vb.gtt_bytes=state.gtt_bytes; vb.byte_offset=J19_VB;
    if (j19_draw_encode(&d->triangle,&vb,&draw,sizeof draw)) return 0;

    /* Nothing above this point modifies out. All reserved fields are zero. */
    p=out->page; cmd=out->dw; out->base=state.gpu_base;
    words(p,target.page,80);
    for (U i=80;i<1024;i++) p[i]=0;
    for (U i=0;i<J19_PIPE_WORDS;i++) cmd[i]=0;
    p[J19_BLEND/4]=blend; p[J19_BLEND/4+1]=mask;
    columns(p+J19_MATRIX/4,d->transforms.world);
    columns(p+J19_MATRIX/4+16,d->transforms.view);
    columns(p+J19_MATRIX/4+32,d->transforms.projection);
    words(p+J19_VS/4,diffuse_vs,sizeof diffuse_vs/4);
    words(p+J19_PS/4,diffuse_ps,sizeof diffuse_ps/4);
    for (U i=0;i<J19_DRAW_VERTEX_BYTES;i++) ((unsigned char *)p)[J19_VB+i]=draw.vertices[i];

    /* Full page is the dynamic, surface and instruction base. Vertex
     * addresses remain absolute. Upper-left sample location is DX9. */
    cmd[0]=0x790d0002; cmd[1]=1u<<4; /* MULTISAMPLE 1x */
    cmd[4]=0x78180000; cmd[5]=1;      /* SAMPLE_MASK */
    words(cmd+6,target.pointers,12);
    cmd[18]=0x78240000; cmd[19]=J19_BLEND|1;
    cmd[20]=0x78250000; cmd[21]=J19_DEPTH|1;
    cmd[22]=0x780e0000; cmd[23]=J19_CC|1;
    cmd[24]=0x78150005; cmd[25]=6; /* CONSTANT_VS buffer 0, 6 x 32 B */
    cmd[27]=(mode==J19_CONSTANT_ABSOLUTE ? state.gpu_base : 0u)|J19_MATRIX|1u;
    cmd[31]=0x78100004; cmd[32]=J19_VS;
    cmd[35]=(1u<<20)|(1u<<11); /* payload starts at g1, read two float4s */
    cmd[36]=(15u<<25)|1;      /* 16 VS threads, cache on */
    /* CW front winding. D3DCULL_NONE/CW/CCW => NONE/FRONT/BACK. */
    cull=d->triangle.state.cullmode;
    cmd[37]=0x78120002; cmd[38]=cull<<16;
    cmd[39]=0xd8000000u; /* CLIP enable, D3D, XY and [0,1] Z clip */
    cmd[40]=(8u<<17)|(8u<<6)|(1u<<5); /* point limits 1.0, RTA zero */
    cmd[41]=0x78130005; cmd[42]=(1u<<12)|2; /* SF D32, viewport on */
    cmd[43]=(cull<<29)|(128u<<18)|(1u<<11); /* line width 1, scissor */
    cmd[44]=(1u<<11)|8;
    cmd[48]=0x781f000c; /* SBE: skip 32-byte VUE header, one varying */
    cmd[49]=(1u<<22)|(1u<<11)|(1u<<4);
    if ((d->extra.known&J19_HAS_SHADEMODE) && d->extra.shademode==1) cmd[59]=1;
    cmd[62]=0x78140001; cmd[63]=(1u<<29)|(1u<<11); /* WM perspective pixel */
    cmd[64]=1u<<31;
    cmd[65]=0x78200006; cmd[66]=J19_PS; cmd[67]=1u<<18; /* 1 BT entry */
    cmd[69]=(31u<<24)|(1u<<10)|1;  /* 32 PS threads, attributes, SIMD8 */
    cmd[70]=4u<<16; /* g0/1 header, g2/3 barycentrics, g4/5 setup */
    words(cmd+73,draw.dw,J19_DRAW_DWORDS);
    return 1;
}

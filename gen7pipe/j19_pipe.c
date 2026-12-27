/* Valleyview PRM 2b, 2d and 7. No MMIO, floating point or user shaders. */
#include "j19_pipe.h"
#include "eu/programs.h"
typedef unsigned U;
_Static_assert(J19_C_COUNT<=16 && sizeof stage_ops==16*4*J19_C_COUNT,"EU expressions");
_Static_assert(sizeof diffuse_vs==17*16 && sizeof diffuse_ps==5*16,"EU lengths");
_Static_assert(sizeof matrix_vs==9*16 && sizeof matrix_tex_vs==sizeof matrix_vs,
               "vs_2_0 payload");
_Static_assert(sizeof screen_vs==6*16 && sizeof screen_tex_vs==sizeof screen_vs,
               "screen-space VS payload");
_Static_assert(J19_VS+sizeof diffuse_vs<=J19_PS && J19_PS+sizeof diffuse_ps<=J19_VB &&
               sizeof modulate_vs==sizeof diffuse_vs && sizeof modulate_ps==12*16 &&
               sizeof modulate_rgb_ps==sizeof modulate_ps && J19_PS+sizeof modulate_ps<=J19_VB &&
               J19_VB+J19_RHW_BYTES<=J19_TEXTURE && J19_TEXTURE+32<=J19_SAMPLER &&
               J19_SAMPLER+64<=J19_GROUP_VB && J19_GROUP_VB+J19_GROUP_BYTES<=4096,
               "state page overflow");

static void words(U *dst,const U *source,U n)
{
    for (U i=0;i<n;i++) dst[i]=source[i];
}
/* A maximum of seven input instructions, 36 SIMD8 ALUs, one send.
 * The validated IR selects a template, GRF numbers and finite immediates.
 * g12..15 are v0, g16..63 are r0..11, g64..79 are constants,
 * g80..111 are renamed inputs, g112..113 hold intermediates, g124..127 hold oC0. */
_Static_assert(J19_PS+(7+J19_PS_EU_BUDGET+1)*16<=J19_TEXTURE && sizeof ps_alu==8*16 &&
               sizeof ps_imm==16 && 64+4*J19_PS_UNIFORMS<=80 &&
               80+4*(J19_PS_ALUS-1)<=112 && J19_PS_CONSTANTS<=32,
               "programmable PS bounds");
static U ps_reg(U reg,U mask,const unsigned char *bank,U c)
{
    if (reg>=J19_PS_C0) {
        U lower=mask&((1u<<(reg-J19_PS_C0))-1),base=64;
        for (;lower;lower&=lower-1) base+=4;
        return base+c;
    }
    return reg==J19_PS_V0?12+c:bank[reg*4+c];
}
static U *ps_math(U *p,U index,U dst,U x,U y,U neg)
{
    const U *inst=ps_alu+4*index;
    p[0]=inst[0];
    p[1]=(inst[1]&~(127u<<21))|(dst<<21);
    p[2]=((inst[2]&~(127u<<5))|(x<<5))^((neg&1)<<14);
    /* Template 0 is MOV. Template 2 already negates the second source. */
    p[3]=(index&3)?((inst[3]&~(127u<<5))|(y<<5))^((neg&2)<<13):0;
    return p+4;
}
static void emit_ps(U *p,const j19_dp2_draw *d)
{
    const j19_ps *ps=&d->pixel;
    U first=ps->sample?0:3;
    words(p,modulate_ps+first*4,(7-first)*4);
    p+=(7-first)*4;
    U mask=j19_ps_mask(ps),n=0;
    for (U k=0;k<J19_PS_CONSTANTS;k++) if (mask&(1u<<k)) {
        for (U c=0;c<4;c++,p+=4) {
            p[0]=ps_imm[0];
            p[1]=(ps_imm[1]&~(127u<<21))|((64+4*n+c)<<21);
            p[2]=ps_imm[2];
            p[3]=d->ps_values[n][c];
        }
        ++n;
    }
    unsigned char bank[4*J19_PS_V0];
    for (U i=0;i<sizeof bank;i++) bank[i]=(unsigned char)(16+i);
    U next=80;
    for (U i=0;i<ps->count;i++) {
        const j19_ps_alu *a=ps->alu+i;
        U op=a->op&127;
        U index=op==J19_PS_MOV?0:op==J19_PS_ADD?1:op==J19_PS_SUB?2:3;
        U dot=j19_ps_dot(op),triple=op==J19_PS_MAD || op==J19_PS_LRP;
        if (triple) index=1; /* final addition alone can saturate */
        if (dot) {
            /* SIMD8 lanes are pixels, not XYZW components. Accumulate
             * without saturation, then broadcast the final scalar only. */
            for (U c=0;c<dot;c++) {
                U x=ps_reg(a->a,mask,bank,(a->lhs>>(c*2))&3);
                U y=ps_reg(a->b,mask,bank,(a->rhs>>(c*2))&3);
                p=ps_math(p,3,c?113:112,x,y,a->neg);
                if (c) p=ps_math(p,1,112,112,113,0);
            }
            index=0;
        }
        if (a->op&J19_PS_SAT) index+=4;
        U dest=a->dst==J19_PS_OC0?124:16+4*(U)a->dst;
        /* Each component becomes an EU instruction. When the horizontal
         * source is also written, keep its original four GRFs live for
         * every read. Only the following operation sees the new vector. */
        if ((a->a==a->dst && a->lhs!=J19_XYZW) ||
            (op!=J19_PS_MOV && a->b==a->dst && a->rhs!=J19_XYZW) ||
            (triple && a->c==a->dst && a->third!=J19_XYZW)) {
            dest=next; next+=4;
        }
        for (U c=0;c<4;c++) {
            if (!(a->write&(1u<<c))) continue;
            U x=dot?112:ps_reg(a->a,mask,bank,(a->lhs>>(c*2))&3);
            U y=dot || op==J19_PS_MOV?0:ps_reg(a->b,mask,bank,(a->rhs>>(c*2))&3);
            if (triple) {
                U z=ps_reg(a->c,mask,bank,(a->third>>(c*2))&3);
                /* MAD = x*y + z. LRP = x*(y-z) + z. The first sources
                 * may be independently negated. Do not clamp the product. */
                if (op==J19_PS_LRP) {
                    p=ps_math(p,2,112,y,z,a->neg>>1);
                    y=112;
                }
                p=ps_math(p,3,113,x,y,op==J19_PS_LRP?(a->neg&1):a->neg);
                p=ps_math(p,index,dest+c,113,z,(a->neg>>1)&2);
            } else p=ps_math(p,index,dest+c,x,y,dot?0:a->neg);
        }
        /* Commit the written components together after reading all inputs.
         * Other components keep their previous physical GRFs. */
        if (a->dst!=J19_PS_OC0) for (U c=0;c<4;c++)
            if (a->write&(1u<<c)) bank[4*a->dst+c]=(unsigned char)(dest+c);
    }
    words(p,modulate_ps+11*4,4); /* fixed RT write, SIMD8, EOT */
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
static int settings(const j19_dp2_draw *d,U *blend,U *mask,U stage)
{
    static const U factors[]={0,17,1,2,18,3,19,4,20,5,21};
    const j19_dp2_state *s=&d->triangle.state;
    const j19_dp2_extra *e=&d->extra;
    U src=e->known&J19_HAS_SRCBLEND ? e->srcblend : 2;
    U dst=e->known&J19_HAS_DESTBLEND ? e->destblend : 1;
    U op=e->known&J19_HAS_BLENDOP ? e->blendop : 1;
    U color=e->known&J19_HAS_COLORWRITEENABLE ? e->colorwriteenable : 15;
    U enable=e->known&J19_HAS_ALPHABLENDENABLE ? e->alphablendenable : 0;
    U test=e->known&J19_HAS_ALPHATESTENABLE ? e->alphatestenable : 0;
    U func=e->known&J19_HAS_ALPHAFUNC ? e->alphafunc : 8;
    U screen=j19_screen_space(d->triangle.fvf);
    U fvf=screen?J19_XYZRHW_DIFFUSE:J19_XYZ_DIFFUSE;
    if (d->vertex_mode && (!j19_vs_valid(d->vertex_mode) || screen ||
        !!(d->vertex_mode&J19_VS_TEX)!=(stage!=J19_DIFFUSE) ||
        !finite_matrix(d->vs_values))) return 0;
    if (!stage || d->triangle.fvf!=(fvf|(stage==J19_DIFFUSE?0u:0x100u)) ||
        (s->known & ~31u) || (s->known&3)!=3 || s->zenable>1 ||
        (!screen && !d->vertex_mode && (!(s->known&J19_HAS_LIGHTING) || s->lighting)) ||
        s->cullmode<1 || s->cullmode>3 || (e->known&~J19_EXTRA_MASK) ||
        test>1 || !func || func>8 || ((e->known&J19_HAS_ALPHAREF) && e->alpharef>255) ||
        ((e->known&J19_HAS_SCISSORTEST) && e->scissortest>1) ||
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
    /* VLV 2d p.26. D3DCMP_ALWAYS is 8, COMPAREFUNCTION_ALWAYS is 0.
     * All other values match. A disabled alpha test must select ALWAYS. */
    if (test) *mask|=(1u<<16)|((func&7)<<13);
    return 1;
}

/* VLV volume 5, pp.108-109. Linear 16/32 bpp, 4x2 alignment and
 * one extra cache line after the bottom. No implicit use of guard space. */
static int texture_address(const j19_gtt_arena *a,const j19_texture *t,
                           const j19_dd_surface *rt,j19_gtt_handle page,U *addr)
{
    const j19_dd_surface *s=&t->image;
    j19_gtt_region r;
    U bpp=s->format==J19_BLT_LINEAR_RGB565?2:4;
    if (!s->width || !s->height || s->width>16384 || s->height>16384 ||
        s->pitch<s->width*bpp || s->pitch>65536 || (s->pitch&63) || t->alpha>1 ||
        s->format!=rt->format || (bpp==2 && t->alpha) || s->handle.slot==rt->handle.slot ||
        s->handle.slot==page.slot || j19_gtt_describe(a,s->handle,&r) || !r.gpu_base ||
        s->pitch*((s->height+1)&~1u)+64>r.requested_bytes) return 0;
    *addr=r.gpu_base;
    return 1;
}
static void sampler(U *p,const j19_texture *t,U address,const j19_dp2_texture *tex)
{
    const j19_dd_surface *s=&t->image;
    U *surface=p+J19_TEXTURE/4,*unit=p+J19_SAMPLER/4;
    U min=tex->min_filter-1,mag=tex->mag_filter-1;
    p[33]=J19_TEXTURE; /* BT[1] */
    surface[0]=(1u<<29)|((s->format==J19_BLT_LINEAR_RGB565?256u:t->alpha?192u:233u)<<18);
    surface[1]=address;
    surface[2]=((s->height-1)<<16)|(s->width-1);
    surface[3]=s->pitch-1;
    surface[5]=1u<<16;
    /* Normalized UV. One level, DX9, wrap/mirror/clamp, no mip filter.
     * Rounding enabled only for dimensions using a linear filter. */
    unit[0]=(1u<<29)|(min<<14)|(mag<<17);
    unit[3]=2u|((tex->address_v-1)<<3)|((tex->address_u-1)<<6)|
        (min*0x2a000u)|(mag*0x54000u);
}

static int depth(const j19_gtt_arena *a,const j19_dd_surface *rt,const j19_dd_surface *z,
                 const j19_texture *tex,j19_gtt_handle page,const j19_dp2_draw *d,U *dw)
{
    const j19_dp2_extra *e=&d->extra;
    U write=e->known&J19_HAS_ZWRITEENABLE?e->zwriteenable:1;
    U func=e->known&J19_HAS_ZFUNC?e->zfunc:4;
    j19_gtt_region r;
    if (!func || func>8 || write>1) return 0;
    dw[0]=0xe0040000; /* NULL D32, matched by SF */
    dw[1]=dw[2]=dw[3]=0;
    if (!d->triangle.state.zenable) return 1;
    if (!z || z->format!=J19_D16_Y || z->width!=rt->width || z->height!=rt->height ||
        !z->pitch || z->pitch!=j19_z16_pitch(z->width) || !j19_z16_size(z->width,z->height) ||
        z->handle.slot==rt->handle.slot || z->handle.slot==page.slot ||
        (tex && z->handle.slot==tex->image.handle.slot) ||
        j19_gtt_describe(a,z->handle,&r) || !r.writable || !r.gpu_base ||
        (r.gpu_base&4095u) || r.requested_bytes<j19_z16_size(z->width,z->height)) return 0;
    /* VLV 2b pp.37-42, 137 and 2d p.95. Enable both write gates
     * together. No stencil, HiZ, mip levels, arrays or sample expansion. */
    dw[0]=(1u<<29)|(write<<28)|(5u<<18)|(z->pitch-1);
    dw[1]=r.gpu_base;
    dw[2]=((z->height-1)<<18)|((z->width-1)<<4);
    dw[3]=(1u<<31)|((func&7)<<27)|(write<<26);
    return 1;
}

static int encode(const j19_gtt_arena *a,const j19_dd_surface *rt,
                  const j19_texture *tex,j19_gtt_handle page,U mode,
                  const j19_dp2_draw *d,const j19_dp2_payload *more,U n,
                  const j19_dd_surface *z,j19_pipe_fragment *out,U bytes)
{
    j19_gtt_region state;
    j19_draw_region vb;
    union { j19_draw_fragment flat; j19_textured_fragment uv; j19_screen_fragment screen; } draw;
    j19_target_fragment target;
    j19_dp2_rect coverage;
    const unsigned char *vertices;
    U blend,mask,*p,*cmd,cull,address=0,stage,screen,zd[4];
    if (!d || !rt || !n || n>J19_GROUP_MAX) return 0;
    U rgb565=rt->format==J19_BLT_LINEAR_RGB565;
    stage=j19_pixel_mode(&d->triangle.state,&d->texture,&d->pixel);
    /* Restrict 16-bit color to the DD point-sampled screen quad.
     * The 32-bit D3D format table and shader path are unchanged. */
    if (rgb565 && (!tex || tex->alpha || z || n!=2 || d->extra.known ||
        d->pixel.count || d->vertex_mode || stage!=J19_TEX_RGB ||
        d->triangle.fvf!=J19_XYZRHW_DIFFUSE_TEX1 || d->triangle.state.zenable ||
        d->texture.min_filter!=1 || d->texture.mag_filter!=1 ||
        d->texture.address_u!=3 || d->texture.address_v!=3)) return 0;
    if (!a || !out || bytes<sizeof *out ||
        (mode!=J19_CONSTANT_RELATIVE && mode!=J19_CONSTANT_ABSOLUTE) ||
        (!rgb565 && rt->format!=J19_BLT_LINEAR_XRGB8888) || !settings(d,&blend,&mask,stage) ||
        (tex!=0)!=(stage!=J19_DIFFUSE) ||
        j19_gtt_describe(a,page,&state) || !depth(a,rt,z,tex,page,d,zd) ||
        !j19_target_color(a,rt->handle,page,rt->width,rt->height,rt->pitch,rgb565?2:4,
                           &d->viewport,&target,sizeof target)) return 0;
    if (d->pixel.count) {
        U mask=j19_ps_mask(&d->pixel);
        for (U i=0;mask;i++,mask&=mask-1)
            if (!j19_ps_finite(d->ps_values[i])) return 0;
    }
    vb.gpu_base=state.gpu_base; vb.mapped_bytes=state.mapped_bytes;
    U one=3*j19_fvf_stride(d->triangle.fvf);
    if (n*one>J19_GROUP_BYTES) return 0;
    /* Long PS programs reuse the single-triangle slot up to, but never
     * including, the texture descriptor. All vertices then live at 0x800.
     * Keep the compact layout for short programs and fixed function. */
    U ps_bytes=d->pixel.count?j19_ps_size(&d->pixel):0;
    if ((d->pixel.count && !ps_bytes) || ps_bytes>J19_TEXTURE-J19_PS) return 0;
    vb.gtt_bytes=state.gtt_bytes;
    vb.byte_offset=n>1 || ps_bytes>J19_VB-J19_PS?J19_GROUP_VB:J19_VB;
    screen=j19_screen_space(d->triangle.fvf);
    if ((d->extra.known&J19_HAS_SCISSORTEST) &&
        !j19_scissor_valid(&d->extra.scissor,rt->width,rt->height)) return 0;
    coverage=d->viewport;
    if (j19_scissor_clip(&coverage,&d->extra)) {
        target.page[72]=(coverage.top<<16)|coverage.left;
        target.page[73]=((coverage.bottom-1)<<16)|(coverage.right-1);
    } else {
        /* VLV 7 p.408. Xmin > Xmax discards all polygons. */
        target.page[72]=1; target.page[73]=0;
    }
    if (tex && !texture_address(a,tex,rt,page,&address)) return 0;
    if (screen) {
        if (j19_draw_screen(d,&vb,&draw.screen,sizeof draw.screen)) return 0;
        vertices=draw.screen.vertices;
    } else if (tex) {
        if (j19_draw_textured(d,&vb,&draw.uv,sizeof draw.uv)) return 0;
        vertices=draw.uv.vertices;
    } else {
        if (j19_draw_encode(&d->triangle,&vb,&draw.flat,sizeof draw.flat)) return 0;
        vertices=draw.flat.vertices;
    }

    /* Validate all remaining vertices before touching output. The page is
     * driver-owned, covers 4096 bytes, and is disjoint from the snapshots. */
    p=out->page;
    if (n>1 && j19_draw_more(d->triangle.fvf,more,n-1,
            (unsigned char *)p+J19_GROUP_VB+one,J19_GROUP_BYTES-one)) return 0;
    cmd=out->dw; out->base=state.gpu_base;
    words(p,target.page,80);
    for (U i=80;i<J19_GROUP_VB/4;i++) p[i]=0;
    for (U i=(J19_GROUP_VB+(n>1?n*one:0))/4;i<1024;i++) p[i]=0;
    for (U i=0;i<J19_PIPE_WORDS;i++) cmd[i]=0;
    p[J19_BLEND/4]=blend; p[J19_BLEND/4+1]=mask;
    words(out->zbuffer,zd,3);
    p[J19_DEPTH/4+2]=zd[3];
    if ((mask&(1u<<16)) && (d->extra.known&J19_HAS_ALPHAREF))
        p[J19_CC/4+1]=d->extra.alpharef; /* UNORM8, upper 24 bits zero */
    /* Only XYZRHW bypasses clipping. A programmable position MOV
     * shares the constant-free EU program but still uses clip space. */
    U push=0;
    if (screen || (d->vertex_mode&J19_VS_MOV)) {
        words(p+J19_VS/4,tex?screen_tex_vs:screen_vs,sizeof screen_vs/4);
    } else if (d->vertex_mode&J19_VS_DP4) {
        push=2;
        words(p+J19_MATRIX/4,d->vs_values,16);
        words(p+J19_VS/4,tex?matrix_tex_vs:matrix_vs,sizeof matrix_vs/4);
    } else {
        push=6;
        columns(p+J19_MATRIX/4,d->transforms.world);
        columns(p+J19_MATRIX/4+16,d->transforms.view);
        columns(p+J19_MATRIX/4+32,d->transforms.projection);
        words(p+J19_VS/4,tex?modulate_vs:diffuse_vs,sizeof diffuse_vs/4);
    }
    if (tex) sampler(p,tex,address,&d->texture);
    if (d->pixel.count) {
        emit_ps(p+J19_PS/4,d);
    } else if (tex) {
        U *ps=p+J19_PS/4;
        words(ps,stage==J19_TEX_RGB?modulate_rgb_ps:modulate_ps,sizeof modulate_ps/4);
        if (stage!=J19_TEX_RGB && stage!=J19_TEX_RGBA) {
            /* stage_mode already checked both indices. Only replace four
             * arithmetic instructions between interpolation and RT write. */
            U rgb=(stage>>4)&15,alpha=stage&15;
            words(ps+7*4,stage_ops+rgb*16,12);
            words(ps+10*4,stage_ops+alpha*16+12,4);
        }
    } else {
        words(p+J19_PS/4,diffuse_ps,sizeof diffuse_ps/4);
    }
    for (U i=0;i<one;i++) ((unsigned char *)p)[vb.byte_offset+i]=vertices[i];

    /* Full page is the dynamic, surface and instruction base. Vertex
     * addresses remain absolute. Upper-left sample location is DX9. */
    cmd[0]=0x790d0002; cmd[1]=1u<<4; /* MULTISAMPLE 1x */
    cmd[4]=0x78180000; cmd[5]=1;      /* SAMPLE_MASK */
    words(cmd+6,target.pointers,12);
    cmd[18]=0x78240000; cmd[19]=J19_BLEND|1;
    cmd[20]=0x78250000; cmd[21]=J19_DEPTH|1;
    cmd[22]=0x780e0000; cmd[23]=J19_CC|1;
    cmd[24]=0x78150005; cmd[25]=push; /* GRFs, independent of rasterization mode */
    cmd[27]=!push?1u:((mode==J19_CONSTANT_ABSOLUTE ? state.gpu_base : 0u)|J19_MATRIX|1u);
    cmd[31]=0x78100004; cmd[32]=J19_VS;
    cmd[35]=(1u<<20)|((tex?2u:1u)<<11); /* g1, 32 or 64 bytes of VF payload */
    cmd[36]=(15u<<25)|1;      /* 16 VS threads, cache on */
    /* CW front winding. D3DCULL_NONE/CW/CCW => NONE/FRONT/BACK. */
    cull=d->triangle.state.cullmode;
    cmd[37]=0x78120002; cmd[38]=cull<<16;
    /* VLV PRM 2b p.30: bypassing perspective division requires ACCEPT_ALL.
     * VF input is already checked against the SF guardband in this case. */
    cmd[39]=screen?0xc0008200u:0xd8000000u;
    cmd[40]=(8u<<17)|(8u<<6)|(1u<<5); /* point limits 1.0, RTA zero */
    cmd[41]=0x78130005; cmd[42]=(((zd[0]>>18)&7u)<<12)|(screen?0u:2u);
    cmd[43]=(cull<<29)|(128u<<18)|(1u<<11); /* line width 1, scissor */
    cmd[44]=(1u<<11)|8;
    cmd[48]=0x781f000c; /* SBE: skip 32-byte VUE header, one or two varyings */
    cmd[49]=((tex?2u:1u)<<22)|(1u<<11)|(1u<<4);
    if ((d->extra.known&J19_HAS_SHADEMODE) && d->extra.shademode==1) cmd[59]=1;
    cmd[62]=0x78140001; cmd[63]=(1u<<29)|(1u<<11); /* WM perspective pixel */
    if (mask&(1u<<16)) cmd[63]|=1u<<25; /* post-PS alpha kill, VLV 2b p.180 */
    cmd[64]=1u<<31;
    cmd[65]=0x78200006; cmd[66]=J19_PS; cmd[67]=tex?((1u<<27)|(2u<<18)):(1u<<18);
    cmd[69]=(31u<<24)|(1u<<10)|1;  /* 32 PS threads, attributes, SIMD8 */
    cmd[70]=4u<<16; /* g0/1 header, g2/3 barycentrics, g4/5 setup */
    if (screen) words(cmd+73,draw.screen.dw,tex?J19_TEX_WORDS:J19_DRAW_DWORDS);
    else if (tex) words(cmd+73,draw.uv.dw,J19_TEX_WORDS);
    else words(cmd+73,draw.flat.dw,J19_DRAW_DWORDS);
    out->count=tex?J19_PIPE_WORDS:J19_PIPE_DIFFUSE;
    cmd[76]=cmd[75]+n*one-1;
    cmd[out->count-5]=3*n;
    return 1;
}

int j19_pipe_group(const j19_gtt_arena *a,const j19_dd_surface *rt,const j19_texture *tex,
                   const j19_dd_surface *z,
                   j19_gtt_handle page,U mode,const j19_dp2_group *g,j19_pipe_fragment *out,U bytes)
{
    if (!g || g->first.kind!=J19_DP2_DRAW) return 0;
    return encode(a,rt,tex,page,mode,&g->first.data.draw,g->more,g->triangles,z,out,bytes);
}
int j19_pipe_with_texture(const j19_gtt_arena *a,const j19_dd_surface *rt,
                          const j19_texture *tex,j19_gtt_handle page,U mode,
                          const j19_dp2_draw *d,j19_pipe_fragment *out,U bytes)
{
    return encode(a,rt,tex,page,mode,d,0,1,0,out,bytes);
}

int j19_pipe_encode(const j19_gtt_arena *a,const j19_dd_surface *rt,
                    j19_gtt_handle page,U mode,const j19_dp2_draw *d,
                    j19_pipe_fragment *out,U bytes)
{
    return j19_pipe_with_texture(a,rt,0,page,mode,d,out,bytes);
}

/* Intel Valleyview PRM volumes 2b, 2d and 7. See README.md for references. */
#include "j19_draw.h"

typedef j19_u32 U;
typedef unsigned char B;

static void little32(B *p, U v)
{
    p[0] = (B)v;
    p[1] = (B)(v >> 8);
    p[2] = (B)(v >> 16);
    p[3] = (B)(v >> 24);
}

static int finite_xyz(U bits)
{
    /* IEEE-754 single, no FP instructions or host float assumptions. */
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static int within_region(const j19_draw_region *r,U size)
{
    /* Conservative policy. Reject page zero and never wrap an addition. */
    if ((r->gpu_base | r->mapped_bytes | r->gtt_bytes) & 4095u) return 0;
    if (!r->gpu_base || r->gtt_bytes > 0x80000000u ||
        r->gpu_base >= r->gtt_bytes ||
        r->mapped_bytes > r->gtt_bytes - r->gpu_base) return 0;
    if ((r->byte_offset & 15u) || r->byte_offset > r->mapped_bytes) return 0;
    return size <= r->mapped_bytes - r->byte_offset;
}

/* Gen7 GFXPIPE 3D command type 3, subtype 3. Length excludes first two DWs. */
#define HEADER(op,sub,words) (0x78000000u | ((op)<<24) | ((sub)<<16) | ((words)-2u))
#define VALID (1u<<25)
#define R32G32B32_FLOAT 64u
#define R32G32B32A32_FLOAT 0u
#define R8G8B8A8_UNORM 199u
#define STORE_SRC 1u
#define STORE_1_FP 3u
#define COMPONENTS(a,b,c,d) (((a)<<28) | ((b)<<24) | ((c)<<20) | ((d)<<16))
#define VLV_MOCS_L3 1u
#define TRILIST 4u

static int valid_screen(const j19_dp2_vertex *v)
{
    /* PRM 2b p.30 and 7 pp.406-407: ACCEPT_ALL has no clip safety net.
     * Our [-4096,4096] subset also limits each object's extent to 8K.
     * Accept normalized Z and a bounded positive RHW (2^-16 to 2^16).
     * Unsigned IEEE magnitudes deliberately reject NaNs and infinities. */
    return (v->x&0x7fffffffu)<=0x45800000u && (v->y&0x7fffffffu)<=0x45800000u &&
        (v->z<=0x3f800000u || v->z==0x80000000u) &&
        v->rhw>=0x37800000u && v->rhw<=0x47800000u;
}

static int validate(const j19_dp2_vertex *vtx,const U (*uv)[2],U screen)
{
    U i;
    for (i = 0; i < 3; ++i) {
        const j19_dp2_vertex *v = vtx+i;
        if ((uv && (!finite_xyz(uv[i][0]) || !finite_xyz(uv[i][1]))) ||
            (screen?!valid_screen(v):v->rhw || !finite_xyz(v->x) ||
                !finite_xyz(v->y) || !finite_xyz(v->z)))
            return J19_DRAW_VERTEX;
    }

    return J19_DRAW_OK;
}
static void pack(const j19_dp2_vertex *vtx,const U (*uv)[2],U screen,U stride,B *vertices)
{
    U i;
    for (i = 0; i < 3; ++i) {
        const j19_dp2_vertex *v = vtx+i;
        B *p = vertices + i * stride;
        little32(p, v->x);
        little32(p + 4, v->y);
        little32(p + 8, v->z);
        if (screen) { little32(p+12,v->rhw); p+=4; }
        /* D3DCOLOR 0xAARRGGBB -> literal R,G,B,A bytes for the VF. */
        p[12] = (B)(v->argb >> 16);
        p[13] = (B)(v->argb >> 8);
        p[14] = (B)v->argb;
        p[15] = (B)(v->argb >> 24);
        if (uv) {
            little32(p + 16, uv[i][0]);
            little32(p + 20, uv[i][1]);
        }
    }

}

/* Only the additional triangles. Validate the whole slice before storing.
 * The caller already has the first payload and its VF layout. */
int j19_draw_more(U fvf,const j19_dp2_payload *more,U n,B *out,U bytes)
{
    U stride=j19_fvf_stride(fvf),screen=j19_screen_space(fvf);
    if (!stride) return J19_DRAW_FORMAT;
    if (!n || !out || !more) return J19_DRAW_ARGUMENT;
    if (n>=J19_GROUP_BYTES/(3*stride) || n>bytes/(3*stride)) return J19_DRAW_CAPACITY;
    for (U i=0;i<n;i++)
        if (validate(more[i].v,stride>=24?more[i].uv:0,screen)) return J19_DRAW_VERTEX;
    for (U i=0;i<n;i++)
        pack(more[i].v,stride>=24?more[i].uv:0,screen,stride,out+i*3*stride);
    return J19_DRAW_OK;
}

static int encode(const j19_dp2_triangle *triangle, const U (*uv)[2],U screen,
                  const j19_draw_region *region, U *dw, B *vertices)
{
    U start, stride = (uv ? J19_TEX_STRIDE : J19_DRAW_STRIDE)+4*screen;
    U fvf=screen?J19_XYZRHW_DIFFUSE:J19_XYZ_DIFFUSE;
    if (!within_region(region, 3 * stride)) return J19_DRAW_RANGE;
    if (triangle->fvf != (fvf|(uv?0x100u:0u)))
        return J19_DRAW_FORMAT;
    if (validate(triangle->v,uv,screen)) return J19_DRAW_VERTEX;
    pack(triangle->v,uv,screen,stride,vertices);
    /* The DP2 offsets describe the source stream, never GPU addresses. */
    start = region->gpu_base + region->byte_offset;

    /* 3DSTATE_VERTEX_BUFFERS: per-vertex linear VB0, update addresses.
     * MOCS 1 selects L3, leaves CPU snooping to the GTT entry on VLV.
     * This does not arrange visibility of any actual CPU writes. */
    dw[0] = HEADER(0u, 8u, 5u);
    dw[1] = (VLV_MOCS_L3 << 16) | (1u << 14) | stride;
    dw[2] = start;
    dw[3] = start + 3 * stride - 1u; /* inclusive */
    dw[4] = 0u;

    /* 3DSTATE_VERTEX_ELEMENTS: two or three float4 inputs for a VS. */
    dw[5] = HEADER(0u, 9u, (uv ? 7u : 5u));
    dw[6] = VALID | ((screen?R32G32B32A32_FLOAT:R32G32B32_FLOAT) << 16);
    dw[7] = COMPONENTS(STORE_SRC, STORE_SRC, STORE_SRC, (screen?STORE_SRC:STORE_1_FP));
    dw[8] = VALID | (R8G8B8A8_UNORM << 16) | (12u+4*screen);
    dw[9] = COMPONENTS(STORE_SRC, STORE_SRC, STORE_SRC, STORE_SRC);

    if (uv) {
        dw[10] = VALID | (133u << 16) | (16u+4*screen); /* R32G32_FLOAT */
        dw[11] = COMPONENTS(STORE_SRC, STORE_SRC, 2u, STORE_1_FP);
        dw += 2;
    }

    /* 3DPRIMITIVE: direct sequential triangle list, no index buffer. */
    dw[10] = HEADER(3u, 0u, 7u);
    dw[11] = TRILIST;
    dw[12] = 3u; /* vertex count */
    dw[13] = 0u; /* start vertex */
    dw[14] = 1u; /* instance count */
    dw[15] = 0u; /* start instance */
    dw[16] = 0u; /* base vertex */
    return J19_DRAW_OK;
}

int j19_draw_encode(const j19_dp2_triangle *triangle,
                    const j19_draw_region *region,
                    j19_draw_fragment *out, U capacity_bytes)
{
    if (!triangle || !region || !out) return J19_DRAW_ARGUMENT;
    if (capacity_bytes < sizeof(*out)) return J19_DRAW_CAPACITY;
    return encode(triangle,0,0,region,out->dw,out->vertices);
}

int j19_draw_textured(const j19_dp2_draw *draw,const j19_draw_region *region,
                      j19_textured_fragment *out,U capacity_bytes)
{
    if (!draw || !region || !out) return J19_DRAW_ARGUMENT;
    if (capacity_bytes < sizeof(*out)) return J19_DRAW_CAPACITY;
    return encode(&draw->triangle,draw->uv,0,region,out->dw,out->vertices);
}
int j19_draw_screen(const j19_dp2_draw *draw,const j19_draw_region *region,
                    j19_screen_fragment *out,U capacity_bytes)
{
    if (!draw || !region || !out) return J19_DRAW_ARGUMENT;
    if (capacity_bytes<sizeof *out) return J19_DRAW_CAPACITY;
    int tex=draw->triangle.fvf==J19_XYZRHW_DIFFUSE_TEX1;
    int rc=encode(&draw->triangle,tex?draw->uv:0,1,region,out->dw,out->vertices);
    if (!rc && !tex) {
        for (U i=J19_DRAW_DWORDS;i<J19_TEX_WORDS;i++) out->dw[i]=0;
        for (U i=60;i<J19_RHW_BYTES;i++) out->vertices[i]=0;
    }
    return rc;
}

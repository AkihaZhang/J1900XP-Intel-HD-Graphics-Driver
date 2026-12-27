/* Native D3D9 SYSTEMMEM -> DEFAULT upload and shader readback.
 * No external shader compiler, D3DX or software device. */
#define REPORT_BASE "j19tex"
#define REPORT_TITLE "J19TEX v1 / XP SP2 or SP3 x86 / target 8086:0F31 / UpdateTexture + shaders"
#define REPORT_CASE "hal_hwvp_texture_shader"
#define REQUIRE_SHADER_20
#include "api9.h"

#define BG 0xff112233u
static const D3DVERTEXELEMENT9 layout[]={
    {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
    {0,12,D3DDECLTYPE_D3DCOLOR,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_COLOR,0},
    {0,16,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
    D3DDECL_END()
};
struct vertex { float x,y,z; DWORD argb; float u,v; };
_Static_assert(sizeof(struct vertex)==24,"XYZ diffuse UV stride");
/* Screen edges at 7.5 and 55.5 keep DX9 sample centers off texel edges. */
static const struct vertex quad[]={
    {-.765625f, .765625f,.5f,0xffff00ffu,0,0},
    { .734375f, .765625f,.5f,0xffff00ffu,1,0},
    {-.765625f,-.734375f,.5f,0xffff00ffu,0,1},
    { .734375f,-.734375f,.5f,0xffff00ffu,1,1}
};
/* vs_2_0: pass position, color and UV to the pixel stage. */
static const DWORD vertex_code[]={
    0xfffe0200,0x0200001f,0x80000000,0x900f0000,
    0x0200001f,0x8000000a,0x900f0001,0x0200001f,0x80000005,0x900f0002,
    0x02000001,0xc00f0000,0x90e40000,0x02000001,0xd00f0000,0x90e40001,
    0x02000001,0xe0030000,0x90e40002,0x0000ffff
};
/* ps_2_0: texld r0,t0,s0 / dp3 r1.x,r0,c0 / mad_sat r2.rgb,r1.x,v0,c1
 *         lrp r2.a,r0.a,c2.x,r1.x / mov oC0,r2 */
static const DWORD pixel_code[]={
    0xffff0200,0x0200001f,0x80000000,0x900f0000,
    0x0200001f,0x80000000,0xb0030000,0x0200001f,0x90000000,0xa00f0800,
    0x03000042,0x800f0000,0xb0e40000,0xa0e40800,
    0x03000008,0x80010001,0x80e40000,0xa0e40000,
    0x04000004,0x80170002,0x80000001,0x90e40000,0xa0e40001,
    0x04000012,0x80080002,0x80ff0000,0xa0000002,0x80000001,
    0x02000001,0x800f0800,0x80e40002,0x0000ffff
};
static const float constants[3][4]={
    {.25f,.125f,.0625f,0},{.625f,.25f,0,0},{.75f,0,0,0}
};
static DWORD unorm(UINT n)
{
    return n>=16?255:(n*255+8)/16;
}
static DWORD expected(UINT x,UINT y)
{
    if (x<8 || x>=56 || y<8 || y>=56) return BG;
    /* Each texel covers a 12x12 cell. The 16 input colors use all
     * combinations of 0/1 in ARGB. None of the results is a rounding tie. */
    UINT cell=(y-8)/12*4+(x-8)/12,k=cell&7;
    return (unorm(cell<8?k:12)<<24)|(unorm(10+k)<<16)|(unorm(4)<<8)|unorm(k);
}
#include "check_pixels.h"

static BOOL populate(IDirect3DTexture9 *src)
{
    D3DLOCKED_RECT lock={0};
    if (!checked("LockTexture",IDirect3DTexture9_LockRect(src,0,&lock,NULL,0))) return FALSE;
    BOOL valid=lock.pBits && lock.Pitch>=16 && lock.Pitch<=0x7fffffff/4;
    line("  texture_pitch=%d",lock.Pitch);
    if (valid) {
        for (UINT i=0;i<16;i++) {
            BYTE *p=(BYTE *)lock.pBits+(i/4)*lock.Pitch+(i%4)*4;
            for (UINT c=0;c<4;c++) p[c]=(i&(1u<<c))?255:0;
        }
    } else line("  invalid texture lock");
    return checked("UnlockTexture",IDirect3DTexture9_UnlockRect(src,0)) && valid;
}

static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt=NULL,*cpu=NULL;
    IDirect3DTexture9 *src=NULL,*tex=NULL;
    IDirect3DVertexDeclaration9 *decl=NULL;
    IDirect3DVertexShader9 *vs=NULL;
    IDirect3DPixelShader9 *ps=NULL;
    D3DVIEWPORT9 vp={0,0,SIDE,SIDE,0.f,1.f};
    D3DLOCKED_RECT lock={0};
    BOOL ok=FALSE,valid;
    line("  target=64x64 A8R8G8B8 texture=4x4 SYSTEMMEM to DEFAULT POINT CLAMP");
    line("  vs_2_0 MOV, ps_2_0 TEXLD DP3 MAD_SAT LRP");
    STEP("CreateRenderTarget",IDirect3DDevice9_CreateRenderTarget(d,SIDE,SIDE,
         D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&rt,NULL));
    STEP("CreateOffscreenPlainSurface",IDirect3DDevice9_CreateOffscreenPlainSurface(
         d,SIDE,SIDE,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,NULL));
    STEP("CreateSystemTexture",IDirect3DDevice9_CreateTexture(
         d,4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&src,NULL));
    STEP("CreateDefaultTexture",IDirect3DDevice9_CreateTexture(
         d,4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&tex,NULL));
    if (!populate(src)) goto done;
    STEP("UpdateTexture",IDirect3DDevice9_UpdateTexture(
         d,(IDirect3DBaseTexture9 *)src,(IDirect3DBaseTexture9 *)tex));
    STEP("CreateVertexDeclaration",IDirect3DDevice9_CreateVertexDeclaration(d,layout,&decl));
    STEP("CreateVertexShader",IDirect3DDevice9_CreateVertexShader(d,vertex_code,&vs));
    STEP("CreatePixelShader",IDirect3DDevice9_CreatePixelShader(d,pixel_code,&ps));
    STEP("SetRenderTarget",IDirect3DDevice9_SetRenderTarget(d,0,rt));
    STEP("SetViewport",IDirect3DDevice9_SetViewport(d,&vp));
    STEP("SetVertexDeclaration",IDirect3DDevice9_SetVertexDeclaration(d,decl));
    STEP("SetVertexShader",IDirect3DDevice9_SetVertexShader(d,vs));
    STEP("SetPixelShader",IDirect3DDevice9_SetPixelShader(d,ps));
    STEP("SetPixelShaderConstantF",IDirect3DDevice9_SetPixelShaderConstantF(d,0,constants[0],3));
    STEP("SetTexture",IDirect3DDevice9_SetTexture(d,0,(IDirect3DBaseTexture9 *)tex));
    STEP("ClampU",IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP));
    STEP("ClampV",IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP));
    STEP("PointMin",IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MINFILTER,D3DTEXF_POINT));
    STEP("PointMag",IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MAGFILTER,D3DTEXF_POINT));
    STEP("NoMip",IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MIPFILTER,D3DTEXF_NONE));
    STEP("Cull off",IDirect3DDevice9_SetRenderState(d,D3DRS_CULLMODE,D3DCULL_NONE));
    STEP("Z off",IDirect3DDevice9_SetRenderState(d,D3DRS_ZENABLE,D3DZB_FALSE));
    STEP("Blend off",IDirect3DDevice9_SetRenderState(d,D3DRS_ALPHABLENDENABLE,FALSE));
    STEP("Clear",IDirect3DDevice9_Clear(d,0,NULL,D3DCLEAR_TARGET,BG,1.f,0));
    STEP("BeginScene",IDirect3DDevice9_BeginScene(d));
    valid=checked("DrawPrimitiveUP",IDirect3DDevice9_DrawPrimitiveUP(
                  d,D3DPT_TRIANGLESTRIP,2,quad,sizeof(struct vertex)));
    STEP("EndScene",IDirect3DDevice9_EndScene(d));
    if (!valid) goto done;
    STEP("GetRenderTargetData",IDirect3DDevice9_GetRenderTargetData(d,rt,cpu));
    STEP("LockRect",IDirect3DSurface9_LockRect(cpu,&lock,NULL,D3DLOCK_READONLY));
    valid=check_pixels(&lock);
    STEP("UnlockRect",IDirect3DSurface9_UnlockRect(cpu));
    ok=valid;
done:
    if (ps) IDirect3DPixelShader9_Release(ps);
    if (vs) IDirect3DVertexShader9_Release(vs);
    if (decl) IDirect3DVertexDeclaration9_Release(decl);
    if (tex) IDirect3DTexture9_Release(tex);
    if (src) IDirect3DTexture9_Release(src);
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

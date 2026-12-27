/* Native D3D9 shader check. No D3DX compiler, software device or fallback. */
#define REPORT_BASE "j19shader"
#define REPORT_TITLE "J19SHADER v1 / XP SP2 or SP3 x86 / target 8086:0F31 / vs_2_0 + ps_2_0"
#define REPORT_CASE "hal_hwvp_shader20"
#define REQUIRE_SHADER_20
#include "api9.h"

#define BG 0xff112233u
static const D3DVERTEXELEMENT9 layout[]={
    {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
    {0,12,D3DDECLTYPE_D3DCOLOR,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_COLOR,0},
    D3DDECL_END()
};
struct vertex { float x,y,z; DWORD argb; };
_Static_assert(sizeof(struct vertex)==16,"XYZ diffuse stride");
static const struct vertex quad[]={
    {-1, 1,.5f,0xffff00ffu},{1, 1,.5f,0xffff00ffu},
    {-1,-1,.5f,0xffff00ffu},{1,-1,.5f,0xffff00ffu}
};
/* dcl_position v0; dcl_color0 v1; four dp4 for oPos; mov oD0, v1 */
static const DWORD vertex_code[]={
    0xfffe0200,0x0200001f,0x80000000,0x900f0000,0x0200001f,0x8000000a,0x900f0001,
    0x03000009,0xc0010000,0x90e40000,0xa0e40000,
    0x03000009,0xc0020000,0x90e40000,0xa0e40001,
    0x03000009,0xc0040000,0x90e40000,0xa0e40002,
    0x03000009,0xc0080000,0x90e40000,0xa0e40003,
    0x02000001,0xd00f0000,0x90e40001,0x0000ffff
};
/* dcl v0; mul r0, v0, c0; mov oC0, r0 */
static const DWORD pixel_code[]={
    0xffff0200,0x0200001f,0x80000000,0x900f0000,
    0x03000005,0x800f0000,0x90e40000,0xa0e40000,
    0x02000001,0x800f0800,0x80e40000,0x0000ffff
};
static DWORD expected(UINT x,UINT y)
{
    if (y<8 || y>=56) return BG;
    if (x>=4 && x<28) return 0xffff0000u;
    if (x>=36 && x<60) return 0xff0000ffu;
    return BG;
}
#include "check_pixels.h"

static BOOL panels(IDirect3DDevice9 *d)
{
    static const float matrix[2][16]={
        {.375f,0,0,-.5f, 0,.75f,0,0, 0,0,1,0, 0,0,0,1},
        {.375f,0,0, .5f, 0,.75f,0,0, 0,0,1,0, 0,0,0,1}
    };
    static const float tint[2][4]={{1,1,0,1},{0,1,1,1}};
    for (UINT i=0;i<2;i++) {
        line("  draw=%u",i+1);
        if (!checked("SetVertexShaderConstantF",IDirect3DDevice9_SetVertexShaderConstantF(
                d,0,matrix[i],4)) ||
            !checked("SetPixelShaderConstantF",IDirect3DDevice9_SetPixelShaderConstantF(
                d,0,tint[i],1)) ||
            !checked("DrawPrimitiveUP",IDirect3DDevice9_DrawPrimitiveUP(
                d,D3DPT_TRIANGLESTRIP,2,quad,sizeof(struct vertex)))) return FALSE;
    }
    return TRUE;
}

static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt=NULL,*cpu=NULL;
    IDirect3DVertexDeclaration9 *decl=NULL;
    IDirect3DVertexShader9 *vs=NULL;
    IDirect3DPixelShader9 *ps=NULL;
    D3DVIEWPORT9 vp={0,0,SIDE,SIDE,0.f,1.f};
    D3DLOCKED_RECT rect={0};
    BOOL ok=FALSE,valid;
    line("  target=64x64 A8R8G8B8 XYZ|DIFFUSE samples=NONE");
    line("  vs_2_0 DP4, ps_2_0 MUL, two draws with independent c0 values");
    STEP("CreateRenderTarget",IDirect3DDevice9_CreateRenderTarget(d,SIDE,SIDE,
         D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&rt,NULL));
    STEP("CreateOffscreenPlainSurface",IDirect3DDevice9_CreateOffscreenPlainSurface(
         d,SIDE,SIDE,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,NULL));
    STEP("CreateVertexDeclaration",IDirect3DDevice9_CreateVertexDeclaration(d,layout,&decl));
    STEP("CreateVertexShader",IDirect3DDevice9_CreateVertexShader(d,vertex_code,&vs));
    STEP("CreatePixelShader",IDirect3DDevice9_CreatePixelShader(d,pixel_code,&ps));
    STEP("SetRenderTarget",IDirect3DDevice9_SetRenderTarget(d,0,rt));
    STEP("SetViewport",IDirect3DDevice9_SetViewport(d,&vp));
    STEP("SetVertexDeclaration",IDirect3DDevice9_SetVertexDeclaration(d,decl));
    STEP("SetVertexShader",IDirect3DDevice9_SetVertexShader(d,vs));
    STEP("SetPixelShader",IDirect3DDevice9_SetPixelShader(d,ps));
    STEP("Cull off",IDirect3DDevice9_SetRenderState(d,D3DRS_CULLMODE,D3DCULL_NONE));
    STEP("Z off",IDirect3DDevice9_SetRenderState(d,D3DRS_ZENABLE,D3DZB_FALSE));
    STEP("Blend off",IDirect3DDevice9_SetRenderState(d,D3DRS_ALPHABLENDENABLE,FALSE));
    STEP("Clear",IDirect3DDevice9_Clear(d,0,NULL,D3DCLEAR_TARGET,BG,1.f,0));
    STEP("BeginScene",IDirect3DDevice9_BeginScene(d));
    valid=panels(d);
    STEP("EndScene",IDirect3DDevice9_EndScene(d));
    if (!valid) goto done;
    STEP("GetRenderTargetData",IDirect3DDevice9_GetRenderTargetData(d,rt,cpu));
    STEP("LockRect",IDirect3DSurface9_LockRect(cpu,&rect,NULL,D3DLOCK_READONLY));
    valid=check_pixels(&rect);
    STEP("UnlockRect",IDirect3DSurface9_UnlockRect(cpu));
    ok=valid;
done:
    if (ps) IDirect3DPixelShader9_Release(ps);
    if (vs) IDirect3DVertexShader9_Release(vs);
    if (decl) IDirect3DVertexDeclaration9_Release(decl);
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

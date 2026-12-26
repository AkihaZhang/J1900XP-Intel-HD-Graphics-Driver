/* XP SP2 x86 Direct3D 9 diagnostic. No D3DX, shaders, or fallback device. */
#define REPORT_BASE "j19scene"
#define REPORT_TITLE "J19SCENE v1 / XP SP2 or SP3 x86 / target 8086:0F31 / indexed textured quad"
#define REPORT_CASE "hal_hwvp_indexed_texture"
#include "api9.h"

#define FVF (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define TINT 0xff80c040u
#define BG   0xffff00ffu
struct vertex { float x, y, z; DWORD diffuse; float s, t; };
_Static_assert(sizeof(struct vertex)==24,"FVF stride");
static const struct vertex quad[] = {
    {-.75f, .75f, .5f, TINT, 0, 0}, { .75f, .75f, .5f, TINT, 1, 0},
    {-.75f,-.75f, .5f, TINT, 0, 1}, { .75f,-.75f, .5f, TINT, 1, 1}
};
static const WORD indices[]={0,1,2, 2,1,3};
static const DWORD texels[]={0xffff0000u,0xff00ff00u,0xff0000ffu,0xffffffffu};

static BOOL copy_bytes(void *data,const void *src,UINT n)
{
    if (!data) { line("  missing lock pointer"); return FALSE; }
    for (UINT i=0;i<n;++i) ((BYTE *)data)[i]=((const BYTE *)src)[i];
    return TRUE;
}

static BOOL check_pixels(const D3DLOCKED_RECT *r)
{
    /* Interior samples on both sides of the shared edge. Pure source
     * channels keep the expected result independent of UNORM rounding. */
    static const struct { UINT x,y; DWORD rgb; } samples[]={
        {16,16,0x800000}, {27,26,0x800000}, {39,16,0x00c000}, {48,23,0x00c000},
        {16,39,0x000040}, {24,48,0x000040}, {38,40,0x80c040}, {50,51,0x80c040},
        {4,16,0xff00ff}, {60,48,0xff00ff}, {35,4,0xff00ff}, {18,60,0xff00ff}
    };
    BOOL ok=TRUE;
    line("  readback_pitch=%d",r->Pitch);
    if (!r->pBits || r->Pitch<SIDE*4 || r->Pitch>0x7fffffff/SIDE) {
        line("  invalid readback buffer");
        return FALSE;
    }
    for (UINT i=0;i<sizeof samples/sizeof samples[0];++i) {
        UINT x=samples[i].x,y=samples[i].y;
        const BYTE *p=(const BYTE *)r->pBits+y*r->Pitch+x*4;
        DWORD rgb=p[0]|((DWORD)p[1]<<8)|((DWORD)p[2]<<16);
        BOOL same=rgb==samples[i].rgb;
        line("  (%u,%u) RGB=%06lX expected=%06lX %s",
             x,y,rgb,samples[i].rgb,same?"OK":"MISMATCH");
        if (!same) ok=FALSE;
    }
    return ok;
}

static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt=NULL,*cpu=NULL;
    IDirect3DVertexBuffer9 *vb=NULL;
    IDirect3DIndexBuffer9 *ib=NULL;
    IDirect3DTexture9 *tx=NULL;
    D3DVIEWPORT9 vp={0,0,SIDE,SIDE,0.f,1.f};
    D3DLOCKED_RECT rect={0};
    void *p=NULL;
    BOOL ok=FALSE,valid;

    line("  target=64x64 A8R8G8B8 FVF=XYZ|DIFFUSE|TEX1 VB=4 IB=6 INDEX16");
    line("  texture=2x2 A8R8G8B8 MANAGED POINT CLAMP color=MODULATE");
    STEP("CreateRenderTarget", IDirect3DDevice9_CreateRenderTarget(
         d,SIDE,SIDE,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&rt,NULL));
    STEP("CreateOffscreenPlainSurface", IDirect3DDevice9_CreateOffscreenPlainSurface(
         d,SIDE,SIDE,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,NULL));
    STEP("CreateVertexBuffer", IDirect3DDevice9_CreateVertexBuffer(
         d,sizeof quad,D3DUSAGE_WRITEONLY,FVF,D3DPOOL_DEFAULT,&vb,NULL));
    STEP("LockVB", IDirect3DVertexBuffer9_Lock(vb,0,sizeof quad,&p,0));
    valid=copy_bytes(p,quad,sizeof quad);
    STEP("UnlockVB", IDirect3DVertexBuffer9_Unlock(vb));
    if (!valid) goto done;
    STEP("CreateIndexBuffer", IDirect3DDevice9_CreateIndexBuffer(
         d,sizeof indices,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,&ib,NULL));
    p=NULL;
    STEP("LockIB", IDirect3DIndexBuffer9_Lock(ib,0,sizeof indices,&p,0));
    valid=copy_bytes(p,indices,sizeof indices);
    STEP("UnlockIB", IDirect3DIndexBuffer9_Unlock(ib));
    if (!valid) goto done;
    STEP("CreateTexture", IDirect3DDevice9_CreateTexture(
         d,2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&tx,NULL));
    STEP("LockTexture", IDirect3DTexture9_LockRect(tx,0,&rect,NULL,0));
    line("  texture_pitch=%d",rect.Pitch);
    valid=rect.pBits && rect.Pitch>=8 && rect.Pitch<=0x7fffffff/2;
    if (valid) {
        copy_bytes(rect.pBits,texels,8);
        copy_bytes((BYTE *)rect.pBits+rect.Pitch,texels+2,8);
    } else line("  invalid texture lock");
    STEP("UnlockTexture", IDirect3DTexture9_UnlockRect(tx,0));
    if (!valid) goto done;
    STEP("SetRenderTarget", IDirect3DDevice9_SetRenderTarget(d,0,rt));
    STEP("SetViewport", IDirect3DDevice9_SetViewport(d,&vp));
    STEP("SetFVF", IDirect3DDevice9_SetFVF(d,FVF));
    STEP("SetStreamSource", IDirect3DDevice9_SetStreamSource(d,0,vb,0,sizeof quad[0]));
    STEP("SetIndices", IDirect3DDevice9_SetIndices(d,ib));
    STEP("Lighting off", IDirect3DDevice9_SetRenderState(d,D3DRS_LIGHTING,FALSE));
    STEP("Cull off", IDirect3DDevice9_SetRenderState(d,D3DRS_CULLMODE,D3DCULL_NONE));
    STEP("Z off", IDirect3DDevice9_SetRenderState(d,D3DRS_ZENABLE,D3DZB_FALSE));
    STEP("SetTexture", IDirect3DDevice9_SetTexture(d,0,(IDirect3DBaseTexture9 *)tx));
    STEP("Texture", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
    STEP("Diffuse", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_COLORARG2,D3DTA_DIFFUSE));
    STEP("Modulate", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_COLOROP,D3DTOP_MODULATE));
    STEP("ClampU", IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP));
    STEP("ClampV", IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP));
    STEP("PointMin", IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MINFILTER,D3DTEXF_POINT));
    STEP("PointMag", IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MAGFILTER,D3DTEXF_POINT));
    STEP("NoMip", IDirect3DDevice9_SetSamplerState(d,0,D3DSAMP_MIPFILTER,D3DTEXF_NONE));
    STEP("Clear", IDirect3DDevice9_Clear(d,0,NULL,D3DCLEAR_TARGET,BG,1.f,0));
    STEP("BeginScene", IDirect3DDevice9_BeginScene(d));
    valid=checked("DrawIndexedPrimitive", IDirect3DDevice9_DrawIndexedPrimitive(
                  d,D3DPT_TRIANGLELIST,0,0,4,0,2));
    STEP("EndScene", IDirect3DDevice9_EndScene(d));
    if (!valid) goto done;
    STEP("GetRenderTargetData", IDirect3DDevice9_GetRenderTargetData(d,rt,cpu));
    rect.pBits=NULL;
    STEP("LockRect", IDirect3DSurface9_LockRect(cpu,&rect,NULL,D3DLOCK_READONLY));
    valid=check_pixels(&rect);
    STEP("UnlockRect", IDirect3DSurface9_UnlockRect(cpu));
    ok=valid;
done:
    if (tx) IDirect3DTexture9_Release(tx);
    if (ib) IDirect3DIndexBuffer9_Release(ib);
    if (vb) IDirect3DVertexBuffer9_Release(vb);
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

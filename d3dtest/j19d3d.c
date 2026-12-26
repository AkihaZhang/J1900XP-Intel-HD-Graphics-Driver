/* Windows XP x86 Direct3D 9 functional test. No CRT, no installation, no
 * display mode change. A passing HAL can still be implemented in software. */
#define REPORT_BASE "j19d3d"
#define REPORT_TITLE "J19D3D v1 / XP SP2 or SP3 x86 / target 8086:0F31 / HAL hardware VP only"
#define REPORT_CASE "hal_hwvp_triangle"
#include "api9.h"

/* XY are untransformed coordinates. Identity world, view and projection
 * matrices are the Direct3D defaults. The 64x64 viewport maps these to
 * (8,56), (32,8), (56,56). Keep every sample well away from the edges. */
#define GREEN   0xff00ff00UL
#define MAGENTA 0xffff00ffUL
struct vertex { float x, y, z; DWORD diffuse; };
static const struct vertex triangle[] = {
    { -0.75f, -0.75f, 0.5f, GREEN },
    {  0.00f,  0.75f, 0.5f, GREEN },
    {  0.75f, -0.75f, 0.5f, GREEN }
};

static BOOL check_pixels(const D3DLOCKED_RECT *r)
{
    static const struct { UINT x, y; DWORD color; } samples[] = {
        {32,32,GREEN}, {32,16,GREEN}, {20,48,GREEN}, {44,48,GREEN},
        { 6, 6,MAGENTA}, {12,24,MAGENTA}, {52,24,MAGENTA}, {32,60,MAGENTA}
    };
    BOOL ok = TRUE;
    line("  readback_pitch=%d", r->Pitch);
    if (!r->pBits || r->Pitch < SIDE * 4 || r->Pitch > 0x7fffffff / SIDE) {
        line("  invalid readback buffer");
        return FALSE;
    }
    for (UINT i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        UINT x = samples[i].x, y = samples[i].y;
        const BYTE *p = (const BYTE *)r->pBits + y * r->Pitch + x * 4;
        DWORD rgb = (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16);
        DWORD expected = samples[i].color & 0x00ffffffUL;
        line("  %s (%u,%u) RGB=%06lX expected=%06lX %s",
             samples[i].color == GREEN ? "inside" : "outside", x, y,
             rgb, expected, rgb == expected ? "OK" : "MISMATCH");
        if (rgb != expected) ok = FALSE;
    }
    return ok;
}

static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt = NULL, *cpu = NULL;
    D3DVIEWPORT9 vp = {0, 0, SIDE, SIDE, 0.0f, 1.0f};
    D3DLOCKED_RECT rect;
    BOOL ok = FALSE, drawn, pixels;

    line("  target=64x64 A8R8G8B8 samples=NONE FVF=XYZ|DIFFUSE");
    STEP("CreateRenderTarget", IDirect3DDevice9_CreateRenderTarget(
        d, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, NULL));
    STEP("CreateOffscreenPlainSurface", IDirect3DDevice9_CreateOffscreenPlainSurface(
        d, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, NULL));
    STEP("SetRenderTarget", IDirect3DDevice9_SetRenderTarget(d, 0, rt));
    STEP("SetViewport", IDirect3DDevice9_SetViewport(d, &vp));
    STEP("SetFVF", IDirect3DDevice9_SetFVF(d, D3DFVF_XYZ | D3DFVF_DIFFUSE));
    STEP("Lighting off", IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE));
    STEP("Cull off", IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE));
    STEP("Z off", IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, D3DZB_FALSE));
    STEP("Diffuse", IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    STEP("SelectArg1", IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    STEP("Clear", IDirect3DDevice9_Clear(d, 0, NULL, D3DCLEAR_TARGET, MAGENTA, 1.0f, 0));
    STEP("BeginScene", IDirect3DDevice9_BeginScene(d));
    drawn = checked("DrawPrimitiveUP", IDirect3DDevice9_DrawPrimitiveUP(
        d, D3DPT_TRIANGLELIST, 1, triangle, sizeof(triangle[0])));
    STEP("EndScene", IDirect3DDevice9_EndScene(d));
    if (!drawn) goto done;
    STEP("GetRenderTargetData", IDirect3DDevice9_GetRenderTargetData(d, rt, cpu));
    STEP("LockRect", IDirect3DSurface9_LockRect(cpu, &rect, NULL, D3DLOCK_READONLY));
    pixels = check_pixels(&rect);
    STEP("UnlockRect", IDirect3DSurface9_UnlockRect(cpu));
    ok = pixels;
done:
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

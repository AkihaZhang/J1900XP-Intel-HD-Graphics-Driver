/* XP x86 diagnostic. Only D3D9 HAL and HWVP, no CPU/software fallback. */
#define REPORT_BASE "j19depth"
#define REPORT_TITLE "J19DEPTH v1 / XP SP2 or SP3 x86 / target 8086:0F31 / D16 occlusion"
#define REPORT_CASE "hal_hwvp_d16"
#include "api9.h"

#define BG 0xff112233u
#define FVF (D3DFVF_XYZRHW|D3DFVF_DIFFUSE)
struct vertex { float x,y,z,rhw; DWORD color; };
_Static_assert(sizeof(struct vertex)==20,"XYZRHW stride");
/* DX9 samples at integer coordinates. Half-pixel outer edges keep the
 * readback independent of vertex rounding or shared edge orientation. */
#define V(x,y,z,c) {(x)-.5f,(y)-.5f,z,1.f,c}
#define QUAD(l,t,r,b,z,c) {V(l,t,z,c),V(r,t,z,c),V(l,b,z,c),V(r,b,z,c)}
static const struct vertex layers[][4]={
    QUAD(2,2,62,62,.75f,0xffff0000u),
    QUAD(12,16,38,48,.375f,0xff00ff00u),
    QUAD(22,21,53,41,.5f,0xff0000ffu),
    QUAD(10,11,50,50,.125f,0x7fffff00u),  /* alpha == 127, reject */
    QUAD(27,13,48,31,.25f,0x8000ffffu),   /* alpha == 128, no Z write */
    QUAD(33,19,45,37,.3125f,0xffffffffu)
};
static DWORD expected(UINT x,UINT y)
{
    if (x<6 || x>=58 || y<10 || y>=54) return BG;
    if (x>=33 && x<45 && y>=19 && y<37) return 0xffffffffu;
    if (x>=27 && x<48 && y>=13 && y<31) return 0x8000ffffu;
    if (x>=12 && x<38 && y>=16 && y<48) return 0xff00ff00u;
    if (x>=22 && x<53 && y>=21 && y<41) return 0xff0000ffu;
    return 0xffff0000u;
}
static BOOL check_pixels(const D3DLOCKED_RECT *r)
{
    UINT errors=0;
    line("  readback_pitch=%d",r->Pitch);
    if (!r->pBits || r->Pitch<SIDE*4 || r->Pitch>0x7fffffff/SIDE) {
        line("  invalid readback buffer");
        return FALSE;
    }
    for (UINT y=0;y<SIDE;y++) for (UINT x=0;x<SIDE;x++) {
        const BYTE *p=(const BYTE *)r->pBits+y*r->Pitch+4*x;
        DWORD got=p[0]|((DWORD)p[1]<<8)|((DWORD)p[2]<<16)|((DWORD)p[3]<<24);
        DWORD want=expected(x,y);
        if (got!=want && !errors++)
            line("  MISMATCH (%u,%u) ARGB=%08lX expected=%08lX",x,y,got,want);
    }
    line("  compared=4096 errors=%u %s",errors,errors?"FAIL":"OK");
    return !errors;
}

static BOOL draw_layers(IDirect3DDevice9 *d)
{
    for (UINT i=0;i<sizeof layers/sizeof layers[0];i++) {
        if (i==4 || i==5) {
            if (!checked(i==4?"ZWrite off":"ZWrite on",
                IDirect3DDevice9_SetRenderState(d,D3DRS_ZWRITEENABLE,i==5))) return FALSE;
        }
        line("  layer=%u",i+1);
        if (!checked("DrawPrimitiveUP",IDirect3DDevice9_DrawPrimitiveUP(d,
                D3DPT_TRIANGLESTRIP,2,layers[i],sizeof(struct vertex)))) return FALSE;
    }
    return TRUE;
}
static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt=NULL,*z=NULL,*cpu=NULL;
    D3DVIEWPORT9 vp={0,0,SIDE,SIDE,0.f,1.f};
    RECT scissor={6,10,58,54};
    D3DLOCKED_RECT rect={0};
    BOOL ok=FALSE,valid;
    line("  target=64x64 A8R8G8B8 D16 FVF=XYZRHW|DIFFUSE samples=NONE");
    line("  6 layers, LESS, alpha > 127, scissor [6,10,58,54), layer 5 Z writes off");
    STEP("CreateRenderTarget", IDirect3DDevice9_CreateRenderTarget(d,SIDE,SIDE,
          D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&rt,NULL));
    STEP("CreateDepthStencilSurface", IDirect3DDevice9_CreateDepthStencilSurface(d,SIDE,SIDE,
          D3DFMT_D16,D3DMULTISAMPLE_NONE,0,FALSE,&z,NULL));
    STEP("CreateOffscreenPlainSurface", IDirect3DDevice9_CreateOffscreenPlainSurface(
          d,SIDE,SIDE,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,NULL));
    STEP("SetRenderTarget", IDirect3DDevice9_SetRenderTarget(d,0,rt));
    STEP("SetDepthStencilSurface", IDirect3DDevice9_SetDepthStencilSurface(d,z));
    STEP("SetViewport", IDirect3DDevice9_SetViewport(d,&vp));
    STEP("SetFVF", IDirect3DDevice9_SetFVF(d,FVF));
#define RS(key,val) STEP(#key, IDirect3DDevice9_SetRenderState(d,D3DRS_##key,(val)))
    RS(LIGHTING,FALSE);
    RS(CULLMODE,D3DCULL_NONE);
    RS(ZENABLE,D3DZB_TRUE);
    RS(ZWRITEENABLE,TRUE);
    RS(ZFUNC,D3DCMP_LESS);
    RS(ALPHABLENDENABLE,FALSE);
    RS(ALPHATESTENABLE,TRUE);
    RS(ALPHAREF,127);
    RS(ALPHAFUNC,D3DCMP_GREATER);
    STEP("Diffuse", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
    STEP("SelectColor", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
    STEP("DiffuseAlpha", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
    STEP("SelectAlpha", IDirect3DDevice9_SetTextureStageState(d,0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
    STEP("Clear", IDirect3DDevice9_Clear(d,0,NULL,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,BG,1.f,0));
    STEP("SetScissorRect", IDirect3DDevice9_SetScissorRect(d,&scissor));
    RS(SCISSORTESTENABLE,TRUE);
#undef RS
    STEP("BeginScene", IDirect3DDevice9_BeginScene(d));
    valid=draw_layers(d);
    STEP("EndScene", IDirect3DDevice9_EndScene(d));
    if (!valid) goto done;
    STEP("GetRenderTargetData", IDirect3DDevice9_GetRenderTargetData(d,rt,cpu));
    STEP("LockRect", IDirect3DSurface9_LockRect(cpu,&rect,NULL,D3DLOCK_READONLY));
    valid=check_pixels(&rect);
    STEP("UnlockRect", IDirect3DSurface9_UnlockRect(cpu));
    ok=valid;
done:
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (z) IDirect3DSurface9_Release(z);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

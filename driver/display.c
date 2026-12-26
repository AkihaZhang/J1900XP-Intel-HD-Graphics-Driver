/* XPDM display DLL. Engine-managed primary surface, no 3D caps advertised. */
#include <windef.h>
#include <wingdi.h>
#include <winddi.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include "../hal/j19_hal.h"

typedef struct {
    j19_link link; /* first member, unbound in this build */
    HANDLE port;
    HDEV dev;
    HPALETTE pal;
    HSURF screen;
    BOOL active;
    VIDEO_MEMORY map;
    VIDEO_MODE_INFORMATION mode;
} Screen;
#define TAG 0x39314a56
static void zero(void *p, ULONG n) {
    UCHAR *dst=p;
    while (n--) *dst++=0;
}
static void copy_bytes(void *dst, const void *src, ULONG n) {
    UCHAR *t=dst;
    const UCHAR *s=src;
    while (n--) *t++=*s++;
}
static BOOL request(HANDLE port, ULONG code, void *arg, ULONG in, void *res, ULONG out) {
    DWORD wrote=0;
    return !EngDeviceIoControl(port,code,arg,in,res,out,&wrote) && wrote==out;
}
static PVIDEO_MODE_INFORMATION modes(HANDLE port, ULONG *count) {
    VIDEO_NUM_MODES n;
    PVIDEO_MODE_INFORMATION list;
    ULONG bytes;
    if (!request(port,IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES,NULL,0,&n,sizeof n) ||
        n.ModeInformationLength!=sizeof *list || n.NumModes==0 || n.NumModes>64) return NULL;
    bytes=n.NumModes*sizeof *list;
    list=EngAllocMem(FL_ZERO_MEMORY,bytes,TAG);
    if (!list) return NULL;
    if (!request(port,IOCTL_VIDEO_QUERY_AVAIL_MODES,NULL,0,list,bytes)) {
        EngFreeMem(list); return NULL;
    }
    *count=n.NumModes;
    return list;
}
ULONG APIENTRY DrvGetModes(HANDLE port, ULONG bytes, DEVMODEW *out) {
    ULONG count, i;
    PVIDEO_MODE_INFORMATION list=modes(port,&count);
    if (!list) return 0;
    if (out) {
        if (count>bytes/sizeof *out) count=bytes/sizeof *out;
        for (i=0; i<count; ++i) {
            DEVMODEW *o=&out[i];
            zero(o,sizeof *o);
            copy_bytes(o->dmDeviceName,L"j19disp",sizeof L"j19disp");
            o->dmSpecVersion=DM_SPECVERSION; o->dmDriverVersion=0x0200;
            o->dmSize=sizeof *o; o->dmBitsPerPel=list[i].BitsPerPlane;
            o->dmPelsWidth=list[i].VisScreenWidth; o->dmPelsHeight=list[i].VisScreenHeight;
            o->dmDisplayFrequency=list[i].Frequency;
            o->dmFields=DM_BITSPERPEL|DM_PELSWIDTH|DM_PELSHEIGHT|DM_DISPLAYFLAGS|DM_DISPLAYFREQUENCY;
        }
    }
    EngFreeMem(list);
    return count*sizeof *out;
}
static BOOL select_mode(Screen *s, const DEVMODEW *dm) {
    ULONG i, n, picked, best=0;
    PVIDEO_MODE_INFORMATION list=modes(s->port,&n);
    if (!list) return FALSE;
    picked=n;
    for (i=0; i<n; ++i) {
        ULONG w=list[i].VisScreenWidth, h=list[i].VisScreenHeight, bpp=list[i].BitsPerPlane;
        ULONG score=(w==800 && h==600 ? 2 : 0) + (bpp==32);
        if (dm && ((dm->dmPelsWidth || dm->dmPelsHeight) &&
                   (dm->dmPelsWidth!=w || dm->dmPelsHeight!=h))) continue;
        if (dm && ((dm->dmBitsPerPel && dm->dmBitsPerPel!=bpp) || dm->dmDisplayFrequency>1)) continue;
        if (picked==n || score>best) { picked=i; best=score; }
    }
    if (picked<n) copy_bytes(&s->mode,&list[picked],sizeof s->mode);
    EngFreeMem(list);
    return picked<n;
}
DHPDEV APIENTRY DrvEnablePDEV(DEVMODEW *dm, LPWSTR log, ULONG patterns, HSURF *brushes,
    ULONG cbCaps, ULONG *caps, ULONG cbInfo, DEVINFO *info, HDEV dev, LPWSTR name, HANDLE port) {
    Screen *s;
    GDIINFO g;
    DEVINFO di;
    ULONG dpi=96;
    (void)log; (void)patterns; (void)brushes; (void)name;
    if (!caps || !info || cbCaps<FIELD_OFFSET(GDIINFO,ulPanningHorzRes) ||
        cbInfo<FIELD_OFFSET(DEVINFO,flGraphicsCaps2)) return NULL;
    s=EngAllocMem(FL_ZERO_MEMORY,sizeof *s,TAG);
    if (!s) return NULL;
    s->port=port; s->dev=dev;
    if (!select_mode(s,dm)) { EngFreeMem(s); return NULL; }
    s->pal=EngCreatePalette(PAL_BITFIELDS,0,NULL,s->mode.RedMask,s->mode.GreenMask,s->mode.BlueMask);
    if (!s->pal) { EngFreeMem(s); return NULL; }
    if (dm && dm->dmLogPixels>=72 && dm->dmLogPixels<=240) dpi=dm->dmLogPixels;
    zero(&g,sizeof g); zero(&di,sizeof di);
    g.ulVersion=0x5000; g.ulTechnology=DT_RASDISPLAY;
    g.ulHorzRes=g.ulPanningHorzRes=s->mode.VisScreenWidth;
    g.ulVertRes=g.ulPanningVertRes=s->mode.VisScreenHeight;
    g.ulHorzSize=s->mode.XMillimeter; g.ulVertSize=s->mode.YMillimeter;
    g.cBitsPixel=s->mode.BitsPerPlane; g.cPlanes=1; g.ulNumColors=(ULONG)-1;
    g.ulLogPixelsX=g.ulLogPixelsY=g.ulDevicePelsDPI=dpi;
    g.flTextCaps=TC_RA_ABLE; g.ulDACRed=s->mode.NumberRedBits;
    g.ulDACGreen=s->mode.NumberGreenBits; g.ulDACBlue=s->mode.NumberBlueBits;
    g.ulAspectX=g.ulAspectY=36; g.ulAspectXY=51;
    g.xStyleStep=g.yStyleStep=1; g.denStyleStep=3;
    g.ulPrimaryOrder=PRIMARY_ORDER_CBA; g.ulHTPatternSize=HT_PATSIZE_4x4_M;
    g.ulHTOutputFormat=g.cBitsPixel==16 ? HT_FORMAT_16BPP : HT_FORMAT_32BPP; g.flHTFlags=HT_FLAG_ADDITIVE_PRIMS;
    g.ulVRefresh=s->mode.Frequency; g.ulBltAlignment=1;
    di.iDitherFormat=g.cBitsPixel==16 ? BMF_16BPP : BMF_32BPP; di.hpalDefault=s->pal;
    di.flGraphicsCaps=GCAPS_OPAQUERECT|GCAPS_ALTERNATEFILL|GCAPS_WINDINGFILL;
    copy_bytes(caps,&g,cbCaps<sizeof g ? cbCaps : sizeof g);
    copy_bytes(info,&di,cbInfo<sizeof di ? cbInfo : sizeof di);
    return (DHPDEV)s;
}
VOID APIENTRY DrvCompletePDEV(DHPDEV handle, HDEV dev) { ((Screen*)handle)->dev=dev; }
BOOL APIENTRY DrvAssertMode(DHPDEV handle, BOOL on) {
    Screen *s=(Screen*)handle;
    VIDEO_MODE v;
    v.RequestedMode=s->mode.ModeIndex|VIDEO_MODE_MAP_MEM_LINEAR;
    s->active=FALSE;
    if (!j19_shutdown(handle)) return FALSE;
    if (on) {
        s->active=request(s->port,IOCTL_VIDEO_SET_CURRENT_MODE,&v,sizeof v,NULL,0);
        return s->active;
    }
    return request(s->port,IOCTL_VIDEO_RESET_DEVICE,NULL,0,NULL,0);
}
VOID APIENTRY DrvDisableSurface(DHPDEV handle) {
    Screen *s=(Screen*)handle;
    DrvDisableDirectDraw(handle);
    s->active=FALSE;
    if (s->screen) { EngDeleteSurface(s->screen); s->screen=NULL; }
    if (s->map.RequestedVirtualAddress &&
        request(s->port,IOCTL_VIDEO_UNMAP_VIDEO_MEMORY,&s->map,sizeof s->map,NULL,0))
        s->map.RequestedVirtualAddress=NULL;
}
HSURF APIENTRY DrvEnableSurface(DHPDEV handle) {
    Screen *s=(Screen*)handle;
    VIDEO_MEMORY_INFORMATION mem;
    SIZEL size;
    if (s->screen || s->map.RequestedVirtualAddress || !DrvAssertMode(handle,TRUE)) return NULL;
    if (!request(s->port,IOCTL_VIDEO_MAP_VIDEO_MEMORY,&s->map,sizeof s->map,&mem,sizeof mem))
        goto fail;
    s->map.RequestedVirtualAddress=mem.VideoRamBase;
    size.cx=s->mode.VisScreenWidth; size.cy=s->mode.VisScreenHeight;
    if (!mem.FrameBufferBase || mem.FrameBufferBase!=mem.VideoRamBase || mem.FrameBufferLength<s->mode.ScreenStride*s->mode.VisScreenHeight)
        goto fail;
    s->screen=(HSURF)EngCreateBitmap(size,s->mode.ScreenStride,
        s->mode.BitsPerPlane==16 ? BMF_16BPP : BMF_32BPP,BMF_TOPDOWN,mem.FrameBufferBase);
    if (s->screen && EngAssociateSurface(s->screen,s->dev,HOOK_BITBLT|HOOK_COPYBITS)) return s->screen;
fail:
    DrvDisableSurface(handle);
    DrvAssertMode(handle,FALSE);
    return NULL;
}
VOID APIENTRY DrvDisablePDEV(DHPDEV handle) {
    Screen *s=(Screen*)handle;
    DrvDisableSurface(handle);
    EngDeletePalette(s->pal);
    EngFreeMem(s);
}
#include "blit.h"
VOID APIENTRY DrvDisableDriver(VOID) {}
#define ENTRY(name) {INDEX_##name,(PFN)name}
static DRVFN table[]={
    ENTRY(DrvEnablePDEV), ENTRY(DrvCompletePDEV), ENTRY(DrvDisablePDEV),
    ENTRY(DrvEnableSurface), ENTRY(DrvDisableSurface), ENTRY(DrvAssertMode),
    ENTRY(DrvDisableDriver), ENTRY(DrvGetModes), ENTRY(DrvBitBlt), ENTRY(DrvCopyBits),
    ENTRY(DrvGetDirectDrawInfo), ENTRY(DrvEnableDirectDraw), ENTRY(DrvDisableDirectDraw)
};
BOOL APIENTRY DrvEnableDriver(ULONG engine, ULONG bytes, DRVENABLEDATA *d) {
    if (engine<DDI_DRIVER_VERSION_NT5 || !d || bytes<sizeof *d) return FALSE;
    d->iDriverVersion=DDI_DRIVER_VERSION_NT5;
    d->c=sizeof table/sizeof table[0];
    d->pdrvfn=table;
    return TRUE;
}

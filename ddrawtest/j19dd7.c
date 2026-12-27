/* XP DirectDraw 7 hardware-only API probe. No mode change, no primary write. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define DIRECTDRAW_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <stdarg.h>
#define REPORT_BASE "j19dd7"
#define REPORT_TITLE "J19DD7 v3 / XP SP2 or SP3 x86 / target 8086:0F31 / DirectDraw 7 hardware only"
#include "../d3dtest/diagnostic.h"

typedef HRESULT (WINAPI *CreateDD)(GUID *,void **,REFIID,IUnknown *);
static const GUID dd7={0x15e65ec0,0x3b9c,0x11d2,{0xb9,0x2f,0x00,0x60,0x97,0x97,0xea,0x5b}};
static void wipe(void *p, DWORD n) { BYTE *b=p; while(n--) *b++=0; }
static BOOL blt(IDirectDrawSurface7 *dst, RECT *area, IDirectDrawSurface7 *src,
                RECT *from, DWORD color, DWORD flags) {
    DDBLTFX fx;
    HRESULT hr;
    DWORD start=GetTickCount();
    wipe(&fx,sizeof fx);
    fx.dwSize=sizeof fx; fx.dwFillColor=color;
    for (unsigned i=0;i<128;i++) {
        hr=IDirectDrawSurface7_Blt(dst,area,src,from,
             DDBLT_DONOTWAIT|(src ? flags : DDBLT_COLORFILL),src ? NULL : &fx);
        if (hr!=DDERR_WASSTILLDRAWING || GetTickCount()-start>=1000) break;
        Sleep(1);
    }
    return checked(flags?"Blt source key":src?"Blt video copy":"Blt color fill",hr);
}

static BOOL readback(IDirectDrawSurface7 *s, DWORD bpp, DWORD mask, DWORD fg, DWORD bg, BOOL scale) {
    DDSURFACEDESC2 m;
    DWORD mismatches=0, start=GetTickCount();
    HRESULT hr;
    for (unsigned i=0;i<128;i++) {
        wipe(&m,sizeof m); m.dwSize=sizeof m;
        hr=IDirectDrawSurface7_Lock(s,NULL,&m,DDLOCK_DONOTWAIT|DDLOCK_READONLY,NULL);
        if (hr!=DDERR_WASSTILLDRAWING || GetTickCount()-start>=1000) break;
        Sleep(1);
    }
    if (!checked("Lock",hr)) return FALSE;
    BOOL valid=m.lpSurface && m.lPitch>=(LONG)(SIDE*bpp) && m.lPitch<=65536 &&
        m.dwWidth==SIDE && m.dwHeight==SIDE && (m.dwFlags&DDSD_PITCH);
    if (valid) {
        for (unsigned y=0;y<SIDE;y++) {
            const BYTE *row=(const BYTE *)m.lpSurface+y*m.lPitch;
            for (unsigned x=0;x<SIDE;x++) {
                const BYTE *p=row+x*bpp;
                DWORD v=p[0]|(p[1]<<8);
                if (bpp==4) v|=(DWORD)p[2]<<16;
                DWORD expected=x>=11 && x<43 && y>=9 && y<33 ? fg : bg;
                if (scale) {
                    BOOL inside=x>=8 && x<56 && y>=8 && y<56;
                    BOOL green=x>=16 && x<48 && y>=16 && y<44;
                    expected=green?fg:inside?(bpp==2?31u:255u):bg;
                }
                if ((v&mask)!=expected) mismatches++;
            }
        }
    }
    hr=IDirectDrawSurface7_Unlock(s,NULL);
    line("  mapping_valid=%u mismatches=%lu",valid,mismatches);
    return checked("Unlock",hr) && valid && !mismatches;
}

#define REQUIRE(op,call) if (!checked(op,call)) goto done
static int test(IDirectDraw7 *dd) {
    static DDCAPS hw;
    static DDDEVICEIDENTIFIER2 id;
    IDirectDrawSurface7 *surface[2]={NULL,NULL};
    DDSURFACEDESC2 m;
    DWORD bpp=0,required=DDSCAPS_OFFSCREENPLAIN|DDSCAPS_VIDEOMEMORY;
    BOOL pass=FALSE, target=FALSE;
    RECT src={2,3,34,27},dst={11,9,43,33};
    REQUIRE("Normal",IDirectDraw7_SetCooperativeLevel(dd,NULL,DDSCL_NORMAL));
    REQUIRE("GetDeviceIdentifier",IDirectDraw7_GetDeviceIdentifier(dd,&id,0));
    target=id.dwVendorId==0x8086 && id.dwDeviceId==0x0f31;
    char *driver=basename_only(id.szDriver,sizeof id.szDriver);
    id.szDescription[sizeof id.szDescription-1]=0;
    suspect_runtime |= software_hint(driver)!=NULL || software_hint(id.szDescription)!=NULL;
    line("  adapter=%04lX:%04lX driver=%s",id.dwVendorId,id.dwDeviceId,driver);
    hw.dwSize=sizeof hw;
    REQUIRE("GetCaps",IDirectDraw7_GetCaps(dd,&hw,NULL));
    line("  hw_caps=0x%08lX key_caps=0x%08lX",hw.dwCaps,hw.dwCKeyCaps);
    if ((hw.dwCaps&(DDCAPS_NOHARDWARE|DDCAPS_BLT|DDCAPS_BLTCOLORFILL))!=
        (DDCAPS_BLT|DDCAPS_BLTCOLORFILL)) goto done;
    for (unsigned i=0;i<2;i++) {
        wipe(&m,sizeof m); m.dwSize=sizeof m;
        m.dwFlags=DDSD_CAPS|DDSD_WIDTH|DDSD_HEIGHT;
        m.dwWidth=m.dwHeight=SIDE;
        m.ddsCaps.dwCaps=required;
        REQUIRE("CreateSurface",IDirectDraw7_CreateSurface(dd,&m,&surface[i],NULL));
        if (!surface[i]) goto done;
        wipe(&m,sizeof m); m.dwSize=sizeof m;
        REQUIRE("GetSurfaceDesc",IDirectDrawSurface7_GetSurfaceDesc(surface[i],&m));
        DDPIXELFORMAT *f=&m.ddpfPixelFormat;
        line("  surface=%u caps=0x%08lX bpp=%lu",i,m.ddsCaps.dwCaps,f->dwRGBBitCount);
        if (m.dwWidth!=SIDE || m.dwHeight!=SIDE ||
            (m.ddsCaps.dwCaps&(required|DDSCAPS_SYSTEMMEMORY))!=required ||
            !(f->dwFlags&DDPF_RGB) ||
            !((f->dwRGBBitCount==16 && f->dwRBitMask==0xf800 && f->dwGBitMask==0x7e0 &&
               f->dwBBitMask==31) || (f->dwRGBBitCount==32 && f->dwRBitMask==0xff0000 &&
               f->dwGBitMask==0xff00 && f->dwBBitMask==255))) goto done;
        if (i && bpp!=f->dwRGBBitCount/8) goto done;
        bpp=f->dwRGBBitCount/8;
    }
    DWORD fg=bpp==2 ? 0x07e0 : 0xff00, bg=bpp==2 ? 0xf81f : 0xff00ff;
    DDCOLORKEY key={bpp==2?31u:255u,bpp==2?31u:255u};
    pass=blt(surface[0],NULL,NULL,NULL,key.dwColorSpaceLowValue,0) &&
         blt(surface[0],&src,NULL,NULL,fg,0) &&
         blt(surface[1],NULL,NULL,NULL,bg,0) && blt(surface[1],&dst,surface[0],&src,0,0) &&
         readback(surface[1],bpp,fg|bg,fg,bg,FALSE);
    line("  plain_copy=%s",pass?"PASS":"INCOMPLETE");
    if (pass && (hw.dwCaps&DDCAPS_COLORKEY) && (hw.dwCKeyCaps&DDCKEYCAPS_SRCBLT)) {
        /* Repeat over a larger area including a nonzero blue key border.
         * A no-op and an opaque copy now fail for different pixels. */
        RECT from={0,0,40,32},to={9,6,49,38};
        pass=checked("SetColorKey",IDirectDrawSurface7_SetColorKey(surface[0],DDCKEY_SRCBLT,&key)) &&
             blt(surface[1],NULL,NULL,NULL,bg,0) &&
             blt(surface[1],&to,surface[0],&from,0,DDBLT_KEYSRC) &&
             readback(surface[1],bpp,fg|bg,fg,bg,FALSE);
        line("  source_key=%s",pass?"PASS":"INCOMPLETE");
    } else line("  source_key=SKIPPED");
    line("  fx_caps=0x%08lX",hw.dwFXCaps);
    if (pass && (hw.dwCaps&DDCAPS_BLTSTRETCH) &&
        (hw.dwFXCaps&(DDFXCAPS_BLTSTRETCHX|DDFXCAPS_BLTSTRETCHXN)) &&
        (hw.dwFXCaps&(DDFXCAPS_BLTSTRETCHY|DDFXCAPS_BLTSTRETCHYN))) {
        /* Plain Blt even with a key installed. The blue border must copy.
         * Strict point-sampling test, including the untouched exterior. */
        RECT inner={4,4,20,18},from={0,0,24,24},to={8,8,56,56};
        pass=blt(surface[0],NULL,NULL,NULL,key.dwColorSpaceLowValue,0) &&
             blt(surface[0],&inner,NULL,NULL,fg,0) &&
             blt(surface[1],NULL,NULL,NULL,bg,0) &&
             blt(surface[1],&to,surface[0],&from,0,0) &&
             readback(surface[1],bpp,fg|bg,fg,bg,TRUE);
        line("  stretch2x_point=%s",pass?"PASS":"INCOMPLETE");
    } else line("  stretch2x_point=SKIPPED");
done:
    for (unsigned i=0;i<2;i++) if (surface[i]) IDirectDrawSurface7_Release(surface[i]);
    line("  dd7_readback=%s target=%u suspect=%u",pass ? "PASS" : "INCOMPLETE",target,suspect_runtime);
    return !target || suspect_runtime ? OTHER : pass ? OK_CANDIDATE : TEST_FAILED;
}

static int run(void) {
    WCHAR path[MAX_PATH], loaded[MAX_PATH];
    static OSVERSIONINFOEXW os;
    SYSTEM_INFO sys;
    UINT n=GetSystemDirectoryW(path,MAX_PATH);
    if (!n || n>MAX_PATH-11) return SETUP_ERROR;
    lstrcatW(path,L"\\ddraw.dll");
    HMODULE m=LoadLibraryW(path);
    if (!m) return SETUP_ERROR;
    int result=SETUP_ERROR;
    n=GetModuleFileNameW(m,loaded,MAX_PATH);
    os.dwOSVersionInfoSize=sizeof os;
    GetNativeSystemInfo(&sys);
    suspect_runtime=!n || n>=MAX_PATH || lstrcmpiW(loaded,path) ||
        GetProcAddress(GetModuleHandleA("ntdll.dll"),"wine_get_version") ||
        GetSystemMetrics(SM_REMOTESESSION) || !GetVersionExW((OSVERSIONINFOW *)&os) ||
        os.dwMajorVersion!=5 || os.dwMinorVersion!=1 || os.dwBuildNumber!=2600 ||
        os.dwPlatformId!=VER_PLATFORM_WIN32_NT || os.wProductType!=VER_NT_WORKSTATION ||
        (os.wServicePackMajor!=2 && os.wServicePackMajor!=3) ||
        sys.wProcessorArchitecture!=PROCESSOR_ARCHITECTURE_INTEL;
    CreateDD create=(CreateDD)(void *)GetProcAddress(m,"DirectDrawCreateEx");
    IDirectDraw7 *dd=NULL;
    if (create && checked("DDCREATE_HARDWAREONLY",
        create((GUID *)DDCREATE_HARDWAREONLY,(void **)&dd,&dd7,NULL)) && dd) {
        result=test(dd);
        IDirectDraw7_Release(dd);
    }
    FreeLibrary(m);
    return result;
}

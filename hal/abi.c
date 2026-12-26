/* Reference values independently compiled from NT SDK headers, x86. */
#include <windef.h>
#include <wingdi.h>
#include <ddraw.h>
#include <winddi.h>
#include <stddef.h>
_Static_assert(sizeof(DD_CALLBACKS) == 44, "size_DD_CALLBACKS");
_Static_assert(sizeof(DD_SURFACECALLBACKS) == 64, "size_DD_SURFACECALLBACKS");
_Static_assert(sizeof(DD_PALETTECALLBACKS) == 16, "size_DD_PALETTECALLBACKS");
_Static_assert(sizeof(DD_HALINFO) == 416, "size_DD_HALINFO");
_Static_assert(sizeof(DD_SURFACE_GLOBAL) == 76, "size_DD_SURFACE_GLOBAL");
_Static_assert(sizeof(DD_SURFACE_LOCAL) == 60, "size_DD_SURFACE_LOCAL");
_Static_assert(sizeof(DDNTCORECAPS) == 316, "size_DDNTCORECAPS");
_Static_assert(sizeof(VIDEOMEMORYINFO) == 76, "size_VIDEOMEMORYINFO");
_Static_assert(sizeof(DD_CREATESURFACEDATA) == 24, "size_DD_CREATESURFACEDATA");
_Static_assert(sizeof(DD_CANCREATESURFACEDATA) == 20, "size_DD_CANCREATESURFACEDATA");
_Static_assert(sizeof(DD_LOCKDATA) == 48, "size_DD_LOCKDATA");
_Static_assert(sizeof(DD_UNLOCKDATA) == 16, "size_DD_UNLOCKDATA");
_Static_assert(sizeof(DD_BLTDATA) == 212, "size_DD_BLTDATA");
_Static_assert(sizeof(DD_GETBLTSTATUSDATA) == 20, "size_DD_GETBLTSTATUSDATA");
_Static_assert(sizeof(DD_DESTROYSURFACEDATA) == 16, "size_DD_DESTROYSURFACEDATA");
_Static_assert(sizeof(D3DNTHAL_CONTEXTCREATEDATA) == 24, "size_D3DNTHAL_CONTEXTCREATEDATA");
_Static_assert(sizeof(D3DNTHAL_CONTEXTDESTROYDATA) == 8, "size_D3DNTHAL_CONTEXTDESTROYDATA");
_Static_assert(sizeof(D3DNTHAL_CALLBACKS) == 140, "size_D3DNTHAL_CALLBACKS");
_Static_assert(sizeof(D3DNTHAL_CALLBACKS2) == 28, "size_D3DNTHAL_CALLBACKS2");
_Static_assert(sizeof(D3DNTHAL_CALLBACKS3) == 24, "size_D3DNTHAL_CALLBACKS3");
_Static_assert(sizeof(D3DNTHAL_DRAWPRIMITIVES2DATA) == 56, "size_D3DNTHAL_DRAWPRIMITIVES2DATA");
_Static_assert(sizeof(D3DNTHAL_SETRENDERTARGETDATA) == 16, "size_D3DNTHAL_SETRENDERTARGETDATA");
_Static_assert(sizeof(DD_GETDRIVERINFODATA) == 44, "size_DD_GETDRIVERINFODATA");
_Static_assert(sizeof(DD_DIRECTDRAW_GLOBAL) == 16, "size_DD_DIRECTDRAW_GLOBAL");
_Static_assert(sizeof(DDSURFACEDESC) == 108, "size_DDSURFACEDESC");
_Static_assert(sizeof(DDBLTFX) == 100, "size_DDBLTFX");
_Static_assert(sizeof(DDPIXELFORMAT) == 32, "size_DDPIXELFORMAT");
_Static_assert(offsetof(DD_BLTDATA, ddRVal) == 152, "off_DD_BLTDATA_ddRVal");
_Static_assert(offsetof(DD_BLTDATA, IsClipped) == 160, "off_DD_BLTDATA_IsClipped");
_Static_assert(offsetof(DD_BLTDATA, dwAFlags) == 204, "off_DD_BLTDATA_dwAFlags");
_Static_assert(offsetof(DDBLTFX, dwFillColor) == 80, "off_DDBLTFX_dwFillColor");
_Static_assert(offsetof(DD_SURFACE_GLOBAL, ddpfSurface) == 36, "off_DD_SURFACE_GLOBAL_ddpfSurface");
_Static_assert(offsetof(DD_SURFACE_LOCAL, lpSurfMore) == 32, "off_DD_SURFACE_LOCAL_lpSurfMore");
_Static_assert(offsetof(DDNTCORECAPS, dwRops) == 100, "off_DDNTCORECAPS_dwRops");
_Static_assert(offsetof(DDNTCORECAPS, ddsCaps) == 132, "off_DDNTCORECAPS_ddsCaps");
_Static_assert(offsetof(DD_HALINFO, GetDriverInfo) == 396, "off_DD_HALINFO_GetDriverInfo");
_Static_assert(offsetof(DD_HALINFO, lpD3DHALCallbacks) == 408, "off_DD_HALINFO_lpD3DHALCallbacks");
_Static_assert(offsetof(DD_LOCKDATA, fpProcess) == 44, "off_DD_LOCKDATA_fpProcess");
_Static_assert(offsetof(D3DNTHAL_DRAWPRIMITIVES2DATA, dwErrorOffset) == 52, "off_D3DNTHAL_DRAWPRIMITIVES2DATA_dwErrorOffset");
_Static_assert(offsetof(D3DNTHAL_CALLBACKS3, DrawPrimitives2) == 20, "off_D3DNTHAL_CALLBACKS3_DrawPrimitives2");
_Static_assert(sizeof(D3DNTHAL_CLEAR2DATA) == 32, "Clear2");
_Static_assert(sizeof(D3DNTHAL_VALIDATETEXTURESTAGESTATEDATA) == 20, "validate");
_Static_assert(sizeof(DDNT_GETDRIVERINFO2DATA) == 16, "gdi2");
_Static_assert(sizeof(DDNT_GETFORMATCOUNTDATA) == 24, "formatCount");
_Static_assert(sizeof(DDNT_GETFORMATDATA) == 52, "getFormat");
_Static_assert(sizeof(DDNT_DXVERSION) == 24, "DX version");
_Static_assert(offsetof(DDNT_GETDRIVERINFO2DATA,dwMagic) == 4, "gdi2 magic");
_Static_assert(offsetof(DDNT_GETFORMATDATA,format) == 20, "format");
_Static_assert(offsetof(DDPIXELFORMAT,dwOperations) == 16, "ops");
_Static_assert(offsetof(DD_GETDRIVERINFODATA,lpvData) == 32, "info buffer");
_Static_assert(sizeof(DD_DIRECTDRAW_LOCAL) == 4, "DD local");
_Static_assert(sizeof(DD_SURFACE_MORE) == 28, "surface more");
_Static_assert(offsetof(DD_SURFACE_MORE,dwSurfaceHandle) == 24, "runtime handle");
_Static_assert(sizeof(DD_CREATESURFACEEXDATA) == 16, "CreateSurfaceEx");
_Static_assert(sizeof(DD_DESTROYDDLOCALDATA) == 12, "DestroyDDLocal");
_Static_assert(sizeof(DD_MISCELLANEOUS2CALLBACKS) == 24, "misc2");
_Static_assert(offsetof(DD_MISCELLANEOUS2CALLBACKS,CreateSurfaceEx) == 12, "misc2 create");
_Static_assert(offsetof(DD_MISCELLANEOUS2CALLBACKS,DestroyDDLocal) == 20, "misc2 destroy");

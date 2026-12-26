#pragma once
/* Narrow NT5 x86 ABI for the entries we implement. Unused fields retain
 * their slots. Use the SDK ddraw.h for public DX types and constants. */
#include <ddraw.h>

typedef struct _VIDEOMEMORY VIDEOMEMORY;
typedef struct {
    ULONG_PTR fpPrimary;
    DWORD dwFlags, dwDisplayWidth, dwDisplayHeight;
    LONG lDisplayPitch;
    DDPIXELFORMAT ddpfDisplay;
    DWORD dwOffscreenAlign, dwOverlayAlign, dwTextureAlign, dwZBufferAlign, dwAlphaAlign;
    PVOID pvPrimary;
} VIDEOMEMORYINFO;

typedef struct _DD_DIRECTDRAW_GLOBAL {
    PVOID dhpdev;
    ULONG_PTR unused[3];
} DD_DIRECTDRAW_GLOBAL;
typedef struct { DD_DIRECTDRAW_GLOBAL *lpGbl; } DD_DIRECTDRAW_LOCAL;
typedef struct {
    DWORD dwBlockSizeY, dwBlockSizeX;
    ULONG_PTR fpVidMem;
    union { LONG lPitch; DWORD dwLinearSize; };
    LONG yHint, xHint;
    DWORD wHeight, wWidth;
    ULONG_PTR dwReserved1;
    DDPIXELFORMAT ddpfSurface;
    ULONG_PTR fpHeapOffset;
    HANDLE hCreatorProcess;
} DD_SURFACE_GLOBAL;

typedef struct {
    DWORD dwMipMapCount;
    PVOID lpVideoPort;
    DWORD dwOverlayFlags;
    DWORD capsEx[3];
    DWORD dwSurfaceHandle;
} DD_SURFACE_MORE;
typedef struct _DD_SURFACE_LOCAL {
    DD_SURFACE_GLOBAL *lpGbl;
    DWORD dwFlags;
    DDSCAPS ddsCaps;
    ULONG_PTR dwReserved1;
    DDCOLORKEY keys[2];
    DD_SURFACE_MORE *lpSurfMore;
    PVOID attachments[2];
    RECT rcOverlaySrc;
} DD_SURFACE_LOCAL, *PDD_SURFACE_LOCAL;

typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DDSURFACEDESC *lpDDSurfaceDesc;
    DWORD bIsDifferentPixelFormat;
    HRESULT ddRVal;
    PVOID unused;
} DD_CANCREATESURFACEDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DD_SURFACE_LOCAL *lpDDSurface;
    DWORD dwFlags;
    DDCOLORKEY ckNew;
    HRESULT ddRVal;
    PVOID unused;
} DD_SETCOLORKEYDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DDSURFACEDESC *lpDDSurfaceDesc;
    DD_SURFACE_LOCAL **lplpSList;
    DWORD dwSCnt;
    HRESULT ddRVal;
    PVOID unused;
} DD_CREATESURFACEDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DD_SURFACE_LOCAL *lpDDSurface;
    HRESULT ddRVal;
    PVOID unused;
} DD_DESTROYSURFACEDATA, DD_UNLOCKDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DD_SURFACE_LOCAL *lpDDSurface;
    DWORD bHasRect;
    RECTL rArea;
    LPVOID lpSurfData;
    HRESULT ddRVal;
    PVOID unused;
    DWORD dwFlags;
    ULONG_PTR fpProcess;
} DD_LOCKDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DD_SURFACE_LOCAL *lpDDDestSurface;
    RECTL rDest;
    DD_SURFACE_LOCAL *lpDDSrcSurface;
    RECTL rSrc;
    DWORD dwFlags, dwROPFlags;
    DDBLTFX bltFX;
    HRESULT ddRVal;
    PVOID unused;
    BOOL IsClipped;
    RECTL originals[2];
    DWORD dwRectCnt;
    LPRECT prDestRects;
    DWORD dwAFlags, scale;
} DD_BLTDATA;
typedef struct {
    DD_DIRECTDRAW_GLOBAL *lpDD;
    DD_SURFACE_LOCAL *lpDDSurface;
    DWORD dwFlags;
    HRESULT ddRVal;
    PVOID unused;
} DD_GETBLTSTATUSDATA;
typedef struct _DD_CALLBACKS {
    DWORD dwSize, dwFlags;
    PVOID destroy;
    DWORD (APIENTRY *CreateSurface)(DD_CREATESURFACEDATA *);
    PVOID unused[3];
    DWORD (APIENTRY *CanCreateSurface)(DD_CANCREATESURFACEDATA *);
    PVOID remaining[3];
} DD_CALLBACKS;
typedef struct _DD_SURFACECALLBACKS {
    DWORD dwSize, dwFlags;
    DWORD (APIENTRY *DestroySurface)(DD_DESTROYSURFACEDATA *);
    PVOID unused[2];
    DWORD (APIENTRY *Lock)(DD_LOCKDATA *);
    DWORD (APIENTRY *Unlock)(DD_UNLOCKDATA *);
    DWORD (APIENTRY *Blt)(DD_BLTDATA *);
    DWORD (APIENTRY *SetColorKey)(DD_SETCOLORKEYDATA *);
    PVOID add_attached;
    DWORD (APIENTRY *GetBltStatus)(DD_GETBLTSTATUSDATA *);
    PVOID remaining[5];
} DD_SURFACECALLBACKS;
typedef struct _DD_PALETTECALLBACKS {
    DWORD dwSize, dwFlags;
    PVOID unused[2];
} DD_PALETTECALLBACKS;
typedef struct {
    PVOID dhpdev;
    DWORD dwSize, dwFlags;
    GUID guidInfo;
    DWORD dwExpectedSize;
    PVOID lpvData;
    DWORD dwActualSize;
    HRESULT ddRVal;
} DD_GETDRIVERINFODATA;
typedef struct {
    DWORD dwSize, dwCaps, dwCaps2, dwCKeyCaps, unused[11];
    DWORD dwVidMemTotal, dwVidMemFree, alignments[8], dwRops[8];
    DDSCAPS ddsCaps;
    DWORD extended[45];
} DDNTCORECAPS;
typedef struct {
    DWORD dwSize, dwFlags;
    DWORD (APIENTRY *CanCreateD3DBuffer)(DD_CANCREATESURFACEDATA *);
    DWORD (APIENTRY *CreateD3DBuffer)(DD_CREATESURFACEDATA *);
    DWORD (APIENTRY *DestroyD3DBuffer)(DD_DESTROYSURFACEDATA *);
    DWORD (APIENTRY *LockD3DBuffer)(DD_LOCKDATA *);
    DWORD (APIENTRY *UnlockD3DBuffer)(DD_UNLOCKDATA *);
} DD_D3DBUFCALLBACKS;
typedef struct _DD_HALINFO {
    DWORD dwSize;
    VIDEOMEMORYINFO vmiData;
    DDNTCORECAPS ddCaps;
    DWORD (APIENTRY *GetDriverInfo)(DD_GETDRIVERINFODATA *);
    DWORD dwFlags;
    PVOID lpD3DGlobalDriverData, lpD3DHALCallbacks;
    DD_D3DBUFCALLBACKS *lpD3DBufCallbacks;
} DD_HALINFO;

typedef struct {
    DWORD dwFlags;
    DD_DIRECTDRAW_LOCAL *lpDDLcl;
    DD_SURFACE_LOCAL *lpDDSLcl;
    HRESULT ddRVal;
} DD_CREATESURFACEEXDATA;
typedef struct {
    DWORD dwFlags;
    DD_DIRECTDRAW_LOCAL *pDDLcl;
    HRESULT ddRVal;
} DD_DESTROYDDLOCALDATA;
typedef struct {
    DWORD dwSize, dwFlags;
    PVOID AlphaBlt;
    DWORD (APIENTRY *CreateSurfaceEx)(DD_CREATESURFACEEXDATA *);
    PVOID GetDriverState;
    DWORD (APIENTRY *DestroyDDLocal)(DD_DESTROYDDLOCALDATA *);
} DD_MISCELLANEOUS2CALLBACKS;

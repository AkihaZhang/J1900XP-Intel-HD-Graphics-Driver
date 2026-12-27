#pragma once
/* NT DX runtime callbacks, x86 only. Never use the Win9x DDHAL layout. */
typedef struct {
    DD_DIRECTDRAW_LOCAL *lpDDLcl;
    DD_SURFACE_LOCAL *lpDDSLcl, *lpDDSZLcl;
    DWORD dwPID;
    ULONG_PTR dwhContext;
    HRESULT ddrval;
} D3DNTHAL_CONTEXTCREATEDATA;
typedef struct {
    ULONG_PTR dwhContext;
    HRESULT ddrval;
} D3DNTHAL_CONTEXTDESTROYDATA;
typedef struct {
    DWORD dwPID;
    HRESULT ddrval;
} D3DNTHAL_CONTEXTDESTROYALLDATA;
typedef struct {
    DWORD dwSize;
    DWORD (APIENTRY *ContextCreate)(D3DNTHAL_CONTEXTCREATEDATA *);
    DWORD (APIENTRY *ContextDestroy)(D3DNTHAL_CONTEXTDESTROYDATA *);
    DWORD (APIENTRY *ContextDestroyAll)(D3DNTHAL_CONTEXTDESTROYALLDATA *);
    PVOID unused[31];
} D3DNTHAL_CALLBACKS;
typedef struct {
    ULONG_PTR dwhContext;
    DD_SURFACE_LOCAL *lpDDS, *lpDDSZ;
    HRESULT ddrval;
} D3DNTHAL_SETRENDERTARGETDATA;
typedef struct {
    DWORD dwSize, dwFlags;
    DWORD (APIENTRY *SetRenderTarget)(D3DNTHAL_SETRENDERTARGETDATA *);
    PVOID unused[4];
} D3DNTHAL_CALLBACKS2;
typedef struct {
    ULONG_PTR dwhContext;
    DWORD dwFlags, dwVertexType;
    DD_SURFACE_LOCAL *lpDDCommands;
    DWORD dwCommandOffset, dwCommandLength;
    DD_SURFACE_LOCAL *lpDDVertex;
    DWORD dwVertexOffset, dwVertexLength, dwReqVertexBufSize, dwReqCommandBufSize;
    LPDWORD lpdwRStates;
    union { DWORD dwVertexSize; HRESULT ddrval; };
    DWORD dwErrorOffset;
} D3DNTHAL_DRAWPRIMITIVES2DATA;
typedef struct {
    ULONG_PTR dwhContext;
    DWORD dwFlags, dwFillColor, depthBits, dwFillStencil;
    RECT *lpRects;
    DWORD dwNumRects;
    HRESULT ddrval;
} D3DNTHAL_CLEAR2DATA;
typedef struct {
    ULONG_PTR dwhContext;
    DWORD dwFlags, dwReserved, dwNumPasses;
    HRESULT ddrval;
} D3DNTHAL_VALIDATETEXTURESTAGESTATEDATA;
typedef struct {
    DWORD dwSize, dwFlags;
    DWORD (APIENTRY *Clear2)(D3DNTHAL_CLEAR2DATA *);
    PVOID reserved;
    DWORD (APIENTRY *ValidateTextureStageState)(D3DNTHAL_VALIDATETEXTURESTAGESTATEDATA *);
    DWORD (APIENTRY *DrawPrimitives2)(D3DNTHAL_DRAWPRIMITIVES2DATA *);
} D3DNTHAL_CALLBACKS3;

/* NT GetDriverInfo2. The caller provides an in/out buffer, never a pointer
 * to additional memory in dwReserved. These requests share the stereo GUID. */
typedef struct {
    DWORD dwReserved, dwMagic, dwType, dwExpectedSize;
} DDNT_GETDRIVERINFO2DATA;
typedef struct {
    DDNT_GETDRIVERINFO2DATA gdi2;
    DWORD dwFormatCount, dwReserved;
} DDNT_GETFORMATCOUNTDATA;
typedef struct {
    DDNT_GETDRIVERINFO2DATA gdi2;
    DWORD dwFormatIndex;
    DDPIXELFORMAT format;
} DDNT_GETFORMATDATA;
typedef struct {
    DDNT_GETDRIVERINFO2DATA gdi2;
    DWORD dwDXVersion, dwReserved;
} DDNT_DXVERSION;
/* Wire format checks only. DP2 input may be unaligned. */
typedef struct {
    DWORD dwSource;
    RECTL rSource;
    DWORD dwSourceMipLevel,dwDest;
    RECTL rDest;
    DWORD dwDestMipLevel,Flags;
} D3DNTHAL_DP2BLT;
typedef struct {
    DWORD dwSurface;
    RECTL rRect;
    DWORD Color;
} D3DNTHAL_DP2COLORFILL;
typedef D3DNTHAL_DP2BLT D3DNTHAL_DP2SURFACEBLT;
typedef struct {
    DWORD dwDDDestSurface,dwDDSrcSurface;
    POINT pDest;
    RECTL rSrc;
    DWORD dwFlags;
} D3DNTHAL_DP2TEXBLT;
typedef struct { DWORD dwHandle; } D3DNTHAL_DP2VERTEXSHADER;
typedef struct { DWORD dwHandle,dwNumVertexElements; } D3DNTHAL_DP2CREATEVERTEXSHADERDECL;
typedef struct { DWORD dwStream,dwDivider; } D3DNTHAL_DP2SETSTREAMSOURCEFREQ;
typedef struct { DWORD dwHandle; } D3DNTHAL_DP2PIXELSHADER;
typedef struct { DWORD dwHandle,dwCodeSize; } D3DNTHAL_DP2CREATEPIXELSHADER;
typedef struct { DWORD dwRegister,dwCount; } D3DNTHAL_DP2SETPIXELSHADERCONST;
typedef struct { DWORD dwHandle,dwSize; } D3DNTHAL_DP2CREATEVERTEXSHADERFUNC;
typedef struct { DWORD dwRegister,dwCount; } D3DNTHAL_DP2SETVERTEXSHADERCONST;

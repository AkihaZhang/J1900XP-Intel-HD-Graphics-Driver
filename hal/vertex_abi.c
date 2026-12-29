/* Public DX9 vertex declaration layout, independently from the kernel DDI. */
#include <windef.h>
#include <d3d9types.h>
#include <stddef.h>
_Static_assert(sizeof(D3DVERTEXELEMENT9)==8 && offsetof(D3DVERTEXELEMENT9,Stream)==0 &&
    offsetof(D3DVERTEXELEMENT9,Offset)==2 && offsetof(D3DVERTEXELEMENT9,Type)==4 &&
    offsetof(D3DVERTEXELEMENT9,Method)==5 && offsetof(D3DVERTEXELEMENT9,Usage)==6 &&
    offsetof(D3DVERTEXELEMENT9,UsageIndex)==7,"declaration element");
_Static_assert(D3DDECLTYPE_FLOAT2==1 && D3DDECLTYPE_FLOAT3==2 && D3DDECLTYPE_FLOAT4==3 &&
    D3DDECLTYPE_D3DCOLOR==4 && D3DDECLTYPE_UNUSED==17 && D3DDECLMETHOD_DEFAULT==0,
    "element type");
_Static_assert(D3DDECLUSAGE_POSITION==0 && D3DDECLUSAGE_POSITIONT==9 &&
    D3DDECLUSAGE_TEXCOORD==5 && D3DDECLUSAGE_COLOR==10,"element usage");
_Static_assert(D3DPS_VERSION(2,0)==0xffff0200u && D3DSIO_DCL==31 && D3DSIO_TEX==66 &&
    D3DSIO_COMMENT==0xfffe && D3DSIO_END==0xffff, "pixel tokens");
_Static_assert(D3DSIO_MOV==1 && D3DSIO_ADD==2 && D3DSIO_SUB==3 && D3DSIO_MUL==5 &&
    D3DSPDM_SATURATE==0x00100000 && D3DSP_WRITEMASK_ALL==0x000f0000 &&
    D3DSP_NOSWIZZLE==0xe40000, "pixel arithmetic");
_Static_assert(D3DSPR_TEMP==0 && D3DSPR_INPUT==1 && D3DSPR_TEXTURE==3 &&
    D3DSPR_COLOROUT==8 && D3DSPR_SAMPLER==10, "pixel registers");
_Static_assert(D3DSIO_DEF==81 && D3DSPR_CONST==2, "pixel constant tokens");
_Static_assert(D3DVS_VERSION(2,0)==0xfffe0200u && D3DSIO_DP4==9 && D3DSIO_M4x4==20 &&
    D3DSPR_RASTOUT==4 && D3DSPR_ATTROUT==5 && D3DSPR_TEXCRDOUT==6, "vertex shader tokens");
_Static_assert(D3DQUERYTYPE_EVENT==8 && D3DISSUE_END==1 && D3DISSUE_BEGIN==2, "event query");

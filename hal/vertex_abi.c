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

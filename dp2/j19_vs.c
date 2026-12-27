#include "j19_vs.h"
typedef unsigned U;
typedef unsigned char B;
static U token(const B *p)
{
    return p[0]|((U)p[1]<<8)|((U)p[2]<<16)|((U)p[3]<<24);
}
/* vs_2_0: v0 position, v1 color and optional v2 texcoord. Each component
 * of oPos is written exactly once. Use either a MOV or four dot products.
 * A D3DSIO_M4x4 instruction names four consecutive constant registers. */
int j19_vs_compile(const B *code,U bytes,j19_vs *out)
{
    if (!code || !out || bytes<8 || bytes>4096 || (bytes&3) || token(code)!=0xfffe0200u)
        return 0;
    U inputs=0,pos=0,color=0,uv=0;
    j19_vs v={0};
    for (U at=4;at<bytes;) {
        U tag=token(code+at);
        at+=4;
        if (tag==0xffff) {
            if (at!=bytes || pos!=15 || !color || inputs!=(uv?7u:3u)) return 0;
            v.mode|=uv?J19_VS_TEX:0;
            *out=v;
            return 1;
        }
        if ((tag&0x8000ffffu)==0xfffe) {
            U n=(tag>>16)*4;
            if (n>bytes-at) return 0;
            at+=n;
            continue;
        }
        if (tag!=0x0200001f && tag!=0x02000001 &&
            tag!=0x03000009 && tag!=0x03000014) return 0;
        U n=(tag>>24)*4;
        if (n>bytes-at) return 0;
        U d=token(code+at),a=token(code+at+4),b=n==12?token(code+at+8):0;
        at+=n;
        if (tag==0x0200001f) {
            U bit=0;
            if (pos || color || uv) return 0;
            if (d==0x80000000 && a==0x900f0000) bit=1;
            if (d==0x8000000a && a==0x900f0001) bit=2;
            if (d==0x80000005 && a==0x900f0002) bit=4;
            if (!bit || (inputs&bit)) return 0;
            inputs|=bit;
        } else if (tag==0x02000001) {
            if (!color && d==0xd00f0000 && a==0x90e40001) color=1;
            else if (!uv && (d==0xe00f0000 || d==0xe0030000) && a==0x90e40002) uv=1;
            else if (!pos && d==0xc00f0000 && a==0x90e40000) {
                pos=15;
                v.mode=J19_VS_MOV;
            } else return 0;
        } else {
            if (a!=0x90e40000 || (b&~255u)!=0xa0e40000) return 0;
            U k=b&255;
            if (tag==0x03000014) {
                if (pos || d!=0xc00f0000 || k>J19_VS_CONSTANTS-4) return 0;
                for (U j=0;j<4;j++) v.reg[j]=(B)(k+j);
                pos=15;
            } else {
                if ((d&~0x000f0000u)!=0xc0000000) return 0;
                U bit=(d>>16)&15;
                if (!bit || (bit&(bit-1)) || (pos&bit)) return 0;
                v.reg[bit==1?0:bit==2?1:bit==4?2:3]=(B)k;
                pos|=bit;
            }
            v.mode=J19_VS_DP4;
        }
    }
    return 0;
}

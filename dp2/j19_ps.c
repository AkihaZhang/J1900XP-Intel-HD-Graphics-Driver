/* Small ps_2_0 subset. Byte-aligned little-endian reads, no CRT or FP. */
#include "j19_ps.h"
typedef unsigned U;
typedef unsigned char B;
static U token(const B *p)
{
    return p[0]|((U)p[1]<<8)|((U)p[2]<<16)|((U)p[3]<<24);
}
static U source(U t)
{
    /* Decode only the selector and optional negate bit separately.
     * Other modifiers, relative indexing and reserved bits stay invalid. */
    t=(t&~0x01ff0000u)|(J19_XYZW<<16);
    if (t>=0xa0e40000 && t<0xa0e40000+J19_PS_CONSTANTS) return J19_PS_C0+(t-0xa0e40000);
    if (t==0x90e40000) return J19_PS_V0;
    if ((t&~15u)==0x80e40000 && (t&15)<12) return t&15;
    return 255;
}
int j19_ps_compile(const B *code,U bytes,j19_ps *out)
{
    if (!code || !out || bytes<8 || bytes>4096 || (bytes&3) || token(code)!=0xffff0200u)
        return 0;
    j19_ps ps;
    B *dst=(B *)&ps;
    for (U i=0;i<sizeof ps;i++) dst[i]=0;
    U coords=0,sampler=0;
    for (U at=4;at<bytes;) {
        U tag=token(code+at);
        at+=4;
        if (tag==0xffff) {
            if (at!=bytes || !j19_ps_valid(&ps)) return 0;
            for (U i=0;i<sizeof ps;i++) ((B *)out)[i]=dst[i];
            return 1;
        }
        if ((tag&0x8000ffffu)==0xfffe) {
            U size=(tag>>16)*4;
            if (size>bytes-at) return 0;
            at+=size;
            continue;
        }
        if (tag==0x05000051) { /* def c#, x,y,z,w */
            if (bytes-at<20 || ps.count || ps.sample || ps.defined) return 0;
            U target=token(code+at);
            if (target<0xa00f0000 || target>=0xa00f0000+J19_PS_CONSTANTS) return 0;
            ps.defined=(B)(target-0xa00f0000+1);
            for (U k=0;k<4;k++) ps.literal[k]=token(code+at+4+4*k);
            at+=20;
            continue;
        }
        /* Only exact instruction tokens, including length and controls.
         * DCL/MOV have two parameters, MAD/LRP four, others three. */
        if (tag!=0x0200001f && tag!=0x02000001 && tag!=0x03000002 &&
            tag!=0x03000003 && tag!=0x03000005 && tag!=0x03000008 &&
            tag!=0x03000009 && tag!=0x03000042 && tag!=0x04000004 && tag!=0x04000012) return 0;
        U size=(tag>>24)*4;
        if (size>bytes-at) return 0;
        U d=token(code+at),a=token(code+at+4),b=size>=12?token(code+at+8):0;
        U c=size==16?token(code+at+12):0;
        at+=size;
        if (tag==0x0200001f) {
            if (ps.count || ps.sample) return 0;
            if (d==0x80000000 && a==0x900f0000 && !ps.diffuse) ps.diffuse=1;
            else if (d==0x80000000 && (a==0xb0030000 || a==0xb00f0000) && !coords) coords=1;
            else if (d==0x90000000 && a==0xa00f0800 && !sampler) sampler=1;
            else return 0;
            continue;
        }
        if (tag==0x03000042) { /* texld r0, t0, s0 */
            if (!coords || !sampler || ps.count || ps.sample ||
                d!=0x800f0000 || a!=0xb0e40000 || b!=0xa0e40800) return 0;
            ps.sample=1;
            continue;
        }
        if (ps.count==J19_PS_ALUS) return 0;
        j19_ps_alu *inst=ps.alu+ps.count++;
        inst->op=(B)tag;
        inst->write=(B)((d>>16)&15);
        if (d==0x800f0800) inst->dst=J19_PS_OC0;
        else {
            if ((d&~0x001f000fu)!=0x80000000 || (d&15)>=12) return 0;
            inst->dst=(B)(d&15);
            if (d&0x00100000) inst->op|=J19_PS_SAT;
        }
        inst->lhs=(B)(a>>16);
        inst->rhs=(B)(b>>16);
        inst->third=(B)(c>>16);
        inst->neg=(B)(((a>>24)&1)|((b>>23)&2)|((c>>22)&4));
        inst->c=size==16?(B)source(c):0;
        inst->a=(B)source(a);
        inst->b=(inst->op&127)==J19_PS_MOV?0:(B)source(b);
    }
    return 0;
}

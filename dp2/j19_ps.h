#pragma once
/* Bounded IR shared by the XP DP2 decoder and the Gen7 pixel encoder.
 * Temporary indices 0..11, diffuse input V0, write-only output OC0.
 * No raw token, native opcode, address, or application pointer survives. */
enum {
    J19_PS_MOV=1, J19_PS_ADD=2, J19_PS_SUB=3, J19_PS_MUL=5, J19_PS_SAT=128,
    J19_PS_V0=12, J19_PS_OC0=13, J19_PS_C0=16, J19_PS_CONSTANTS=32, J19_PS_ALUS=5, J19_PS_LIMIT=8
};
enum { J19_XYZW=0xe4 };
typedef struct {
    unsigned char op,dst,a,b;
    unsigned char lhs,rhs,neg; /* checked selectors, negate bits 0 and 1 */
} j19_ps_alu;
typedef struct {
    unsigned char count,sample,diffuse,defined; /* DEF index + 1, zero for none */
    unsigned literal[4];
    j19_ps_alu alu[J19_PS_ALUS]; /* full vector writes */
} j19_ps;
typedef struct { unsigned handle; j19_ps program; } j19_shader;

static inline int j19_ps_finite(const unsigned *v)
{
    for (unsigned i=0;i<4;i++) if ((v[i]&0x7f800000u)==0x7f800000u) return 0;
    return 1;
}
/* Only call on checked operands. Pack the referenced uniforms by index. */
static inline unsigned j19_ps_mask(const j19_ps *p)
{
    unsigned mask=0;
    for (unsigned i=0;i<p->count;i++) {
        const j19_ps_alu *op=p->alu+i;
        if (op->a>=J19_PS_C0) mask|=1u<<(op->a-J19_PS_C0);
        if (op->b>=J19_PS_C0) mask|=1u<<(op->b-J19_PS_C0);
    }
    return mask;
}
static inline int j19_ps_readable(unsigned index,unsigned live)
{
    if (index<=J19_PS_V0) return !!(live&(1u<<index));
    return index>=J19_PS_C0 && index<J19_PS_C0+J19_PS_CONSTANTS;
}
static inline int j19_ps_selector(unsigned s)
{
    /* Shader Model 2.0 allows identity, four replicates, YZXW,
     * ZXYW and WZYX. Arbitrary permutations require 2.x or later. */
    return s==J19_XYZW || s==0 || s==0x55 || s==0xaa || s==0xff ||
           s==0xc9 || s==0xd2 || s==0x1b;
}
/* Check again at emission, independently of handle lookup. Every register
 * must be defined before use. The texture prologue loads r0, if present. */
static inline int j19_ps_valid(const j19_ps *p)
{
    if (!p->count || p->count>J19_PS_ALUS || p->sample>1 || p->diffuse>1 ||
        p->defined>J19_PS_CONSTANTS || (p->defined && !j19_ps_finite(p->literal))) return 0;
    unsigned live=p->sample|((unsigned)p->diffuse<<J19_PS_V0);
    for (unsigned i=0;i<p->count;i++) {
        const j19_ps_alu *a=p->alu+i;
        unsigned op=a->op&127;
        if (op!=J19_PS_MOV && op!=J19_PS_ADD && op!=J19_PS_SUB && op!=J19_PS_MUL)
            return 0;
        if (!j19_ps_readable(a->a,live) || !j19_ps_selector(a->lhs) || a->neg>3) return 0;
        if (op==J19_PS_MOV) {
            if (a->b || a->rhs || a->neg>1) return 0;
        } else if (!j19_ps_readable(a->b,live) || !j19_ps_selector(a->rhs) ||
                   (a->a>=J19_PS_C0 && a->b>=J19_PS_C0 && a->a!=a->b)) return 0;
        if (i+1==p->count) {
            if (a->dst!=J19_PS_OC0 || a->op!=J19_PS_MOV || a->lhs!=J19_XYZW || a->neg) return 0;
        } else {
            if (a->dst>=J19_PS_V0) return 0;
            live|=1u<<a->dst;
        }
    }
    unsigned slots=p->count;
    for (unsigned mask=j19_ps_mask(p);mask;mask&=mask-1) ++slots;
    return slots<=J19_PS_ALUS;
}
int j19_ps_compile(const unsigned char *,unsigned,j19_ps *);

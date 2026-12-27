#pragma once
/* Bounded IR shared by the XP DP2 decoder and the Gen7 pixel encoder.
 * Temporary indices 0..11, diffuse input V0, write-only output OC0.
 * No raw token, native opcode, address, or application pointer survives. */
enum {
    J19_PS_MOV=1, J19_PS_ADD=2, J19_PS_SUB=3, J19_PS_MAD=4, J19_PS_MUL=5,
    J19_PS_DP3=8, J19_PS_DP4=9, J19_PS_LRP=18, J19_PS_SAT=128,
    J19_PS_V0=12, J19_PS_OC0=13, J19_PS_C0=16, J19_PS_CONSTANTS=32, J19_PS_ALUS=9, J19_PS_LIMIT=8,
    J19_PS_UNIFORMS=4, J19_PS_EU_BUDGET=36
};
enum { J19_XYZW=0xe4 };
typedef struct {
    unsigned char op,dst,a,b;
    unsigned char lhs,rhs,neg,write; /* selectors, negate bits 0..2, XYZW mask */
    unsigned char c,third; /* only MAD and LRP have a third source */
} j19_ps_alu;
typedef struct {
    unsigned char count,sample,diffuse,defined; /* DEF index + 1, zero for none */
    unsigned literal[4];
    j19_ps_alu alu[J19_PS_ALUS];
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
        if (op->c>=J19_PS_C0) mask|=1u<<(op->c-J19_PS_C0);
    }
    return mask;
}
static inline int j19_ps_readable(unsigned index,const unsigned *live,unsigned sw,unsigned write)
{
    if (index>=J19_PS_C0) return index<J19_PS_C0+J19_PS_CONSTANTS;
    if (index>J19_PS_V0) return 0;
    for (unsigned c=0;c<4;c++) if ((write&(1u<<c)) &&
        !(live[(sw>>(2*c))&3]&(1u<<index))) return 0;
    return 1;
}
static inline int j19_ps_selector(unsigned s)
{
    /* Shader Model 2.0 allows identity, four replicates, YZXW,
     * ZXYW and WZYX. Arbitrary permutations require 2.x or later. */
    return s==J19_XYZW || s==0 || s==0x55 || s==0xaa || s==0xff ||
           s==0xc9 || s==0xd2 || s==0x1b;
}
static inline unsigned j19_ps_dot(unsigned op)
{
    return op==J19_PS_DP3?3:op==J19_PS_DP4?4:0;
}
/* Check again at emission, independently of handle lookup. Every source component
 * must be defined before use. The texture prologue loads r0, if present. */
static inline unsigned j19_ps_size(const j19_ps *p)
{
    if (!p->count || p->count>J19_PS_ALUS || p->sample>1 || p->diffuse>1 ||
        p->defined>J19_PS_CONSTANTS || (p->defined && !j19_ps_finite(p->literal))) return 0;
    unsigned instructions=0;
    unsigned initial=p->sample|((unsigned)p->diffuse<<J19_PS_V0);
    unsigned live[4]={initial,initial,initial,initial};
    for (unsigned i=0;i<p->count;i++) {
        const j19_ps_alu *a=p->alu+i;
        unsigned op=a->op&127;
        unsigned n=j19_ps_dot(op),triple=op==J19_PS_MAD || op==J19_PS_LRP;
        if (!n && !triple && op!=J19_PS_MOV && op!=J19_PS_ADD && op!=J19_PS_SUB && op!=J19_PS_MUL)
            return 0;
        /* Dot results are scalar. Even a single destination component
         * consumes three or four source components, after swizzling. */
        unsigned read=n?(1u<<n)-1:a->write;
        if (n) instructions+=2*n-1; /* n products, n-1 additions */
        unsigned cost=op==J19_PS_LRP?3:op==J19_PS_MAD?2:1;
        for (unsigned m=a->write;m;m&=m-1) instructions+=cost;
        if (!a->write || a->write>15 || !j19_ps_selector(a->lhs) || a->neg>7 ||
            !j19_ps_readable(a->a,live,a->lhs,read)) return 0;
        if (op==J19_PS_MOV) {
            if (a->b || a->rhs || a->neg>1) return 0;
        } else if (!j19_ps_readable(a->b,live,a->rhs,read) || !j19_ps_selector(a->rhs) ||
                   (a->a>=J19_PS_C0 && a->b>=J19_PS_C0 && a->a!=a->b)) return 0;
        if (triple) {
            if (!j19_ps_selector(a->third) || !j19_ps_readable(a->c,live,a->third,read))
                return 0;
            /* ps_2_0 can read one distinct constant at most twice per
             * operation. Three distinct r# operands are legal. */
            if (a->c>=J19_PS_C0 && ((a->a>=J19_PS_C0 && a->a!=a->c) ||
                (a->b>=J19_PS_C0 && a->b!=a->c) ||
                (a->a>=J19_PS_C0 && a->b>=J19_PS_C0))) return 0;
        } else if (a->c || a->third || a->neg>3) return 0;
        if (i+1==p->count) {
            if (a->dst!=J19_PS_OC0 || a->op!=J19_PS_MOV || a->lhs!=J19_XYZW ||
                a->write!=15 || a->neg) return 0;
        } else {
            if (a->dst>=J19_PS_V0) return 0;
            for (unsigned c=0;c<4;c++) if (a->write&(1u<<c)) live[c]|=1u<<a->dst;
        }
    }
    unsigned constants=0;
    for (unsigned mask=j19_ps_mask(p);mask;mask&=mask-1) ++constants;
    instructions+=4*constants;
    if (constants>J19_PS_UNIFORMS || p->count+constants>J19_PS_ALUS ||
        instructions>J19_PS_EU_BUDGET) return 0;
    /* Exact bytes including PLN, optional sample prologue and RT EOT. */
    return (instructions+(p->sample?7:4)+1)*16;
}
static inline int j19_ps_valid(const j19_ps *p)
{
    return j19_ps_size(p)!=0;
}
int j19_ps_compile(const unsigned char *,unsigned,j19_ps *);

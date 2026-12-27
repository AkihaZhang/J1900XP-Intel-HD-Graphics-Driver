#pragma once
/* Bounded IR shared by the XP DP2 decoder and the Gen7 pixel encoder.
 * Temporary indices 0..11, diffuse input V0, write-only output OC0.
 * No raw token, native opcode, address, or application pointer survives. */
enum {
    J19_PS_MOV=1, J19_PS_ADD=2, J19_PS_SUB=3, J19_PS_MUL=5, J19_PS_SAT=128,
    J19_PS_V0=12, J19_PS_OC0=13, J19_PS_ALUS=5, J19_PS_LIMIT=8
};
typedef struct { unsigned char op,dst,a,b; } j19_ps_alu;
typedef struct {
    unsigned char count,sample,diffuse,reserved;
    j19_ps_alu alu[J19_PS_ALUS]; /* full vector, identity swizzle */
} j19_ps;
typedef struct { unsigned handle; j19_ps program; } j19_shader;

/* Check again at emission, independently of handle lookup. Every register
 * must be defined before use. The texture prologue loads r0, if present. */
static inline int j19_ps_valid(const j19_ps *p)
{
    if (!p->count || p->count>J19_PS_ALUS || p->sample>1 ||
        p->diffuse>1 || p->reserved) return 0;
    unsigned live=p->sample|((unsigned)p->diffuse<<J19_PS_V0);
    for (unsigned i=0;i<p->count;i++) {
        const j19_ps_alu *a=p->alu+i;
        unsigned op=a->op&127;
        if (op!=J19_PS_MOV && op!=J19_PS_ADD && op!=J19_PS_SUB && op!=J19_PS_MUL)
            return 0;
        if (a->a>J19_PS_V0 || !(live&(1u<<a->a))) return 0;
        if (op==J19_PS_MOV) {
            if (a->b) return 0;
        } else if (a->b>J19_PS_V0 || !(live&(1u<<a->b))) return 0;
        if (i+1==p->count)
            return a->dst==J19_PS_OC0 && a->op==J19_PS_MOV;
        if (a->dst>=J19_PS_V0) return 0;
        live|=1u<<a->dst;
    }
    return 0;
}
int j19_ps_compile(const unsigned char *,unsigned,j19_ps *);

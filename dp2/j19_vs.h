#pragma once
/* Direct3D 9 function objects. Only the input/output contract and constant
 * indices survive parsing. No token or pointer is used by the EU encoder. */
enum { J19_VS_MOV=1, J19_VS_DP4=2, J19_VS_TEX=4,
       J19_VS_LIMIT=8, J19_VS_CONSTANTS=256 };
typedef struct { unsigned mode; unsigned char reg[4]; } j19_vs;
typedef struct { unsigned handle; j19_vs program; } j19_vertex_function;
static inline int j19_vs_valid(unsigned mode)
{
    return (mode&~J19_VS_TEX)==J19_VS_MOV || (mode&~J19_VS_TEX)==J19_VS_DP4;
}
int j19_vs_compile(const unsigned char *,unsigned,j19_vs *);

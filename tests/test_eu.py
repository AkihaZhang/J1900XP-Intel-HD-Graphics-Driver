"""Small independent golden-vector check for just our two VLV EU programs.
Reads actual encoded 128-bit instructions, not an interpreter for arbitrary
shaders. Python arithmetic on exact dyadic examples is no hardware oracle.
"""
from pathlib import Path
import hashlib
import struct

def run_vs(program, columns, vertices):
    # Payload g0, then six constants, then a pair of interleaved float4s.
    g={0:(13,14,0,0,0,0,0,0)}
    assert len(columns)==48 and len(vertices)==2
    for i in range(6): g[i+1]=columns[8*i:8*i+8]
    for i in range(2): g[7+i]=vertices[0][i]+vertices[1][i]
    for pc,(op,fmt,a,b) in enumerate(struct.iter_unpack('<4I',program)):
        dst=(fmt>>21)&127
        if op==0x06600131:
            assert pc==16 and fmt==0x200f0fbc and a==0x006e0f04 and b==0x8a08c000
            assert g[120]==g[0] and g[121]==g[124]==(0,)*8
            return g[122],g[123]
        if op in (0x00600101,0x00600301):
            assert not b and fmt>>16&15==15
            if fmt&0xffff==0x61:
                assert not a
                g[dst]=(0,)*8
            else:
                assert (fmt&0xffff) in (0x21,0x3bd)
                assert a&~0xfe0==0x006e0004
                g[dst]=g[(a>>5)&127]
            continue
        assert op==0x00600154 and fmt&0xffff==0x77bd
        assert a&~0xfe0==0x006e0004 and b&~0xff0==0x000e0004
        mask=(fmt>>16)&15
        assert mask in (1,2,4,8)
        reg=list(g.get(dst,[None]*8))
        vec=g[(a>>5)&127]
        start=(b&16)>>2
        coeff=g[(b>>5)&127][start:start+4]
        for i in (0,4):
            reg[i+mask.bit_length()-1]=sum(x*y for x,y in zip(vec[i:i+4],coeff))
        g[dst]=tuple(reg)
    raise AssertionError('missing URB output')

def run_ps(program, gradients, u, v):
    # One SIMD8 dispatch. Evaluate a0 + da1*u + da2*v independently
    # for each output register, then check the actual render message.
    g={2:u,3:v,4:gradients[:8],5:gradients[8:]}
    for pc,(op,fmt,a,b) in enumerate(struct.iter_unpack('<4I',program)):
        if op==0x05600032:
            assert pc==4 and (fmt,a,b)==(0x20000fa8,0x008d0f80,0x88031400)
            return list(zip(*(g[i] for i in range(124,128))))
        assert op==0x0060005a and fmt&0xf01fffff==0x200077bd
        assert a&~0xff0==0 and b==0x008d0040
        start=(a&16)>>2
        x,y,_,base=g[(a>>5)&127][start:start+4]
        g[(fmt>>21)&127]=[base+x*i+y*j for i,j in zip(g[2],g[3])]
    raise AssertionError('missing RT write')

def kernels(page):
    return page[0x300:0x410],page[0x440:0x490]

def inputs(page):
    vertices=[]
    for x,y,z,r,g,b,a in struct.iter_unpack('<fff4B',page[0x600:0x630]):
        vertices.append(((x,y,z,1.),tuple(c/255 for c in (r,g,b,a))))
    return struct.unpack_from('<48f',page,0x200),vertices

def main():
    root=Path(__file__).resolve().parents[1]
    data=(root/'build/pipe.fixture').read_bytes()
    assert len(data)==4096+90*4+4
    page=data[:4096]
    vs,ps=kernels(page)
    code=root/'gen7pipe/eu'
    for path in code.glob('*.asm'):
        assert path.name+' sha256 '+hashlib.sha256(path.read_bytes()).hexdigest() in \
               (code/'programs.h').read_text('ascii')
    coeff,vertices=inputs(page)
    for pair in ((0,1),(2,2),(2,0)):
        chosen=[vertices[i] for i in pair]
        pos,rgba=run_vs(vs,coeff,chosen)
        for i,((x,y,z,w),color) in enumerate(chosen):
            assert pos[i*4:i*4+4]==(x+.25, y+(x+.25)*.5, z, w+z)
            assert rgba[i*4:i*4+4]==color
    # Vertex RGB primaries give the three barycentric weights directly.
    grad=(-1.,-1.,0.,1., 1.,0.,0.,0., 0.,1.,0.,0., 0.,0.,0.,1.)
    u=(0.,1.,0.,.25,.5,.125,.25,.375)
    v=(0.,0.,1.,.5,.5,.25,.25,.125)
    assert run_ps(ps,grad,u,v)==[(1.-x-y,x,y,1.) for x,y in zip(u,v)]
    print('PASS: VLV EU payload model, two VS lanes, W/V/P, RGBA gradient, SIMD8 RT (no GPU)')

if __name__=='__main__': main()

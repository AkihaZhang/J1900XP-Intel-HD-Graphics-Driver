"""Small independent golden-vector check for just our fixed-function VLV EU programs.
Reads actual encoded 128-bit instructions, not an interpreter for arbitrary
shaders. Python arithmetic on exact dyadic examples is no hardware oracle.
"""
from pathlib import Path
import hashlib
import struct
import math

def run_vs(program, columns, vertices):
    # Payload g0, optional six WVP constants, then paired float4s.
    g={0:(13,14,0,0,0,0,0,0)}
    assert len(columns) in (0,16,48) and len(vertices)==2
    n=len(columns)//8
    for i in range(n): g[i+1]=columns[8*i:8*i+8]
    attrs=len(vertices[0])
    assert attrs==len(vertices[1]) and attrs in (2,3)
    for i in range(attrs): g[1+n+i]=vertices[0][i]+vertices[1][i]
    for pc,(op,fmt,a,b) in enumerate(struct.iter_unpack('<4I',program)):
        dst=(fmt>>21)&127
        if op==0x06600131:
            assert pc=={0:5,2:8,6:16}[n] and fmt==0x200f0fbc and a==0x006e0f04 and b==0x8a08c000
            if not n: assert g[122]==vertices[0][0]+vertices[1][0]
            assert g[120]==g[0] and g[121]==(0,)*8
            if attrs==3:
                assert g[124]==vertices[0][2]+vertices[1][2]
                return g[122],g[123],g[124]
            assert g[124]==(0,)*8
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

def run_ps(program, gradients, u, v, sampler=None, arithmetic=None):
    # One SIMD8 dispatch. Evaluate a0 + da1*u + da2*v independently
    # for each output register, then check the actual render message.
    g={2:u,3:v,4:gradients[:8],5:gradients[8:16]}
    if sampler:
        assert len(gradients)==24
        g[6]=gradients[16:]
    for pc,(op,fmt,a,b) in enumerate(struct.iter_unpack('<4I',program)):
        if op==0x05600032:
            assert pc==(11 if sampler else 4) and (fmt,a,b)==(0x20000fa8,0x008d0f80,0x88031400)
            return list(zip(*(g[i] for i in range(124,128))))
        if op==0x02600031:
            assert pc==2 and sampler and (fmt,a,b)==(0x22000c29,0x008d0140,0x04420001)
            texels=[sampler(s,t) for s,t in zip(g[10],g[11])]
            for i,row in enumerate(zip(*texels)): g[16+i]=row
            continue
        if pc==7 and sampler and arithmetic:
            # Only the arithmetic region is variable. The sampler request
            # and barycentric data above are decoded from the real program.
            assert program[-16:]==bytes.fromhex('32006005a80f0020800f8d0000140388')
            colors=list(zip(*(g[i] for i in range(12,16))))
            texels=list(zip(*(g[i] for i in range(16,20))))
            return arithmetic(program,texels,colors,True)
        if 7<=pc<=10 and sampler:
            channel=pc-7
            dst=124+channel
            assert (fmt>>21)&127==dst
            assert (a&~0xfe0)==0x008d0000 and (a>>5)&127 in (12+channel,16+channel)
            lhs=g[(a>>5)&127]
            if op==0x00600001:
                assert fmt&0xf01fffff==0x200003bd and not b
                g[dst]=lhs
                continue
            assert op in (0x80600040,0x80600041) and fmt&0xf01fffff==0x200077bd
            assert b&~0x4fe0==0x008d0000 and (b>>5)&127 in (12+channel,16+channel)
            rhs=g[(b>>5)&127]
            if b&0x4000:
                assert op==0x80600040
                rhs=[-x for x in rhs]
            g[dst]=[min(1.,max(0.,x*y if op==0x80600041 else x+y)) for x,y in zip(lhs,rhs)]
            continue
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

def texture_sampler(page, memory, minifying):
    """Reference math for one 2D level. The test chooses min/mag explicitly,
    independently of the hardware derivative and LOD calculation."""
    surface,=struct.unpack_from('<I',page,0x84)
    assert surface==0x700
    fmt,addr,size,row=struct.unpack_from('<4I',page,surface)
    width,height,pitch=(size&0x3fff)+1, (size>>16)+1, row+1
    assert fmt>>29==1 and len(memory)>=pitch*((height+1)&~1)+64
    fmt=(fmt>>18)&511
    assert fmt in (192,233,256) and addr
    control,_,_,modes=struct.unpack_from('<4I',page,0x740)
    linear=(control>>(14 if minifying else 17))&7
    assert linear in (0,1)
    def index(i,n,mode):
        if mode==0: return i%n
        if mode==1: return min(i%(2*n),2*n-1-i%(2*n))
        assert mode==2
        return min(n-1,max(0,i))
    def fetch(x,y):
        x,y=index(x,width,(modes>>6)&7),index(y,height,(modes>>3)&7)
        if fmt==256:
            v,=struct.unpack_from('<H',memory,y*pitch+x*2)
            return ((v>>11)/31,((v>>5)&63)/63,(v&31)/31,1.)
        b,g,r,a=struct.unpack_from('<4B',memory,y*pitch+x*4)
        return (r/255,g/255,b/255,a/255 if fmt==192 else 1.)
    def sample(u,v):
        s,t=u*width-linear*.5,v*height-linear*.5
        x,y=math.floor(s),math.floor(t)
        if not linear: return fetch(x,y)
        out=[0.]*4
        for j,dy in enumerate((1-(t-y),t-y)):
            for i,dx in enumerate((1-(s-x),s-x)):
                for c,v in enumerate(fetch(x+i,y+j)): out[c]+=dx*dy*v
        return tuple(out)
    return sample

def run_texture(page):
    vs=page[0x300:0x410]
    ps=page[0x440:0x500]
    vertices=[((x,y,z,1.),(r/255,g/255,b/255,a/255),(s,t,0.,1.))
              for x,y,z,r,g,b,a,s,t in struct.iter_unpack('<fff4Bff',page[0x600:0x648])]
    columns=struct.unpack_from('<48f',page,0x200)
    for k in (0,1):
        out=run_vs(vs,columns,vertices[k:k+2])
        assert all(result==vertices[k][i]+vertices[k+1][i] for i,result in enumerate(out))
    # Texture is 15x63 with a one-pixel pitch gap. Give padding a distinct
    # value so addressing errors cannot silently pass as black.
    mem=bytearray(b'\xa5'*8192)
    for y in range(63):
        for x in range(15): struct.pack_into('<BBBB',mem,64*y+4*x,x+y,y,x,128)
    gradients=(0.,0.,0.,.5, 0.,0.,0.,1., 0.,0.,0.,.25, 0.,0.,0.,.5,
               1.,0.,0.,0., 0.,1.,0.,0.)
    u=(-.25,0.,.125,.5,.75,1.,1.25,1.5)
    v=(-.25,0.,.125,.5,.75,1.,1.25,1.5)
    for mini in (False,True):
        results=run_ps(ps,gradients,u,v,texture_sampler(page,mem,mini))
        for s,t,rgba in zip(u,v,results):
            # Closed form for clamped X, mirrored Y on the affine texture.
            x=max(0,min(14,s*15-.5 if mini else math.floor(s*15)))
            t=1-abs(t%2-1)
            y=max(0,min(62,t*63-.5 if mini else math.floor(t*63)))
            expected=(x/510,y/255,(x+y)/1020,64/255)
            assert max(abs(a-b) for a,b in zip(rgba,expected))<1e-12, (rgba,expected)

def main():
    root=Path(__file__).resolve().parents[1]
    data=(root/'build/pipe.fixture').read_bytes()
    assert len(data)==4096+92*4+8+12
    assert struct.unpack_from('<3I',data,len(data)-12)==(0xe0040000,0,0)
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
    run_texture((root/'build/texture.fixture').read_bytes()[:4096])
    print('PASS: VLV EU model, UV payload, 16 texture samples, mirror/clamp, point/linear and RGBA modulation')
    print('PASS: VLV EU payload model, two VS lanes, W/V/P, RGBA gradient, SIMD8 RT (no GPU)')

if __name__=='__main__': main()

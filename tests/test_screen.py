"""Transformed vertices through the real x86 DP2 callbacks, with modeled memory.
The barycentric inputs below are analytic examples, not hardware samples.
"""
import unittest
from struct import pack, unpack_from
from test_buffers import Buffers, VB, IB
from test_d3dhal import STATES, TRI, VERTS, TEX, op, state, tss, CLEAR
from test_hal import PARAM, UNSUPPORTED, BUSY
from test_eu import run_vs, run_ps, texture_sampler

# A half-pixel-aligned screen triangle, deliberately varying RHW. Ties at
# texture cell boundaries are avoided when checking perspective correction.
XYZRHW=((-0.5,-0.5,0.,1.),(63.5,-0.5,.5,4.),(-0.5,63.5,1.,.5))
UV=((0.,0.),(1.,0.),(0.,1.))
COLORS=(0x80ff0000,0xff00ff00,0x400000ff)
PRE=STATES+op(47,1,0x44)+op(50,1,0,20)
DRAW=op(59,1,4,0,1)

def data(tex=False):
    return b''.join(pack('<4fI',*p,0xffffffff if tex else c)+(pack('<ff',*uv) if tex else b'')
                    for p,c,uv in zip(XYZRHW,COLORS,UV))

def draw(d,c,cmd=PRE+DRAW,vb=None):
    if vb is None: vb=data()
    return d.draw(c,cmd,vb,flags=1,fvf=0x44,stride=20,count=len(vb)//20)

def check_screen(d,tex):
    page,w,_=d.plan(0)
    assert w[39]==0xc0008200 and w[42]==0x1000 and w[43]&0x800
    assert w[63]>>11&63==1  # perspective pixel barycentrics
    assert w[79:83]==(0x02000000,0x11110000,0x02c70010,0x11110000)
    if tex: assert w[83:85]==(0x02850014,0x11230000)
    assert w[-7:]==(0x7b000005,4,3,0,1,0,0)
    assert not any(page[0x200:0x300]) and not any(page[0x360:0x440])
    verts=[]
    for i,pos in enumerate(XYZRHW):
        p=0x600+i*(28 if tex else 20)
        assert unpack_from('<4f',page,p)==pos
        col=tuple(page[p+16:p+20])
        c=0xffffffff if tex else COLORS[i]
        assert col==tuple(c>>n&255 for n in (16,8,0,24))
        val=(pos,tuple(x/255 for x in col))
        if tex:
            assert unpack_from('<ff',page,p+20)==UV[i]
            val+=(UV[i]+(0.,1.),)
        verts.append(val)
    assert not any(page[p+(28 if tex else 20):0x700])
    for i,j in ((0,1),(2,0),(2,2)):
        actual=run_vs(page[0x300:0x360],(),[verts[i],verts[j]])
        assert actual==tuple(a+b for a,b in zip(verts[i],verts[j]))
    return page

class Screen(unittest.TestCase):
    def test_screen_then_xyz(self):
        d=Buffers()
        c=d.new()
        # Byte offset on the DP2 record must not be multiplied by the stride.
        assert draw(d,c,PRE+op(59,1,4,20,1),bytes(20)+data())==(0,0)
        page=check_screen(d,False)
        assert not d.step()
        # FVF transition must restore WVP and the clipping/viewport pipeline.
        assert d.draw(c,op(47,1,0x42)+TRI,VERTS)==(0,0)
        normal,w,_=d.plan(0)
        assert w[39]==0xd8000000 and w[42]==0x1002
        assert normal[0x300:0x360]!=page[0x300:0x360] and any(normal[0x200:0x2c0])
        assert not d.step()
        d.close()

    def test_texture_indexed(self):
        for size in (2,4):
            d=Buffers()
            c=d.new()
            assert not d.create(3,2,2,TEX,0xff000000) and not d.register(3,20)
            assert not d.allocate(1,84,VB) and not d.associate(1,17)
            assert not d.allocate(2,4*size,IB) and not d.associate(2,18)
            d.upload(1,data(True))
            d.upload(2,pack('<4H' if size==2 else '<4I',65535,1,2,3))
            # Record uses signed byte bias and a nonzero byte offset into IB.
            bind=(state((7,0),(22,1),(137,1))+tss((0,20))+op(47,1,0x144)+
                  op(80,1,0,17,0,28)+op(51,1,18,size))
            draw2=op(60,1,4,(-28)&0xffffffff,1,3,size,1)
            assert d.draw(c,bind+draw2,b'',fvf=0x144,stride=28,count=0)==(0,0)
            page=check_screen(d,True)
            assert d.lock(3)[0]==BUSY
            # Linear weights (0.5,0.25,0.25) turn into (4,8,1)/13.
            # The correct nearest sample is green; affine sampling gives red.
            memory=pack('<II',0xffff0000,0xff00ff00)+bytes(184)
            sample=texture_sampler(page,memory,False)
            grad=(0.,0.,0.,1.)*4+(1.,0.,0.,0., 0.,1.,0.,0.)
            w=[p[3]*b for p,b in zip(XYZRHW,(.5,.25,.25))]
            vals=run_ps(page[0x440:0x500],grad,[w[1]/sum(w)]*8,[w[2]/sum(w)]*8,sample)
            assert vals==[(0.,1.,0.,1.)]*8 and sample(.25,.25)==(1.,0.,0.,1.)
            assert not d.step()
            d.close()

    def test_atomic_rejection(self):
        d=Buffers()
        c=d.new()
        valid=data()
        before=PRE+CLEAR+DRAW
        for off,word in ((0,0xc5800001),(4,0x45800001),(4,0xff800000),(8,0x3f800001),
                         (8,0x80000001),(12,0),(12,0xbf800000),(12,0x377fffff),
                         (12,0x47800001),(12,0x7f800000),(12,0x7fc00001)):
            vb=valid+valid[:off]+pack('<I',word)+valid[off+4:]
            assert draw(d,c,before+op(59,1,4,60,1),vb)==(UNSUPPORTED,4+len(before))
            assert not any(d.summary())
        assert draw(d,c,DRAW)[0]==PARAM  # failed transactions did not bind stream
        vb=pack('<4fI',-4096.,4096.,-0.,2.**-16,0)+pack('<4fI',4096.,-4096.,1.,2.**16,0)+valid[40:]
        assert draw(d,c,PRE+DRAW,vb)==(0,0)
        assert not d.step()
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

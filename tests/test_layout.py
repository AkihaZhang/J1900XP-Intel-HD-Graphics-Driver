"""D3D9 omitted diffuse color, input stride vs the GPU vertex format."""
from struct import pack
import unittest
from test_decl import element, END, bind
from test_owner import Board, Indexed
from test_buffers import IB, VB
from test_d3dhal import op, tss, state, STATES, TEX
from test_hal import PARAM

def layout(fvf,h):
    pos=16 if fvf&4 else 12
    b=element(0,3,9) if pos==16 else element(0,2,0)
    if fvf&0x40:
        b+=element(pos,4,10)
        pos+=4
    if fvf&0x100: b+=element(pos,1,5)
    return op(71,1,h,len(b)//8+1)+b+END+bind(h)

def vertices(fvf):
    rows=[]
    for x,y in ((0.,1.),(1.,1.),(0.,0.)):
        p=pack('<4f',x*32+10,y*32+12,.5,1.) if fvf&4 else pack('<3f',x-.5,y-.5,.5)
        rgba=b'\xff'*4 if fvf&0x40 else b''
        rows.append(p+rgba+(pack('<ff',x,y) if fvf&0x100 else b''))
    return rows

def setup(d,fvf):
    c=d.new()
    start=STATES
    if fvf&0x100:
        assert not d.create(1,2,2,TEX) and not d.register(1,7)
        start=state((7,0),(22,1),(137,0))+tss((0,7))
    return c,start

def compare(fvf,indexed=False):
    d=Indexed() if indexed else Board()
    c,start=setup(d,fvf)
    rows=vertices(fvf)
    stride=len(rows[0])
    n=2048//(3*len(vertices(fvf|0x40)[0]))+1
    vb=b''.join(rows)
    if indexed:
        assert not d.allocate(2,4+len(vb),VB) and not d.associate(2,8)
        d.upload(2,bytes(4)+vb)
        assert not d.allocate(3,6*n,IB) and not d.associate(3,9)
        d.upload(3,pack('<3H',0,1,2)*n)
        stream=op(80,1,0,8,4,stride)+op(51,1,9,2)
        draw=op(53,1,4,0,0,3,0,n)
        vb=b''
    else:
        stream=op(50,1,0,stride)
        draw=op(59 if fvf&4 else 52,1,4,0,n)
        vb*=n
    cmd=start+layout(fvf,5)+stream+draw
    assert d.draw(c,cmd,vb,flags=1,fvf=fvf,stride=stride,count=len(vb)//stride)==(0,0)
    assert d.summary()==(2,2,2)
    pair=d.plan(0),d.plan(1)
    assert pair[0][1][-5]==3*(n-1) and pair[1][1][-5]==3
    assert not d.step()
    d.close()
    return pair

class Layouts(unittest.TestCase):
    def test_padding(self):
        for fvf in (2,4,0x102,0x104):
            for indexed in (False,True):
                assert compare(fvf,indexed)==compare(fvf|0x40,indexed)
    def test_ambiguous_stride(self):
        # Same input size does not mean the position, color and UV fields match.
        for fvf,other in ((0x102,0x44),(0x104,0x142),(4,0x42)):
            d=Board()
            c,start=setup(d,fvf)
            vb=b''.join(vertices(fvf))
            width=len(vb)//3
            assert width==len(vertices(other)[0])
            draw=op(52,1,4,0,1)
            prefix=start+layout(other,1)+op(50,1,0,width)
            assert d.draw(c,prefix+draw,vb,fvf=fvf,stride=width,count=3)==(PARAM,4+len(prefix))
            prefix=start+layout(fvf,1)+op(50,1,0,width)
            assert d.draw(c,prefix+draw,vb,fvf=fvf,stride=width,count=2)==(PARAM,4+len(prefix))
            assert d.draw(c,prefix+draw,vb,fvf=fvf,stride=width,count=3)==(0,0)
            d.close()

if __name__=='__main__': unittest.main(verbosity=2)

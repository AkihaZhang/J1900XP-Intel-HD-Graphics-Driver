"""DX9 declaration handles, bound layouts and rollback through compiled XPDM."""
import unittest
from struct import pack
from test_hal import PARAM, NOMEM
from test_d3dhal import (D3D, INVALID, UNPARSED, STATES, TEX, VERTS, TVERTS, op, state, tss)
from test_owner import Board, Indexed
from test_buffers import BIND, DRAW
from test_screen import data

END=pack('<HH4B',255,0,17,0,0,0)
def element(offset,kind,usage,stream=0,method=0,index=0):
    return pack('<HH4B',stream,offset,kind,method,usage,index)
def elements(fvf):
    pos=16 if fvf&4 else 12
    return (element(0,3,9) if pos==16 else element(0,2,0))+element(pos,4,10)+(
        element(pos+4,1,5) if fvf&0x100 else b'')
def create(h=5,fvf=0x42,end=False):
    v=elements(fvf)+(END if end else b'')
    return op(71,1,h,len(v)//8)+v
def bind(h=5): return op(73,1,h)
def delete(h=5): return op(72,1,h)

def sample(fvf,mode):
    d=Board()
    c=d.new()
    tex=bool(fvf&0x100)
    if tex:
        assert not d.create(1,2,2,TEX) and not d.register(1,7)
    start=state((7,0),(22,1),(137,0))+tss((0,7)) if tex else STATES
    vb=data(tex) if fvf&4 else TVERTS if tex else VERTS
    stride=len(vb)//3
    stream=op(50,1,0,stride)
    draw=op(59 if fvf&4 else 52,1,4,0,1)
    decl=(op(47,1,fvf),bind(fvf),create(5,fvf)+bind(),create(5,fvf,True)+bind())[mode]
    cmd=start+decl+op(76,1,0)+op(95,1,0,1)+stream+draw
    assert d.draw(c,cmd,vb,flags=1,fvf=fvf,stride=stride,count=3)==(0,0)
    assert d.summary()==(1,1,1)
    result=d.plan(0)
    assert not d.step()
    d.close()
    return result

class Declarations(unittest.TestCase):
    def test_equivalent(self):
        for fvf in (0x42,0x44,0x142,0x144):
            baseline=sample(fvf,0)
            for mode in range(1,4): assert sample(fvf,mode)==baseline

    def test_lifetime(self):
        d=Indexed()
        c,_,_=d.create_pair()
        c2,hr=d.ctx()
        assert not hr
        assert d.draw(c,create()+STATES+BIND,b'')==(0,0)
        assert d.draw(c2,bind(),b'')==(INVALID,4)
        assert d.draw(c2,create(5,0x44),b'')==(0,0)
        assert d.draw(c,bind()+DRAW+delete(),b'')==(0,0)
        first=d.plan(0)
        assert not d.step()
        assert d.draw(c,DRAW,b'')==(PARAM,4)
        assert d.draw(c,bind(),b'')==(INVALID,4)
        assert d.draw(c,create()+bind()+DRAW,b'')==(0,0) and d.plan(0)==first
        assert not d.step()
        # An explicit FVF replaces the binding, so deleting the old
        # declaration must not invalidate the selected stream.
        assert d.draw(c,bind(0x42)+delete()+DRAW,b'')==(0,0)
        assert not d.step()
        assert d.draw(c,create()+bind()+bind(0)+DRAW,b'')==(PARAM,4+len(create()+bind()+bind(0)))
        assert d.draw(c,bind(),b'')==(INVALID,4)
        assert d.draw(c,DRAW,b'')==(0,0) and not d.step()
        d.close()

    def test_bad_data(self):
        d=D3D()
        c=d.new()
        v=elements(0x42)
        for cmd,hr in [(op(71,1,5,0),PARAM),(op(71,1,5,0xffffffff)+v,PARAM),
                       (create(0),INVALID),(create(0x44),INVALID),(bind(1),INVALID),
                       (delete(5),INVALID),(delete(0),INVALID),(bind(0x46),UNPARSED),
                       (op(76,1,1),UNPARSED),(op(95,1,1,1),UNPARSED),
                       (op(95,1,0,0x40000001),UNPARSED),(op(95,1,0,2),UNPARSED)]:
            assert d.draw(c,cmd,b'')==(hr,4),cmd
        for n in range(1,len(create())):
            assert d.draw(c,create()[:n],b'')==(PARAM,4)
        for i in range(len(v+END)):
            bad=bytearray(v+END)
            bad[i]^=0x80
            assert d.draw(c,op(71,1,5,3)+bad,b'')==(UNPARSED,4),i
        assert d.draw(c,create()+create(),b'')==(INVALID,4+len(create()))
        assert d.draw(c,bind(),b'')==(INVALID,4)
        assert d.draw(c,create(5,0x44)+bind()+op(18,1)+b'\x00\x00')==(PARAM,4+len(create()+bind()))
        assert d.draw(c,bind(),b'')==(INVALID,4)
        assert not any(d.summary())
        d.close()

    def test_capacity_and_transaction(self):
        d=D3D()
        c=d.new()
        entries=[create(2*i+1,0x42,i%2)[4:] for i in range(17)]
        assert d.draw(c,op(71,17)+b''.join(entries),b'')==(0x8007000e,4)
        assert d.draw(c,bind(),b'')==(INVALID,4)
        assert d.draw(c,op(71,16)+b''.join(entries[:16]),b'')==(0,0)
        assert d.draw(c,delete(1)+create(33)+bind(33),b'')==(0,0)
        assert d.draw(c,bind(1),b'')==(INVALID,4)
        d.control(4,7)
        cmd=delete(33)+create(1)+bind(1)+STATES+op(50,1,0,16)+op(52,1,4,0,1)
        assert d.draw(c,cmd)[0]==NOMEM
        d.control(4,0)
        assert d.draw(c,bind(1),b'')==(INVALID,4)
        assert d.draw(c,bind(33),b'')==(0,0)
        assert not d.end_context(c)
        c,hr=d.ctx()
        assert not hr and d.draw(c,bind(33),b'')==(INVALID,4)
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

"""DX9 DP2 BLT and COLORFILL through the native NT callback tables.
Job order, publication and memory are modeled, not actual GPU execution.
"""
import unittest
from struct import unpack_from
from test_driver import OUT
from test_hal import BUSY, LOCKED, NOMEM, PARAM, UNSUPPORTED, dd
from test_d3dhal import D3D, RT, TEX, op, state, STATES, TRI, CLEAR, INVALID, UNPARSED
from test_pixel import scissor
from test_depth import Depth
from test_stretch import check_quad, pixels

def fill(handle,rect,color):
    return op(82,1,handle,*rect,color)

def blt(src,fr,dst,to,filt=0,smip=0,dmip=0):
    return op(81,1,src,*fr,smip,dst,*to,dmip,filt)

def progress(d):
    assert d.control(10)
    return d.get(OUT,7)

S=(0,0,7,5)
D=(1,5,29,25)
E=(2,3,9,8)
C=0x80402010

def device():
    d=Depth()
    c=d.new()
    assert not d.register(0,10)
    assert not d.create(1,7,5,TEX) and not d.register(1,11)
    assert not d.create(2,32,28,RT) and not d.register(2,12)
    assert not d.create(3,14,19) and not d.register(3,13)
    return d,c

class Transfer(unittest.TestCase):
    def test_interleaved(self):
        d,c=device()
        # Draw state must not affect copies/fills or be changed by them.
        cmd=STATES+op(28,1,3,4,10,11)+scissor(6,7,12,14)+state((174,1))
        cmd+=op(82,2,11,*S,C,13,*E,0xffcc7700)
        cmd+=blt(11,S,12,D,1)+blt(12,E,13,S)+CLEAR+TRI
        assert d.draw(c,cmd)==(0,0) and d.summary()==(6,2,6)
        assert all(d.status(i)==BUSY for i in range(4))
        a,b=d.plan(0),d.plan(1)
        assert a[2:4]==(0,0x50007) and a[5]==C
        assert b[2:4]==(0x30002,0x80009) and b[5]==0xffcc7700
        p=d.plan(2)
        check_quad(p,D,S,7,5,pixels(7,5))
        assert unpack_from('<I',p[0],0x704)[0]==a[4]
        copy=d.plan(3)
        assert copy==(0x54f00006,0x3cc0040,0,0x50007,b[4],0x30002,128,unpack_from('<I',p[0],0x44)[0])
        clear=d.plan(4)
        assert clear[2:4]==(0x70006,0xe000c) and clear[4] not in (a[4],b[4],copy[7])
        assert unpack_from('<I',d.plan(5)[0],0x44)[0]==clear[4]
        # Pump exactly one GPU-completion event per non-waiting status call.
        d.control(4,15)
        for k,(rcs,bcs) in enumerate(((0,1),(0,2),(3,2),(3,4),(3,5),(6,5))):
            assert d.status(1)==(BUSY if k<5 else 0)
            assert progress(d)[3:]==(rcs,bcs,6,0)
        assert d.summary()==(6,0,0)
        assert d.draw(c,CLEAR,b'')==(0,0) and d.plan(0)==clear
        assert not d.step()
        d.close()

    def test_filters(self):
        for filt in (0,1,2):
            d,c=device()
            data=pixels(7,5)
            hr,ptr=d.lock(1,flags=0x20)
            assert not hr
            d.put(ptr,bytes(data))
            assert not d.unlock(1)
            cmd=blt(11,S,12,D,filt)+blt(12,E,11,S,filt)
            assert d.draw(c,cmd,b'')==(0,0)
            assert d.summary()==(2,1,2)
            check_quad(d.plan(0),D,S,7,5,data,linear=filt==2)
            assert d.plan(1)[2:4]==(0,0x50007)
            assert not d.step()
            d.close()

    def test_admission(self):
        d,c=device()
        assert not d.z(4) and not d.register(4,14)
        assert not d.create(5,32,28,RT,0xff000000) and not d.register(5,15)
        a=blt(11,S,12,D,2)
        prefix=op(85,1,0,12)+a
        for bad,why in (
           (a[:-1],PARAM),(fill(12,(0,0,33,1),0),PARAM),
           (blt(11,(0xffffffff,0,7,5),12,D),PARAM),(blt(11,S,12,(4,4,4,7)),PARAM),
           (fill(0,S,0),INVALID),(fill(14,S,0),INVALID),
           (blt(14,S,12,D),INVALID),(blt(11,S,11,S),UNPARSED),
           (blt(11,S,12,D,3),UNPARSED),(blt(11,S,12,D,0,1),UNPARSED),
           (blt(11,S,12,D,0,0,1),UNPARSED),(blt(11,S,15,D),dd(145)),
           (blt(11,(1,0,7,5),12,D,2),UNSUPPORTED),
           (op(85,1,0,11),INVALID),(op(86,1,13),INVALID),(op(82,0),PARAM)):
            assert d.draw(c,prefix+bad,b'')==(why,4+len(prefix))
            assert d.summary()==(0,0,0) and progress(d)[0]==0
        assert not d.lock(1)[0]
        assert d.draw(c,a,b'')==(LOCKED,4)
        assert not d.unlock(1)
        # Failure after a staged quad must roll back both the temporary
        # mappings and the explicit target switch. The original RT is 64x64.
        d.control(4,8)
        assert d.draw(c,prefix+a,b'')==(NOMEM,4+len(prefix))
        assert d.summary()==(0,0,0) and progress(d)[0]==0
        d.control(4,0)
        assert d.draw(c,CLEAR,b'')==(0,0) and d.plan(0)[3]==0x400040
        assert not d.step()
        assert d.draw(c,fill(13,E,C)*17,b'')==(0x8007000e,4+16*28)
        assert d.draw(c,fill(13,E,C)*16,b'')==(0,0) and d.summary()==(17,0,16)
        assert not d.step()
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

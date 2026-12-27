"""Exercise alpha comparison and scissor changes through the linked x86 HAL."""
from struct import unpack_from
import unittest

from test_d3dhal import D3D, STATES, TRI, CLEAR, RT, TEX, TSTART, TTRI, state, tss, op
from test_hal import PARAM
from test_eu import run_ps, texture_sampler

def coverage(page):
    x,y,r,b=unpack_from('<4H',page,0x120)
    return x,y,r+1,b+1

def check_alpha(plan,func=8,ref=0,enabled=True):
    page,cmd,_=plan
    mask=unpack_from('<I',page,0x144)[0]
    assert mask>>16&1==cmd[63]>>25&1==int(enabled)
    assert mask>>13&7==(func%8 if enabled else 0)
    assert unpack_from('<II',page,0x1c0)==(0,ref if enabled else 0)

def scissor(*bounds):
    return op(79,1,*bounds)

class Pixel(unittest.TestCase):
    def test_comparisons(self):
        d=D3D()
        c=d.new()
        assert d.draw(c,STATES+state((15,1))+TRI)==(0,0)
        check_alpha(d.plan(0))
        assert not d.step()
        for ref in (0,127,255):
            seq=state((24,ref),(27,1),(19,5),(20,6))
            seq+=b''.join(state((25,i))+TRI for i in range(1,9))
            seq+=state((15,0),(25,1))+TRI+state((15,1))
            assert d.draw(c,seq)==(0,0)
            for i in range(8):
                plan=d.plan(i)
                check_alpha(plan,i+1,ref)
                assert unpack_from('<I',plan[0],0x140)[0]==0x80000073
            check_alpha(d.plan(8),enabled=False)
            assert not d.step()
        d.close()

    def test_texture_cutout(self):
        d=D3D()
        c=d.new()
        assert not d.create(1,4,1,TEX,0xff000000) and not d.register(1,9)
        seq=TSTART+tss((0,9))+state((15,1),(24,127),(25,5),(174,1))+scissor(1,2,9,10)+TTRI
        assert d.textured(c,seq)==(0,0)
        plan=d.plan(0)
        check_alpha(plan,5,127)
        page=plan[0]
        assert coverage(page)==(1,2,9,10)
        mem=b''.join(bytes([0,0,255,a]) for a in (0,127,128,255))+bytes(176)
        sample=texture_sampler(page,mem,False)
        u=[.125,.375,.625,.875]*2
        grad=(0.,0.,0.,1.)*4+(1.,0.,0.,0.,0.,1.,0.,0.)
        result=run_ps(page[0x440:0x500],grad,u,[.5]*8,sample)
        ref=unpack_from('<I',page,0x1c4)[0]
        assert [round(pixel[3]*255)>ref for pixel in result]==[False,False,True,True]*2
        assert not d.step()
        d.close()

    def test_intersections(self):
        d=D3D()
        c=d.new()
        vp=op(28,1,2,5,20,26)
        seq=STATES+vp+scissor(4,1,57,12)+state((174,1))+CLEAR+TRI+state((174,0))+CLEAR+TRI
        assert d.draw(c,seq)==(0,0) and d.summary()==(4,2,4)
        assert d.plan(0)[2:4]==(5<<16|4,12<<16|22)
        assert d.plan(2)[2:4]==(5<<16|2,31<<16|22)
        a,b=d.plan(1)[0],d.plan(3)[0]
        assert coverage(a)==(4,5,22,12) and coverage(b)==(2,5,22,31)
        assert a[0xc0:0x120]==b[0xc0:0x120]  # same viewport transform
        assert not d.step()
        assert d.draw(c,state((174,1)),b'')==(0,0)
        assert not d.clear(c,rects=((1,3,12,6),(1,14,40,28)))
        assert d.plan(0)[2:4]==(3<<16|4,6<<16|12)
        assert d.summary()==(5,0,1) and not d.step()
        # No-overlap, empty and right-edge cases must neither underflow
        # inclusive maxima nor silently expand to the whole render target.
        for bounds in ((31,23,63,64),(0,0,0,0),(64,0,64,64)):
            assert d.draw(c,scissor(*bounds)+CLEAR+TRI)==(0,0)
            page=d.plan(0)[0]
            assert unpack_from('<II',page,0x120)==(1,0)
            assert d.summary()[1:]==(1,1) and not d.step()
            assert not d.clear(c) and not any(d.summary()[1:])
        d.close()

    def test_reset_and_rollback(self):
        d=D3D()
        c=d.new()
        assert not d.register(0,11)
        assert not d.create(1,5,7,RT) and not d.register(1,12)
        initial=STATES+scissor(47,48,64,64)+state((174,1),(15,1),(25,4),(24,65))
        assert d.draw(c,initial,b'')==(0,0)
        prefix=state((24,177))+scissor(0,0,2,1)+CLEAR+TRI
        bad=[scissor(0,0,65,10),scissor(0xffffffff,1,22,3),scissor(5,4,4,5),
             scissor(1,1,2,2)[:-1],op(79,0),op(79,2,*([0]*8))]
        bad+=[state(pair) for pair in ((15,2),(25,9),(25,0),(24,256),(174,2))]
        for cmd in bad:
            assert d.draw(c,prefix+cmd)==(PARAM,4+len(prefix))
            assert not any(d.summary())
        assert d.draw(c,TRI+op(85,1,0,12)+TRI)==(0,0)
        assert coverage(d.plan(0)[0])==(47,48,64,64)
        assert coverage(d.plan(1)[0])==(0,0,5,7)
        for i in (0,1): check_alpha(d.plan(i),4,65)
        assert not d.step() and not d.target(c,0)
        assert d.draw(c,TRI)==(0,0)
        assert coverage(d.plan(0)[0])==(0,0,64,64)
        assert not d.step()
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

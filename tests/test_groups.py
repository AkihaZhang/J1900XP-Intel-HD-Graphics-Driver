"""Exercise grouped VF upload and the job boundary through compiled x86 HAL."""
from struct import pack, pack_into
import unittest
from test_buffers import Buffers, VB, IB
from test_hal import PARAM, UNSUPPORTED, NOMEM
from test_d3dhal import STATES, TEX, CLEAR, op, state, tss

def raw(i,tex,screen,vf=False):
    p=pack('<fff',float(i%128),float(i//128),.5)
    if screen: p+=pack('<f',.25+(i%8))
    p+=bytes((i%256,i//256,157,255) if vf else (157,i//256,i%256,255))
    if tex: p+=pack('<ff',i/64,-i/128)
    return p

def check(d,start,groups,per,tex,screen,order):
    done=0
    for i in range(start,start+groups):
        page,w,address=d.plan(i)
        n=min(per*3,len(order)-done)
        at=w[75]-address
        assert w[-5]==n and w[-6]==4
        expected=b''.join(raw(j,tex,screen,True) for j in order[done:done+n])
        assert page[at:at+len(expected)]==expected
        assert not any(page[at+len(expected):0x1000 if at==0x800 else 0x700])
        if at==0x800: assert not any(page[0x600:0x700])
        done+=n
    assert done==len(order)

class Groups(unittest.TestCase):
    def test_layout_limits(self):
        for fvf,stride,limit in ((0x42,16,42),(0x44,20,34),(0x142,24,28),(0x144,28,24)):
            d=Buffers()
            c=d.new()
            tex=bool(fvf&0x100)
            screen=bool(fvf&4)
            if tex:
                assert not d.create(1,2,2,TEX,0xff000000) and not d.register(1,10)
            prefix=(state((7,0),(22,1),(137,0))+tss((0,10)) if tex else STATES)
            prefix+=op(47,1,fvf)+op(50,1,0,stride)
            def call(n,corrupt=None):
                seq=prefix+op(59 if screen else 52,1,4,0,n)
                vb=bytearray(b''.join(raw(i,tex,screen) for i in range(3*n)))
                if corrupt is not None: pack_into('<I',vb,corrupt,0x7fc00001)
                return d.draw(c,seq,bytes(vb),flags=1,fvf=fvf,stride=stride,count=n*3)
            assert call(16*limit+1)==(0x8007000e,4+len(prefix))
            assert call(limit+2,-4 if tex else -stride)==(UNSUPPORTED,4+len(prefix))
            assert not any(d.summary())
            d.control(4,8)
            assert call(limit+1)==(NOMEM,4+len(prefix)) and not any(d.summary())
            d.control(4)
            submitted=0
            for n in (limit,limit+1,limit+2,16*limit):
                assert call(n)==(0,0)
                groups=(n+limit-1)//limit
                submitted+=groups
                assert d.summary()==(submitted,groups,groups)
                check(d,0,groups,limit,tex,screen,range(n*3))
                assert not d.step()
            d.close()

    def test_bound_buffer(self):
        d=Buffers()
        c=d.new()
        n=95
        vb=b''.join(raw(i,False,False) for i in range(100))
        for i,h,kind,size in ((1,17,VB,len(vb)),(2,18,IB,(n+2)*4)):
            assert not d.allocate(i,size,kind) and not d.associate(i,h)
        d.upload(1,vb)
        indices=[i*37%100 for i in range(n+2)]
        d.upload(2,pack('<%dI'%len(indices),*indices))
        start=STATES+op(49,1,0,17,16)+op(51,1,18,4)
        seq=start+op(53,1,5,0,0,100,0,n)+CLEAR+op(53,1,6,0,0,100,0,n)
        assert d.draw(c,seq,b'')==(0,0) and d.summary()==(7,6,7)
        # Compacted draws must own all their vertex bytes after publication.
        assert not d.release(2) and not d.release(1)
        strip=[indices[j] for i in range(n) for j in (i,i+1+(i&1),i+2-(i&1))]
        fan=[indices[j] for i in range(n) for j in (i+1,i+2,0)]
        check(d,0,3,42,False,False,strip)
        assert d.plan(3)[5]==0xff123456
        check(d,4,3,42,False,False,fan)
        assert not d.step()
        d.close()

    def test_records_and_faults(self):
        d=Buffers()
        c=d.new()
        stream=STATES+op(50,1,0,16)
        vb=b''.join(raw(i,False,False) for i in range(160))
        short=op(52,3,4,0,39,5,117,2,6,122,4)
        bad=short+op(52,1,4,158,1)
        assert d.draw(c,stream+bad,vb)==(PARAM,4+len(stream+short)) and not any(d.summary())
        assert d.draw(c,stream+short,vb)==(0,0) and d.summary()==(2,2,2)
        order=list(range(117))+[117,118,119,118,120,119]+[i for j in range(4) for i in (123+j,124+j,122)]
        check(d,0,2,42,False,False,order)
        assert not d.step()
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

"""D3D9 EVENT against the compiled x86 HAL. The fixture supplies fake
MMIO and status pages. Only the driver decides when a response is due."""
import unittest
from uuid import UUID
from test_driver import IN, OUT, word
from test_hal import dd, BUSY, PARAM, LOST
from test_d3dhal import D3D, TABLE, INVALID, UNPARSED, op, CLEAR, STATES, TRI, VERTS
from test_owner import Board

def create(*ids):
    return op(84,len(ids),*(x for i in ids for x in (i,8)))

def issue(*ids,flags=1):
    return op(91,len(ids),*(x for i in ids for x in (i,flags)))

def delete(*ids):
    return op(90,len(ids),*ids)

def response(*ids,more=False):
    b=b''
    if ids:
        b=op(88,len(ids),8+len(ids)*12,*(x for i in ids for x in (i,4,1)))
    if more: b+=op(87,0,8)
    return b

def info(d,kind,n,index=0,hr=0):
    guid=UUID('f828169c-a8e8-11d2-a1f2-00a0c983eaf6').bytes_le
    original=word(0xdeadbeef,0xffffffff,kind,n,index,0x22222222)+b'\xcc'*16
    d.put(TABLE,original)
    d.put(IN,word(d.pdev,44,0)+guid+word(1,TABLE,0xcccccccc,1))
    assert d.call(d.gdi,IN)==1
    assert d.get(IN+36,2)==(0 if hr else n,hr)
    actual=bytes(d.uc.mem_read(TABLE,len(original)))
    assert actual[:16]==original[:16] and actual[20:]==original[20:]
    if hr: assert actual==original
    return d.get(TABLE+16)[0]

class Events(Board):
    def send(self,c,cmd=b'',expect=b'',hr=0,at=0,room=512,vertices=False,rc=1,**kwargs):
        ptr=self.control(18,4+room)
        writes,saved=self.get(OUT,2)
        assert ptr and saved
        if not vertices:
            kwargs.setdefault('fvf',0)
            kwargs.setdefault('stride',0)
        result=self.draw(c,cmd,VERTS if vertices else b'',rc=rc,**kwargs)
        want=(hr,0 if at is None else 4+at if hr else len(expect))
        assert result==want,(result,want,cmd.hex())
        original=b'HEAD'+cmd
        assert self.uc.mem_read(saved,len(original))==original
        image=bytearray(original.ljust(128,b'\xcc'))
        assert len(expect)<=room
        image[4:4+len(expect)]=expect
        assert self.uc.mem_read(ptr,len(image))==image
        assert self.control(18,65536)==ptr
        assert self.get(OUT)[0]==writes+bool(expect)

class Queries(unittest.TestCase):
    def test_enum(self):
        for cls,count in ((D3D,0),(Board,1)):
            d=cls()
            assert info(d,17,24,99)==0
            assert info(d,33,20,99)==count
            for kind,size in ((17,24),(33,20),(34,20)):
                info(d,kind,size-1,hr=dd(690))
            if count: assert info(d,34,20)==8
            else:
                info(d,34,20,hr=PARAM)
                c=d.new()
                assert d.draw(c,create(1))==(UNPARSED,4)
            info(d,34,20,1,PARAM)
            info(d,34,20,0xffffffff,PARAM)
            for k in (1,16,18,35): info(d,k,32,hr=dd(40))
            d.close()

    def test_both_engines(self):
        d=Events()
        c=d.new()
        cmd=create(19,7,9)+STATES+CLEAR+issue(19)+TRI+issue(7)+CLEAR+issue(9)
        d.send(c,cmd,vertices=True)
        assert d.summary()==(3,1,3)
        d.send(c,issue(19,flags=0))
        d.send(c,TRI,hr=BUSY)
        d.send(c,STATES+TRI,hr=BUSY,vertices=True)
        for i,(engine,q) in enumerate(((2,19),(1,7),(2,9))):
            assert d.report()[3]==engine
            d.send(c)
            assert d.control(12)
            # Matching serial alone must not retire an unconsumed ring.
            head=d.bar+(0x2034 if engine==1 else 0x22034)
            original=d.get(head)[0]
            d.put(head,word(original-4))
            d.send(c)
            d.put(head,word(original))
            d.send(c,issue(q,flags=0),response(q))
            d.send(c)
            assert d.summary()==((3,1,3) if i<2 else (3,0,0))
        assert d.report()[:4]==(0,0,0,0)
        d.close()

    def test_order_and_capacity(self):
        d=Events()
        c=d.new()
        ids=(0,99,0xffffffff,24,5,6,7,8)
        d.send(c,create(*ids))
        d.send(c,create(100),hr=0x8007000e)
        order=ids[::-1]
        d.send(c,issue(*order),response(*order[:2],more=True),room=40)
        d.send(c,room=8,hr=dd(690),at=None)
        d.send(c,expect=response(*order[2:3],more=True),room=28)
        d.send(c,expect=response(*order[3:]),room=68)
        d.send(c)
        d.send(c,issue(0),response(more=True),room=12)
        d.send(c,expect=response(0),room=20)
        d.send(c,issue(7,0,7,8)+delete(8),response(0,7))
        d.send(c,create(8))
        d.send(c,issue(*ids),response(*ids),room=104)
        d.send(c,delete(*ids))
        assert d.summary()==(0,0,0)
        d.close()

    def test_lifetime(self):
        d=Events()
        a=d.new()
        b,_=d.ctx()
        d.send(a,create(4,5)+CLEAR+issue(4),vertices=True)
        d.send(b,issue(4),hr=INVALID)
        d.send(b,create(4)+issue(4))
        d.send(a,issue(5)+delete(4)+create(4))
        d.send(a,issue(5)+TRI,hr=BUSY)
        d.control(3,99)
        d.send(a,issue(5),hr=INVALID,rc=0x200)
        d.control(3,77)
        assert d.control(12)
        d.send(b,expect=response(4))
        d.send(a,expect=response(5))
        d.send(a,issue(4)+CLEAR+issue(4),vertices=True)
        d.send(a)
        assert not d.end_context(a)
        assert d.control(12)
        d.send(b)
        a,_=d.ctx()
        d.send(a,issue(4),hr=INVALID)
        d.close()

    def test_errors_transactional(self):
        d=Events()
        c=d.new()
        d.send(c,create(1))
        for bad,hr in ((create(1),INVALID),(delete(77),INVALID),(issue(2),INVALID),
                (issue(1,flags=2),PARAM),(issue(1,flags=3),PARAM),
                (op(84,1,3,9),UNPARSED),(op(84,0),PARAM),
                (response(1),UNPARSED),(response(more=True),PARAM)):
            prefix=create(42)+issue(1)
            for vertices in (False,True):
                d.send(c,prefix+bad,hr=hr,at=len(prefix),vertices=vertices)
                d.send(c)
                d.send(c,delete(42),hr=INVALID)
        for cmd in (create(7,8),delete(1,3),issue(1,2)):
            for n in range(1,len(cmd)):
                d.send(c,cmd[:n],hr=PARAM)
                d.send(c,cmd[:n],hr=PARAM,vertices=True)
        # The first operation in each pair is rolled back on a later error.
        d.send(c,delete(1,99),hr=INVALID)
        d.send(c,issue(1),response(1))
        d.send(c,create(3)+CLEAR+issue(3)+op(84,1,4,3),
               hr=UNPARSED,at=len(create(3)+CLEAR+issue(3)),vertices=True)
        assert not d.summary()[0]
        d.send(c,delete(3),hr=INVALID)
        d.close()

    def test_failed_delivery(self):
        for fault in (25,26):
            d=Events()
            c=d.new()
            d.control(4,fault)
            d.send(c,create(4)+issue(4)+STATES+TRI,hr=LOST,at=None,vertices=True)
            assert d.summary()==(1,1,1) and d.stats()[4]
            d.control(4,0)
            d.send(c,hr=LOST)
            d.close()

    def test_timeout(self):
        d=Events()
        c=d.new()
        d.control(15,0xfffffff0)
        d.send(c,create(4)+STATES+TRI+issue(4),vertices=True)
        d.control(15,33)
        d.send(c)
        d.control(15,34)
        d.send(c,hr=LOST)
        assert d.stats()[4] and d.summary()==(1,1,1)
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

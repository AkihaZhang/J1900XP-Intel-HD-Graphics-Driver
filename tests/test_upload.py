"""Uploads through the actual x86 HAL and private owner under modeled XP.
Check DMA bytes, PTE permissions and the BCS -> RCS transition. No GPU."""
import unittest
from struct import unpack_from
from test_driver import OUT, word
from test_hal import GLOBAL, LOCAL, obj, dd, LOST, PARAM, LOCKED, BUSY, UNSUPPORTED
from test_d3dhal import TEX, INVALID, UNPARSED, TSTART, TTRI, tss, op
from test_transfer import fill, blt
from test_owner import Board

SYSTEM=0x12000000
SYS_TEX=0x1800
SYS_OFF=0x840
S=(2,1,9,6)
D=(3,2,10,7)
COLOR=0x77553311
def update(src=13,fr=S,dst=11,to=D,flags=0,level=0):
    return op(96,1,src,*fr,level,dst,*to,0,flags)
def texture(src=13,fr=S,dst=11,x=3,y=2,flags=0):
    return op(38,1,dst,src,x,y,*fr,flags)

class Upload(Board):
    def __init__(self):
        super().__init__()
        self.uc.mem_map(SYSTEM,0x100000)
        self.c=self.new()
        assert not self.register(0,10)
        assert not self.create(1,32,32,TEX) and not self.register(1,11)
    def system(self,i=3,handle=13,w=11,h=7,pitch=56,token=SYSTEM,caps=SYS_TEX,
               alpha=False,local=LOCAL,levels=1):
        l,g=obj(i),obj(i)+64
        self.put(l,word(g,0,caps)+bytes(52))
        self.put(g,word(0,0,token,pitch,0,0,h,w,0,32,64+int(alpha),0,32,
                         0xff0000,0xff00,0xff,0xff000000 if alpha else 0,0,0))
        return self.register(i,handle,local=local,levels=levels)
    def drop(self,i=3,local=LOCAL):
        self.put(obj(i)+72,word(0))
        return self.request(self.misc[3],12,0,local,obj(i),-1)
    def copies(self):
        assert self.control(17)
        return self.get(OUT,3)
    def send(self,cmd): return self.draw(self.c,cmd,b'')

class UploadTests(unittest.TestCase):
    def test_snapshot(self):
        for op_bytes in update(),texture():
            d=Upload()
            assert not d.system()
            before=d.copies()[2]
            data=bytes((29*x+10)&255 for x in range(56*7))
            d.put(SYSTEM,data)
            cmd=op_bytes+TSTART+tss((0,11))+TTRI
            assert d.textured(d.c,cmd)==(0,0) and d.summary()==(2,1,2)
            assert d.copies()==(1,1,before+16384)
            copy=d.plan(0)
            assert copy[:4]==(0x54f00006,0x3cc0080,0x20003,0x7000a)
            assert copy[5:7]==(0,64)
            assert d.gpu(copy[4],3)==d.dma+d.off(1)
            addr=d.gpu(copy[7],1)
            page,_,_=d.plan(1)
            assert unpack_from('<I',page,0x704)[0]==copy[4]
            assert d.report()[3]==2 and d.lock(1)[0]==BUSY
            # Changing and disassociating client bytes after the call must
            # neither affect the in-flight DMA snapshot nor block reuse.
            d.put(SYSTEM,b'\xa4'*(56*7))
            assert not d.drop() and not d.system(token=SYSTEM+4096)
            expected=bytearray(4096)
            for y in range(5): expected[y*64:y*64+28]=data[(y+1)*56+8:(y+1)*56+36]
            assert d.uc.mem_read(addr,4096)==expected
            assert d.control(12) and d.status(1)==BUSY and d.report()[3]==1
            assert d.uc.mem_read(addr,4096)==expected
            assert not d.step()
            assert d.copies()==(1,0,before)
            assert not any(d.uc.mem_read(addr,4096))
            assert d.get(d.bar+0x200000+4*(copy[7]>>12))[0]==0x3000001
            assert not d.drop()
            assert d.send(op_bytes)==(INVALID,4)
            d.close()

    def test_multiline(self):
        d=Upload()
        assert not d.create(2,100,110,TEX,0xff000000) and not d.register(2,12)
        assert not d.system(w=94,h=111,pitch=388,alpha=True,caps=SYS_OFF)
        data=bytes((x*17+x//7)&255 for x in range(111*388))
        d.put(SYSTEM,data)
        assert not d.send(update(13,(1,3,94,109),12,(5,2,98,108)))[0]
        packet=d.plan(0)
        assert packet[5:7]==(0,384)
        for y in range(106):
            addr=d.gpu(packet[7]+y*384,1)
            at=(y+3)*388+4
            assert d.uc.mem_read(addr,384)==data[at:at+372]+bytes(12)
        assert not d.step()
        d.close()

    def test_scoping(self):
        d=Upload()
        assert d.system(handle=10)==INVALID
        assert d.system(levels=2)==UNSUPPORTED
        for t in (1,65535,0x7ffffffe,0x80000001,0xffffffff): assert d.system(token=t)==PARAM
        for pitch in (0,4,42,49,0xfffffffc,65540): assert d.system(pitch=pitch)==PARAM
        assert not d.system() and not d.system()
        assert d.system(i=4)==INVALID and d.register(1,13)==INVALID
        assert d.system(i=4,local=LOCAL+256)==PARAM
        d.put(LOCAL+256,word(GLOBAL))
        assert not d.system(i=4,local=LOCAL+256)
        assert not d.free_local(LOCAL+256)
        d.control(3,123)
        assert d.system()==INVALID
        d.control(3,77)
        assert d.system(token=SYSTEM+64)==INVALID
        assert d.send(update())==(PARAM,4)
        assert not d.drop()
        assert d.drop()==INVALID and d.send(update())==(INVALID,4)
        assert not d.system()
        assert not d.free_local()
        d.c,hr=d.ctx()
        assert not hr
        assert not d.register(1,11) and d.send(update())==(INVALID,4)
        d.close()

    def test_types(self):
        d=Upload()
        assert not d.system()
        assert not d.system(4,14,caps=SYS_OFF)
        assert not d.system(5,15,alpha=True)
        assert not d.create(2,32,32,TEX) and not d.register(2,12)
        initial=d.copies()
        for cmd,why in [(update()[:-1],PARAM),(texture()[:-1],PARAM),(op(96,0),PARAM),
                (texture(x=0xffffffff),PARAM),(update(fr=(0,0,0,1)),PARAM),
                (update(to=(0,0,8,5)),UNPARSED),(update(src=12),INVALID),
                (update(flags=1),UNPARSED),(update(level=1),UNPARSED),
                (texture(flags=1),UNPARSED),(texture(dst=0),UNPARSED),
                (update(dst=14),INVALID),(blt(13,S,11,D),INVALID),
                (texture(src=14),INVALID),(texture(dst=10),INVALID),(texture(src=10),INVALID),
                (fill(13,S,COLOR),INVALID),(op(85,1,0,13),INVALID),
                (update(src=15),dd(145)),(texture(src=15),dd(145))]:
            assert d.send(cmd)==(why,4),cmd
        assert d.copies()==initial and not any(d.summary())
        assert not d.lock(1)[0]
        assert d.send(update())==(LOCKED,4)
        assert not d.unlock(1)
        assert d.send(update(src=14)+texture(src=11,dst=12))==(0,0)
        assert d.plan(0)[4]==d.plan(1)[7] and d.copies()[1]==1
        assert not d.step()
        d.close()

    def test_pressure_and_fence(self):
        d=Upload()
        d.instruction_limit=18000000  # two full source copies and page scrubbing
        assert not d.create(2,256,256,TEX) and not d.register(2,12)
        assert not d.system(w=256,h=256,pitch=1024)
        r=(0,0,256,256)
        full=update(13,r,12,r)
        before=d.copies()[2]
        # A third simultaneous source exceeds the DMA lease. Earlier copies
        # must be rolled back without changing a single engine tail.
        assert d.send(full*3)==(dd(380),4+2*len(full))
        assert d.copies()==(2,0,before)
        assert d.report()[2:4]==(0,0) and d.summary()==(0,0,0)
        d.control(4,6)
        assert d.send(update())==(LOST,4)
        assert d.copies()==(3,1,before+4096)
        assert not d.control(11)
        d.control(4,0)
        d.finish()

    def test_rollback(self):
        d=Upload()
        assert not d.system()
        cmd=update()+texture()
        initial=d.copies()[2]
        d.control(4,22)
        assert d.send(cmd)==(PARAM,4+len(update()))
        assert d.copies()==(1,0,initial) and d.summary()==(0,0,0)
        assert not d.report()[3] and not d.stats()[4]
        d.control(4,0)
        assert d.send(cmd)==(0,0)
        assert d.copies()==(3,2,initial+8192) and d.plan(0)[7]!=d.plan(1)[7]
        d.control(4,4)
        assert d.step()==LOST and d.copies()[1]==2
        d.control(4,5)
        assert not d.control(11) and d.copies()[1]==2
        d.control(4,0)
        d.finish()
        assert d.copies()[1:]==(0,0)

if __name__=='__main__': unittest.main(verbosity=2)

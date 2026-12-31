"""Execute the private XPDM adapter in x86 with a fake platform.
Only modeled hardware here. No renderer or simulated queue in the product.
"""
import unittest
import struct
import pefile
from test_driver import BIN, Image, OUT, word
from test_hal import Hal, obj, BUSY, LOST, PARAM, INFO, UNSUPPORTED
from test_d3dhal import STATES, VERTS, TRI, TEX, RT, CLEAR
from test_buffers import Buffers, BIND, DRAW
from test_depth import Depth
from test_depth_app import DepthApp, RESULT, driver, reference
from test_transfer import fill, blt, S, D, E, C
from test_stretch import check_quad, pixels

class Binding:
    binary='owner.pe'
    instruction_limit=8000000
    def __init__(self,*a):
        super().__init__(*a)
        assert self.base==0x11000000
        self.uc.mem_map(self.base,0x100000)
        self.dma=self.control(13)
        self.bar=self.control(14)
        self.stage=self.control(16)
        assert min(self.dma,self.bar,self.stage)>=0x81000000
    def report(self):
        assert self.control(10)
        return self.get(OUT,10)
    def finish(self):
        assert self.control(11) and self.control(11)
        assert not self.report()[6] and not self.report()[7] and not self.report()[8]
    def close(self):
        super().close()
        self.finish()
    def gpu(self,addr,flags):
        pte=self.get(self.bar+0x200000+4*(addr>>12))[0]
        assert pte&4095==flags and 0x3001000<=pte<0x3100000
        return self.dma+(pte&~4095)-0x3000000+(addr&4095)
    def off(self,i):
        return self.get(obj(i)+72)[0]

class Board(Binding,Depth): pass
class Relative(Board):
    def control(self,action,arg=0):
        return super().control(action,33 if action==0 and arg==32 else arg)
class Indexed(Binding,Buffers): pass
class RGB(Binding,Hal):
    def __init__(self,bpp,stretch=True):
        assert bpp==2
        self.stretch=stretch
        super().__init__(bpp)
        self.render=stretch  # extra sampler padding, no D3D callbacks
        assert not any(self.get(INFO+396,5))
    def control(self,action,arg=0):
        if action==0 and not self.stretch: arg=16
        return super().control(action,arg)

class OwnerTest(unittest.TestCase):
    def test_isolation(self):
        for bpp in (2,4):
            d=RGB(2) if bpp==2 else Board()
            assert d.report()[6:9]==(6,1,5)
            assert not d.create(0,7,5) and not d.create(1,3,2)
            off=d.off(0)
            assert off>=6*4096 and off!=d.off(1)
            for base in (0,1,65535,d.base+1,0x7ffff000,0x80000000,d.dma,0xfffffff0):
                assert d.lock(0,base=base)[0]==PARAM and not d.stats()[1]
            before=bytes((3*i+19)&255 for i in range(4096))
            d.put(d.dma+off,before)
            area=(2,1,6,4)
            hr,ptr=d.lock(0,area,0)
            assert not hr and d.stats()[1]==1
            assert ptr==d.base+off+64+2*bpp
            visible=set(y*64+x for y in range(1,4) for x in range(2*bpp,6*bpp))
            assert d.uc.mem_read(d.base+off,4096)==bytes(b if i in visible else 0 for i,b in enumerate(before))
            d.put(d.base+off,b'\x98'*4096)
            assert d.uc.mem_read(d.dma+off,4096)==before
            assert not d.unlock(0)
            expected=bytes(0x98 if i in visible else b for i,b in enumerate(before))
            assert d.uc.mem_read(d.dma+off,4096)==expected
            d.put(d.base+off,b'\xff'*4096)
            hr,ptr=d.lock(0,flags=0x10)
            assert not hr and d.uc.mem_read(ptr,7*bpp)==expected[:7*bpp]
            d.put(ptr,b'\x77'*4096)
            assert not d.unlock(0) and d.uc.mem_read(d.dma+off,4096)==expected
            assert not d.destroy(0)
            for address in d.dma,d.stage: assert not any(d.uc.mem_read(address+off,4096))
            assert not d.create(0,7,5) and d.off(0)==off
            hr,ptr=d.lock(0)
            assert not hr and not any(d.uc.mem_read(ptr,4096))
            d.control(3,44)
            assert d.unlock(0)==LOST
            d.close()

    def test_two_engines(self):
        d=Board()
        c=d.new()
        assert not d.register(0,10)
        assert not d.create(1,7,5,TEX) and not d.register(1,11)
        assert not d.create(2,32,28,RT) and not d.register(2,12)
        cmd=STATES+fill(11,S,C)+blt(11,S,12,D,2)+blt(12,E,11,S)+TRI
        assert d.draw(c,cmd)==(0,0) and d.summary()==(4,2,4)
        assert d.report()[:4]==(0,0,4,2)
        assert d.status(0)==BUSY and d.lock(1)[0]==BUSY
        f=d.plan(0)
        assert d.gpu(f[4],3)==d.dma+d.off(1)
        check_quad(d.plan(1),D,S,7,5,pixels(7,5),linear=True)
        assert d.plan(2)[4]==f[4]
        d.plan(3)
        for i,engine in enumerate((2,1,2,1)):
            assert d.report()[3]==engine
            tail,head,start,ctrl=d.get(d.bar+(0x2030 if engine==1 else 0x22030),4)
            j=d.control(8,i)
            count=d.get(j+16)[0]
            assert ctrl==1 and head+count*4==tail
            assert d.get(d.gpu(start,1)+head,count)==d.get(j+20,count)
            assert d.control(12)
            assert d.status(1)==(BUSY if i<3 else 0)
        assert d.stats()[:3]==(3,0,4) and d.report()[:4]==(0,0,0,0)
        d.close()

    def test_indexed(self):
        d=Indexed()
        c,va,ia=d.create_pair()
        assert d.report()[8]==6  # boot pages and one color. No VB/IB PTE.
        d.put(va,b'\xff'*60)
        d.put(ia,b'\xff'*8)
        assert d.draw(c,STATES+BIND+DRAW,b'')==(0,0)
        page,cmd,_=d.plan(0)
        assert cmd[84:86]==(4,3)
        for j,src in enumerate((2,0,1)):
            assert page[1536+16*j:1548+16*j]==VERTS[src*16:src*16+12]
        assert not d.release(1) and not d.release(2) and not d.step(7)
        assert d.report()[:4]==(1,43,0,0)
        d.close()

    def test_d16_diagnostic(self):
        with pefile.PE(str(BIN/'j19depth.exe')) as app:
            capture=DepthApp(app,'pass')
            capture.run(0,RESULT)
            assert driver(capture.record,Board)==reference()

    def test_bootstrap(self):
        for fault in (11,14,15,16,17,18,19,20,27,28,29,30):
            d=Board.__new__(Board)
            Image.__init__(d,'owner.pe')
            d.control(4,fault)
            assert not d.control(0,32)
            assert not d.report()[7]
            if fault in (11,16,20,28,29,30):
                assert d.report()[6]>1
                d.control(4,5)
                assert not d.control(11)
            d.control(4,0)
            d.finish()

    def test_constant_addressing(self):
        for board in (Board,Relative):
            d=board()
            c=d.new()
            assert d.draw(c,STATES+TRI)==(0,0)
            ptr=d.control(7,0)+4
            base=d.get(ptr+4464)[0]
            expected=(base if board is Board else 0)|0x201
            packet=(0x78150005,6,0,expected,0,0,0)
            assert d.get(ptr+4096+24*4,7)==packet
            # Also verify the packet in the uploaded, GPU-visible batch.
            addr=d.get(d.control(8,0)+24)[0]
            assert addr==base+4096
            batch=d.get(d.gpu(addr,1),256)
            start=batch.index(packet[0])
            assert batch[start:start+7]==packet
            assert not d.step(1)
            d.close()

    def test_addressing_change(self):
        # An external mode change between BCS and RCS must prevent the
        # second TAIL publication. Do not repair another owner's registers.
        for reg,value in ((0x229c,512),(0x2229c,512),(0x209c,0x4100),(0x2209c,256),
                          (0x20c0,0xe0),(0x220c0,32),(0x209c,0),(0x20c0,0x40),
                          (0x20c0,0x80),(0x2229c,0xffffffff)):
            d=Board()
            c=d.new()
            assert d.draw(c,STATES+CLEAR+TRI)==(0,0)
            assert d.get(d.bar+0x22030)[0] and d.control(12)
            old=d.get(d.bar+reg)[0]
            d.put(d.bar+reg,word(value))
            assert d.status(0)==LOST
            assert not d.get(d.bar+0x2030)[0] and d.get(d.bar+reg)[0]==value
            d.put(d.bar+reg,word(old))
            d.close()

    def test_forcewake_fifo(self):
        # The first group is already running. Do not let an apparent
        # completion advance to the other engine without fresh credits.
        for first,second,cmd in ((0x22030,0x2030,CLEAR+TRI),(0x2030,0x22030,TRI+CLEAR)):
            for reg,value in ((0x1300b4,2),(0x1300bc,0xffffffff),(0x130094,3),
                              (0x120000,8),(0x120008,20),(0x120008,0xffffffff)):
                d=Board()
                c=d.new()
                assert d.get(d.bar+0x1300b0,4)==(0x10001,1,0x10001,1)
                assert d.draw(c,STATES+cmd)==(0,0)
                assert d.get(d.bar+first)[0] and not d.get(d.bar+second)[0]
                assert d.control(12)
                orig=d.get(d.bar+reg)[0]
                d.put(d.bar+reg,word(value))
                assert d.status(0)==LOST
                assert not d.get(d.bar+second)[0] and d.get(d.bar+reg)[0]==value
                assert d.summary()==(2,1,2) and d.stats()[4]
                assert d.get(d.bar+0x1300b0)[0]==0x10001
                d.put(d.bar+reg,word(orig))
                d.close()
                assert d.get(d.bar+0x1300b0,4)==(0x10000,0,0x10000,0)

    def test_alias_and_stop_failures(self):
        d=Board()
        assert not d.create(0)
        for fault in (1,2):
            d.control(4,fault)
            assert d.lock(0)[0]==PARAM and not d.stats()[1]
        d.control(4,0)
        assert not d.lock(0,flags=0x20)[0]
        d.control(4,3)
        assert d.unlock(0)==LOST and d.stats()[1]==1
        for fault in (5,9,3,3,7):
            d.control(4,fault)
            assert not d.control(11)
            assert d.report()[6:9]==(7,1,6) and d.stats()[1]==1
        d.control(4,0)
        d.finish()

    def test_visibility_failure(self):
        d=Indexed()
        c,_,_=d.create_pair()
        d.control(4,10)  # acquire barrier fails during a VB snapshot
        assert d.draw(c,STATES+TRI)==(LOST,4)
        assert d.summary()==(0,0,0) and d.stats()[4]
        d.control(4,0)
        d.finish()
        d=Board()
        assert not d.create(0)
        hr,p=d.lock(0,flags=0x20)
        assert not hr
        d.put(p,word(C))
        d.control(4,6)  # hide succeeded, DMA release barrier failed
        assert d.unlock(0)==LOST and not d.stats()[1]
        assert d.blt(0,S)==LOST
        assert not d.control(11)
        d.control(4,0)
        d.finish()

    def test_failed_wait(self):
        for fault in (4,7,8,10,12,13):
            d=Board()
            c=d.new()
            assert d.draw(c,STATES+TRI)==(0,0)
            d.control(4,fault)
            assert d.step(1)==LOST
            assert d.report()[6:9]==(8,1,7) and d.summary()==(1,1,1)
            assert d.lock(0)[0]==LOST
            if fault==12: assert d.report()[4]==3
            d.control(4,5)
            assert not d.control(11)
            assert d.report()[6:9]==(8,1,7)
            d.control(4,0)
            d.finish()

    def test_565_stretch(self):
        fr,to=(0,0,37,21),(3,2,77,44)
        for enabled in (False,True):
            d=RGB(2,enabled)
            assert d.can(37,21,TEX)==d.can(80,44,RT)==UNSUPPORTED
            assert not d.create(0,37,21) and not d.create(1,80,44)
            assert not d.set_key(0,0)
            assert d.blt(1,to,0,fr,flags=0x8000)==UNSUPPORTED
            assert not d.stats()[2]
            if not enabled:
                assert d.blt(1,to,0,fr)==UNSUPPORTED and not d.stats()[2]
                assert not d.blt(1,fr,0,fr) and not d.step()
                d.close()
                continue
            # Odd height, padded rows and non-primary colors exercise all
            # packed bits. Lock never exposes the bottom sampler padding.
            hr,addr=d.lock(0,flags=0x20)
            assert not hr
            data=bytearray(128*22+64)
            for y in range(21):
                for x in range(37):
                    struct.pack_into('<H',data,y*128+x*2,((37*y+x)*5671)&65535)
            d.put(addr,bytes(data))
            assert not d.unlock(0)
            assert not d.blt(1,to,0,fr) and d.report()[3]==1
            assert d.control(9,0)
            page=bytes(d.uc.mem_read(OUT,4096))
            src=struct.unpack_from('<I',page,0x704)[0]
            assert d.uc.mem_read(d.gpu(src,3),len(data))==data
            stream=d.get(OUT+4096,251)
            pos=stream.index(0x78080003)-73
            check_quad((page,stream[pos:pos+92],stream[12]&~4095),to,fr,37,21,data,bpp=2)
            assert not d.step() and d.stats()[2]==1
            d.close()

    def test_busy_and_wrap(self):
        d=RGB(2)
        assert not d.create(0) and not d.create(1)
        r=(0,0,14,14)
        d.control(15,0xfffffff8)
        for i in range(100):
            assert not d.blt(0,r,1,r,flags=0x10000,key=(7,7))
            assert d.status(1)==BUSY
            assert not d.step(14)
            assert d.report()[:2]==(i+1,36)
        assert d.get(d.bar+0x22034)[0]>>21==1
        assert d.stats()[2]==100
        d.close()

if __name__=='__main__': unittest.main()

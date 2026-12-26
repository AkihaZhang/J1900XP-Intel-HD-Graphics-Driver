"""NT DD_D3DBUFCALLBACKS and indexed draws through compiled x86 callbacks."""
import unittest
from struct import pack,unpack_from
from test_driver import IN, word
from test_hal import GLOBAL, LOCAL, DESC, INFO, UNSUPPORTED, PARAM, LOCKED, BUSY, LOST, obj
from test_d3dhal import D3D, STATES, VERTS, TVERTS, INVALID, op, state, tss, TEX

VID=0x814000
VB,IB=0x20,0x4000000
FAIL=0x80004005
BIND=op(80,1,0,17,12,16)+op(51,1,18,2)
DRAW=op(53,1,4,-2&0xffffffff,2,3,1,1)

class Buffers(D3D):
    def __init__(self):
        super().__init__()
        self.b=self.get(self.get(INFO+412)[0],7)
        assert self.b[:2]==(28,31) and all(self.b[2:])
    def spec(self,n,caps=VID):
        self.put(DESC,word(108,0x80001,0,0,n)+bytes(84)+word(caps))
    def can_buffer(self,n,caps=VID):
        self.spec(n,caps)
        return self.request(self.b[2],12,GLOBAL,DESC,0,-1,0)
    def allocate(self,i,n,kind,caps=VID,size=None):
        self.spec(n,caps)
        l,g,more=obj(i),obj(i)+64,obj(i)+160
        self.put(l,word(g,0,caps)+bytes(20)+word(more)+bytes(24))
        self.put(g,bytes(12)+word(n if size is None else size)+bytes(60))
        self.put(more,word(0,0,0,kind,0,0,0))
        self.put(DESC+128,word(l))
        hr=self.request(self.b[3],16,GLOBAL,DESC,DESC+128,1,-1,0)
        if not hr:
            assert self.get(g,2)==(1,n) and self.get(g+12)[0]==n
            assert self.get(l+12)[0]==self.get(g+32)[0]!=0
        else:
            assert not self.get(l+12)[0] and not self.get(g+32)[0]
        return hr
    def associate(self,i,handle,local=LOCAL):
        self.put(obj(i)+184,word(handle))
        return self.request(self.misc[3],12,0,local,obj(i),-1)
    def release(self,i):
        return self.request(self.b[4],8,GLOBAL,obj(i),-1,0)
    def map(self,i,flags=0x20,rect=0):
        hr=self.request(self.b[5],32,GLOBAL,obj(i),rect,0,0,1,1,0,-1,0,flags,self.base)
        addr=self.get(IN+28)[0]
        assert addr==(0 if hr else self.base+self.get(obj(i)+72)[0])
        return hr,addr
    def unmap(self,i):
        return self.request(self.b[6],8,GLOBAL,obj(i),-1,0)
    def upload(self,i,data):
        hr,addr=self.map(i)
        assert not hr and self.get(obj(i)+76)[0]==len(data)
        self.put(addr,data)
        assert not self.unmap(i)
        return addr
    def create_pair(self):
        c=self.new()
        assert not self.allocate(1,60,VB) and not self.associate(1,17)
        assert not self.allocate(2,8,IB) and not self.associate(2,18)
        va=self.upload(1,bytes(12)+VERTS)
        ia=self.upload(2,pack('<4H',65535,4,2,3))
        return c,va,ia

class TestBuffers(unittest.TestCase):
    def test_objects(self):
        d=Buffers()
        assert d.can_buffer(1)==d.can_buffer(65536)==0
        assert d.can_buffer(0)==d.can_buffer(65537)==d.can_buffer(32,0x804000)==FAIL
        assert d.allocate(1,8,VB,size=16)==FAIL
        for kind in (0,0x40,0x60,0xffffffff):
            assert d.allocate(1,8,kind)==FAIL
        assert not d.create(0) and not d.allocate(1,8,IB|VB)
        assert d.destroy(1)==INVALID and d.release(0)==INVALID
        assert d.lock(1)[0]==INVALID and d.map(0)[0]==INVALID
        assert d.status(1)==INVALID and d.blt(1,(0,0,1,1))==INVALID
        assert d.map(1,rect=1)[0]==UNSUPPORTED
        assert d.map(1,0x10)[0]==d.map(1,0x3020)[0]==UNSUPPORTED
        for flags in (0x20,0x1020,0x2020,0x4020):
            assert not d.map(1,flags)[0] and d.map(1)[0]==LOCKED
            assert d.release(1)==LOCKED and not d.unmap(1)
        assert not d.release(1)
        d.close()
    def test_frozen(self):
        d=Buffers()
        c,va,ia=d.create_pair()
        assert d.draw(c,STATES+BIND,b'')==(0,0)
        # Simulate stale client writes after Unlock. Only the captured
        # private bytes can be consumed by either validation or replay.
        d.put(va,b'\xff'*60)
        d.put(ia,b'\xff'*8)
        assert d.draw(c,DRAW,b'')==(0,0)
        page,cmd,_=d.plan(0)
        assert cmd[84:86]==(4,3)
        for j,src in enumerate((2,0,1)):
            assert page[1536+16*j:1548+16*j]==VERTS[src*16:src*16+12]
        # All referenced vertices are now immutable in a separate batch.
        assert not d.release(1) and not d.release(2)
        assert not d.step() and d.draw(c,DRAW,b'')[0]==PARAM
        d.close()
    def test_atomicity(self):
        d=Buffers()
        c,_,_=d.create_pair()
        bad=op(53,1,4,-2&0xffffffff,2,3,2,1)
        good=STATES+BIND+DRAW
        assert d.draw(c,good+bad,b'')==(PARAM,4+len(good))
        assert not any(d.summary()) and d.draw(c,DRAW,b'')[0]==PARAM
        for i in (1,2):
            assert not d.map(i)[0]
            assert d.draw(c,good,b'')==(LOCKED,4+len(STATES+BIND))
            assert not d.unmap(i) and not any(d.summary())
        assert d.draw(c,good,b'')==(0,0) and not d.step()
        assert not d.release(2)
        assert not d.allocate(2,8,IB) and not d.associate(2,18)
        d.upload(2,pack('<4H',65535,2,3,4))
        assert d.draw(c,DRAW,b'')==(INVALID,4)
        assert d.draw(c,op(51,1,18,2)+DRAW,b'')==(0,0)
        assert d.plan(0)[0][1536:1548]==VERTS[:12] and not d.step()
        assert not d.release(1)
        assert not d.allocate(1,60,VB) and not d.associate(1,17)
        d.upload(1,bytes(12)+VERTS)
        assert d.draw(c,DRAW,b'')==(PARAM,4)
        assert d.draw(c,BIND+DRAW,b'')==(0,0)
        d.close()
    def test_owners(self):
        d=Buffers()
        c,_,_=d.create_pair()
        other=LOCAL+64
        d.put(other,word(GLOBAL))
        c2,hr=d.ctx(0,local=other)
        assert not hr and c2
        assert d.draw(c2,BIND,b'')==(INVALID,4)
        assert d.draw(c,op(51,1,17,2),b'')==(INVALID,4)
        assert d.draw(c,op(49,1,0,18,16),b'')==(INVALID,4)
        assert not d.allocate(3,12,IB)
        assert d.associate(3,17)==INVALID and not d.associate(3,17,other)
        assert d.draw(c2,op(51,1,17,4),b'')==(0,0)
        d.control(3,78)
        assert d.draw(c,BIND,b'',rc=0x200)[0]==INVALID
        assert d.map(1)[0]==d.release(1)==LOST
        d.control(3,77)
        assert d.draw(c,STATES+BIND+DRAW,b'')==(0,0) and not d.step()
        assert not d.free_local() and not d.free_local(other)
        assert not d.release(1) and not d.release(2) and not d.release(3)
        d.close()
    def test_textured_index32(self):
        d=Buffers()
        c=d.new()
        assert not d.allocate(1,72,VB) and not d.associate(1,17)
        assert not d.allocate(2,12,IB) and not d.associate(2,18)
        assert not d.create(3,2,2,TEX,0xff000000) and not d.register(3,20)
        d.upload(1,TVERTS)
        d.upload(2,word(2,1,0))
        cmd=state((7,0),(22,1),(137,0))+tss((0,20))+op(47,1,0x142)
        cmd+=op(49,1,0,17,24)+op(51,1,18,4)+op(53,1,4,0,0,3,0,1)
        assert d.textured(c,cmd,b'')==(0,0) and d.summary()==(1,1,1)
        page,cmds,_=d.plan(0)
        assert len(cmds)==92 and unpack_from('<I',page,0x704)[0]
        for j,k in enumerate((2,1,0)):
            v=TVERTS[24*k:24*k+24]
            assert page[1536+24*j:1560+24*j]==v[:12]+bytes.fromhex('40201080')+v[16:]
        assert d.lock(3)[0]==BUSY and not d.release(1) and not d.release(2)
        assert not d.step() and not d.destroy(3)
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

"""Binary-level x86 XPDM tests. All DDI offsets here are specified independently
of the C definitions. Requests contain no real OS or GPU pointers."""
from test_driver import Image, MEM, IN, OUT, word
import unittest

INFO, DD, SURF, PAL, DESC, GLOBAL, LOCAL = [MEM+512*i for i in range(7)]
OBJS = MEM+4096
def obj(i):
    return OBJS+i*256
def dd(code):
    return 0x88760000+code
BUSY, LOST, LOCKED, NOMEM, RECT = map(dd,(540,450,430,380,150))
PARAM, UNSUPPORTED = 0x80070057, 0x80004001

class Hal(Image):
    binary='hal.pe'
    instruction_limit=2500000
    def __init__(self,bpp=4,render=False):
        super().__init__(self.binary)
        self.bpp=bpp
        self.render=render
        assert self.control(0,32 if render else bpp)==1
        self.pdev,self.info,self.enable,self.disable,self.base=self.get(OUT,5)
        self.put(GLOBAL,word(self.pdev,0,0,0))
        self.put(LOCAL,word(GLOBAL))
        self.query()
        self.begin()

    def control(self,action,arg=0):
        return self.call(self.entry,action,arg,OUT)
    def stats(self):
        assert self.control(2)==1
        r=self.get(OUT,8)
        assert r[6]==0, 'unbalanced fixture lifetime'
        return r[:6]
    def query(self):
        self.put(INFO,b'\xcd'*420)
        self.put(IN,word(123,456))
        assert self.call(self.info,self.pdev,INFO,IN,0,IN+4,0)
        assert self.get(IN,2)==(0,0)
        assert self.get(INFO)[0]==416 and self.get(INFO+416)[0]==0xcdcdcdcd
        assert self.get(INFO+12,3)==(800,600,self.bpp*800)
        assert self.get(INFO+24,4)==(32,64,0,self.bpp*8)
        assert self.get(INFO+80,4)==(316,0x4400040,0,0x200)
        assert self.get(INFO+180,8)==(0,0,0,0,0,0,4096,0)
        return self.get(INFO+140,2)
    def begin(self):
        assert self.call(self.enable,self.pdev,DD,SURF,PAL)
        assert self.get(DD,2)==(44,0x22)
        assert self.get(SURF,2)==(64,0x179)
        assert self.get(PAL,4)==(16,0,0,0)
        self.s=self.get(SURF,16)
        self.d=self.get(DD,11)
    def close(self):
        self.call(self.disable,self.pdev)
        self.call(self.disable,self.pdev)
        live,maps,_,used,_,enabled=self.stats()
        assert not (live or maps or used or enabled)
    def request(self,fn,result,*data):
        self.put(IN,word(*[a&0xffffffff for a in data]))
        assert self.call(fn,IN)==1
        return self.get(IN+result)[0]
    def desc(self,w,h,caps,alpha=0):
        self.put(DESC,word(108,7,h,w)+bytes(88)+word(caps))
        if alpha:
            self.put(DESC+4,word(0x1007))
            self.put(DESC+72,word(32,65,0,32,0xff0000,0xff00,255,alpha))
    def can(self,w=64,h=64,caps=0x4040,different=0,alpha=0):
        self.desc(w,h,caps,alpha)
        return self.request(self.d[7],12,GLOBAL,DESC,different,-1,0)
    def create(self,i,w=64,h=64,caps=0x4040,alpha=0,key=None):
        self.desc(w,h,caps,alpha)
        if key is not None:
            self.put(DESC+4,word(self.get(DESC+4)[0]|0x10000))
            self.put(DESC+64,word(*key))
        l,g=obj(i),obj(i)+64
        self.put(l,word(g,0,caps)+bytes(52))
        self.put(g,bytes(24)+word(h,w)+bytes(44))
        self.put(DESC+128,word(l))
        hr=self.request(self.d[3],16,GLOBAL,DESC,DESC+128,1,-1,0)
        if not hr:
            pitch=(w*self.bpp+63)&~63
            aligned=h+int(self.render and h%2)
            assert self.get(g,2)==(1,pitch*aligned+64*int(self.render))
            assert self.get(g+12)[0]==self.get(DESC+16)[0]==pitch
            assert self.get(l+12)[0]==self.get(g+32)[0]!=0
            assert self.get(g+36,4)==(32,65 if alpha else 64,0,self.bpp*8) and self.get(g+64)[0]==alpha
        else:
            assert self.get(g,4)==(0,0,0,0) and not self.get(l+12)[0]
        return hr
    def destroy(self,i):
        return self.request(self.s[2],8,GLOBAL,obj(i),-1,0)
    def status(self,i,flag=2):
        return self.request(self.s[10],12,GLOBAL,obj(i),flag,-1,0)
    def lock(self,i,area=None,flags=0x4010,base=None):
        hr=self.request(self.s[5],32,GLOBAL,obj(i),int(area is not None),
                        *(area or (0,0,0,0)),-1,-1,0,flags,self.base if base is None else base)
        address=self.get(IN+28)[0]
        if hr: assert not address
        else:
            x,y=(area or (0,0))[:2]
            offset,pitch=self.get(obj(i)+72,2)
            assert address==self.base+offset+y*pitch+x*self.bpp
        return hr,address
    def unlock(self,i):
        return self.request(self.s[6],8,GLOBAL,obj(i),-1,0)
    def set_key(self,i,color,flags=8):
        return self.request(self.s[8],20,GLOBAL,obj(i),flags,color,0,-1,0)
    def blt(self,i,to,src=None,area=None,color=0,rop=0xcc0020,
            flags=0x8000000,clipped=0,key=(0,0)):
        fx=[100,0,rop]+[0]*17+[color,0,0,*key]
        return self.request(self.s[7],152,GLOBAL,obj(i),*to,obj(src) if src is not None else 0,
                            *(area or (0,0,0,0)),flags|(0x400 if src is None else 0x20000),
                            0,*fx,-1,0,clipped,*([0]*12))
    def step(self,elapsed=1):
        return self.control(1,elapsed)

class Callbacks(unittest.TestCase):
    def test_lifecycle(self):
        for b in (2,4):
            h=Hal(b)
            assert h.get(INFO+396,5)==(0,0,0,0,0)
            assert not h.call(h.enable,h.pdev,DD,SURF,PAL)
            assert h.can()==0 and h.can(64,64,0x840)==UNSUPPORTED
            assert h.can(64,64,0x4040,1)==dd(145)
            assert h.can(0,64)==PARAM and h.can(0xffffffff,64)==PARAM
            assert h.can(4096,4096)==NOMEM
            assert h.create(0,1,1)==0 and h.query()==(524288,524224)
            assert h.destroy(0)==0 and h.destroy(0)==LOST
            assert h.query()==(524288,524288)
            for fault in (1,2):
                h.control(4,fault)
                for _ in range(70):
                    assert h.create(0)==NOMEM
                assert h.stats()[:2]==(0,0)
            h.control(4)
            for i in range(8): assert h.create(i)==0
            assert h.create(8)==NOMEM
            saved=h.get(obj(0)+12)[0]
            assert h.destroy(0)==h.create(0)==0
            assert h.get(obj(0)+12)[0]!=saved
            h.put(obj(0)+12,word(saved))
            assert h.status(0)==LOST and h.lock(0)[0]==LOST
            h.close()
            h.begin()
            assert h.status(1)==LOST
            h.close()
    def test_lock_ownership(self):
        h=Hal()
        assert not h.create(0)
        assert h.lock(0,base=0xffffffff)[0]==PARAM
        for flags in (0x30,0x4011,0x800,0x100000):
            assert h.lock(0,flags=flags)[0]==UNSUPPORTED
        h.control(4,3)
        assert h.lock(0)[0]==PARAM and not h.stats()[1]
        h.control(4)
        for r in ((-1,0,5,2),(4,1,4,2),(1,4,5,64+1)):
            assert h.lock(0,r)[0]==RECT
        assert not h.lock(0,(3,5,10,11))[0]
        assert h.status(0,1)==h.lock(0)[0]==h.destroy(0)==LOCKED
        assert h.blt(0,(1,1,3,3))==LOCKED
        h.control(3,78)
        assert h.unlock(0)==h.destroy(0)==LOST
        h.control(3,77)
        assert not h.unlock(0) and h.unlock(0)==dd(584)
        for p in (obj(0)+8,obj(0)+64+8,obj(0)+64+12,obj(0)+64+28,obj(0)+64+48):
            prev=h.get(p)[0]
            h.put(p,word(prev^1))
            assert h.lock(0)[0]==LOST
            h.put(p,word(prev))
        assert not h.lock(0)[0]
        h.close()
    def test_transfer(self):
        for b in (2,4):
            h=Hal(b)
            area=(1,2,32,6)
            assert not h.create(0,32,8) and not h.create(1,65,12)
            assert h.status(0,3)==PARAM
            assert h.blt(0,area,clipped=1)==UNSUPPORTED
            assert h.blt(0,area,1,area,rop=0x330008)==UNSUPPORTED
            assert h.blt(0,area,1,(1,2,33,6))==UNSUPPORTED
            assert h.blt(1,area,0,(-1,2,30,6))==RECT
            if b==2: assert h.blt(0,area,color=0x10000)==PARAM
            assert not h.blt(0,area,color=0x9876)
            assert h.status(0)==h.status(1,1)==h.lock(0)[0]==h.blt(1,area)==BUSY
            assert h.status(1)==0 and h.stats()[2]==1
            assert not h.step() and h.status(0)==0
            assert not h.blt(1,(3,3,34,7),0,area)
            assert h.status(0)==h.status(1)==BUSY
            assert not h.destroy(0)  # bounded wait must finish reading first
            assert not h.blt(1,(4,4,35,8),1,(3,3,34,7))
            hr,p=h.lock(1,flags=0x11)
            assert not hr
            pitch=h.get(obj(1)+76)[0]
            expected=bytearray(pitch*12)
            for y in range(12):
                for x in range(65):
                    if (3<=x<34 and 3<=y<7) or (4<=x<35 and 4<=y<8):
                        off=y*pitch+x*b
                        expected[off:off+b]=(0x9876).to_bytes(b,'little')
            assert h.uc.mem_read(p,len(expected))==expected
            assert not h.unlock(1) and not h.destroy(1)
            h.close()
    def test_source_keys(self):
        for b in (2,4):
            h=Hal(b)
            key=0xf81f if b==2 else 0xff00ff
            out_of_range=0x10000 if b==2 else 0x1000000
            mask=out_of_range-1
            assert h.create(0,key=(key,key+1))==UNSUPPORTED
            assert not h.create(0,17,11,key=(key,key)) and not h.create(1,21,12)
            assert h.set_key(0,key,9)==h.set_key(0,key,2)==UNSUPPORTED
            assert h.set_key(0,out_of_range)==UNSUPPORTED
            assert h.blt(0,(0,0,2,2),1,(0,0,2,2),flags=0x8000)==dd(400)
            assert h.blt(1,(0,0,2,2),0,(0,0,2,2),flags=0x18000)==UNSUPPORTED
            for pair in ((key,key+1),(out_of_range,out_of_range)):
                assert h.blt(1,(0,0,2,2),0,(0,0,2,2),flags=0x10000,key=pair)==UNSUPPORTED
            def write(i,w,ht):
                pitch=h.get(obj(i)+76)[0]
                data=bytearray(b'\xaf'*pitch*ht)
                for y in range(ht):
                    for x in range(w):
                        pos=y*pitch+x*b
                        pixel=(key if (x+y)%3==0 else (y*w+x+i*500))
                        if b==4: pixel|=((0x85+7*x+y)&255)<<24
                        data[pos:pos+b]=pixel.to_bytes(b,'little')
                hr,p=h.lock(i,flags=0x20)
                assert not hr and h.set_key(i,key)==LOCKED
                h.put(p,bytes(data))
                assert not h.unlock(i)
                return data,pitch
            source,sp=write(0,17,11)
            dest,dp=write(1,21,12)
            def compare(i,data,pitch,dst,src,k):
                left,top,right,bottom=dst
                expected=bytearray(data)
                for y in range(bottom-top):
                    for x in range(right-left):
                        start=(y+src[1])*sp+(x+src[0])*b
                        pixel=source[start:start+b]
                        if int.from_bytes(pixel,'little')&mask!=k:
                            off=(y+top)*pitch+(x+left)*b
                            expected[off:off+b]=pixel
                assert not h.step()
                hr,p=h.lock(i)
                assert not hr and h.uc.mem_read(p,len(data))==expected
                assert not h.unlock(i)
                return expected
            to,fr=(3,2,18,11),(1,0,16,9)
            assert not h.blt(1,to,0,fr,flags=0x8000)
            assert not h.set_key(0,0)
            dest=compare(1,dest,dp,to,fr,key)
            assert not h.blt(1,to,0,fr,flags=0x10000,key=(key,key))
            compare(1,dest,dp,to,fr,key)
            # An overlapping copy reads the unmodified source. Override
            # leaves the previously stored zero key in force.
            to,fr=(1,2,17,11),(0,0,16,9)
            assert not h.blt(0,to,0,fr,flags=0x8000)
            source=compare(0,source,sp,to,fr,0)
            assert not h.blt(0,fr,0,to,flags=0x10000,key=(key,key))
            compare(0,source,sp,fr,to,key)
            assert not h.destroy(0) and not h.create(0,17,11)
            assert h.blt(1,to,0,fr,flags=0x8000)==dd(400)
            h.close()
    def test_disable_after_grant_loss(self):
        # A receipt unpin must prevent new work without hiding the owner
        # from teardown. Keep mappings pinned across an uncertain stop.
        h=Hal()
        assert not h.create(0) and not h.create(1)
        assert not h.lock(1)[0] and not h.blt(0,(0,0,2,2))
        assert h.control(11)==1
        assert h.status(0)==LOST
        h.control(4,6)
        h.call(h.disable,h.pdev)
        assert h.stats()==(2,1,1,32768,1,0)
        assert not h.call(h.enable,h.pdev,DD,SURF,PAL)
        h.control(4)
        h.close()
        assert h.control(12)==1 and not h.call(h.enable,h.pdev,DD,SURF,PAL)

    def test_faults(self):
        for fault,elapsed in ((0,50),(5,1)):
            h=Hal()
            assert not h.create(0)
            h.control(4,4)
            assert h.blt(0,(0,0,2,2))==BUSY and h.stats()[2]==0
            h.control(4,fault)
            assert not h.blt(0,(0,0,2,2),color=0x1234)
            assert h.step(elapsed)==h.lock(0)[0]==h.destroy(0)==LOST
            assert h.stats()[4]==1
            h.close()
            assert not h.call(h.enable,h.pdev,DD,SURF,PAL)
        h=Hal()
        assert not h.create(0) and not h.blt(0,(0,0,2,2))
        h.control(4,6)
        h.call(h.disable,h.pdev)
        assert h.stats()==(1,0,1,16384,1,0) # unconfirmed stop: no reuse
        assert h.step()==LOST
        h.control(4)
        h.close()

if __name__=='__main__': unittest.main(verbosity=2)

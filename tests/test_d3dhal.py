"""Call the compiled NT x86 callback tables using modeled runtime objects.
No XP runtime, registers or GPU involved. The render owner models fences only.
"""
from uuid import UUID
from struct import pack, unpack_from
import unittest
from test_driver import IN, OUT, MEM, word
from test_hal import Hal, INFO, GLOBAL, LOCAL, obj, dd, LOST, LOCKED, BUSY, PARAM, NOMEM, UNSUPPORTED
from test_eu import inputs, kernels, run_vs, run_ps, texture_sampler

TABLE=MEM+0x4000
GUIDS=['7bf06990-8794-11d0-9139-080036d2ef02','0ba584e1-70b6-11d0-889d-00aa00bbb76a',
       'ddf41230-ec0a-11d0-a9b6-00aa00c0993e']
RT=0x6040
TEX=0x5000
TEX_RT=TEX|0x2000
MISC2='406b2f00-3e5a-11d1-b640-00aa00a1f96a'
def tss(*pairs):
    return op(25,len(pairs),*[v for k,val in pairs for v in (k<<16,val)])
INVALID=dd(130)
UNPARSED=dd(3000)
def op(code,count,*words):
    return pack('<BBH',code,0,count)+word(*words)
def state(*pairs):
    return op(8,len(pairs),*[v for pair in pairs for v in pair])
TSTART=state((7,0),(22,1),(137,0))+op(47,1,0x142)+op(50,1,0,24)
TTRI=op(52,1,4,0,1)
TVERTS=b''.join(pack('<fffIff',x,y,.5,0x80402010,u,v) for x,y,u,v in
                 ((-.5,-.5,0.,1.),(.5,-.5,1.,1.),(0.,.5,.5,0.)))
STATES=state((7,0),(22,1),(137,0))+op(25,2,0x10000,2,0x20000,0)
CLEAR=op(42,0,9,0xff123456,0,0)
TRI=op(50,1,0,16)+op(52,1,4,0,1)
VERTS=b''.join(pack('<fffI',x,y,.5,c) for x,y,c in
                 ((-.5,-.5,0xffff0000),(.5,-.5,0xff00ff00),(0.,.5,0xff0000ff)))

class D3D(Hal):
    def __init__(self):
        super().__init__(render=True)
        assert self.get(INFO+400)[0]==12 and self.get(INFO+404)[0]==0
        assert self.get(INFO+84)[0]&1==0  # no DDCAPS_3D claim
        self.gdi=self.get(INFO+396)[0]
        self.cb,self.cb2,self.cb3=(self.get_table(g,n) for g,n in zip(GUIDS,(140,28,24)))
        self.misc=self.get_table(MISC2,24)
        assert self.misc[:3]==(24,10,0) and self.misc[3] and not self.misc[4] and self.misc[5]
        assert self.cb==self.get(self.get(INFO+408)[0],35)
        assert self.cb[:1]==(140,) and all(self.cb[1:4]) and not any(self.cb[4:])
        assert self.cb2[:2]==(28,1) and self.cb2[2] and not any(self.cb2[3:])
        assert self.cb3[:2]==(24,13) and self.cb3[2] and not self.cb3[3] and all(self.cb3[4:])
    def info_for(self,g,n):
        self.put(TABLE,b'\xcc'*256)
        self.put(IN,word(self.pdev,44,0)+UUID(g).bytes_le+word(n,TABLE,-1&0xffffffff,0))
        assert self.call(self.gdi,IN)==1
        return self.get(IN+36,2)
    def get_table(self,g,n):
        assert self.info_for(g,n)==(n,0)
        assert self.get(TABLE+n)[0]==0xcccccccc
        return self.get(TABLE,n//4)
    def snap(self,kind,data):
        self.put(OUT,word(len(data))+data)
        token=self.control(5,kind)
        assert token==0x90000000+kind
        return token
    def summary(self):
        assert self.control(6)
        n,p,k,bad=self.get(OUT,4)
        assert not bad
        return n,p,k
    def plan(self,i):
        ptr=self.control(7,i)
        assert ptr
        job=self.control(8,i)
        engine,addr,seq,epoch,n=self.get(job,5)
        assert epoch==1 and seq
        if self.get(ptr)[0]==3:
            assert engine==2 and n==12 and self.get(job+52,4)==(0x13004002,addr|4,seq,epoch)
            return self.get(job+20,8)
        if self.get(ptr)[0]==2:
            assert engine==2 and n==10 and self.get(job+44,4)==(0x13004002,addr|4,seq,epoch)
            return self.get(job+20,6)
        assert engine==1 and n==2
        assert self.get(ptr)[0]==1
        ptr+=4
        page=bytes(self.uc.mem_read(ptr,4096))
        base,count=self.get(ptr+4464,2)
        assert count in (90,92)
        cmds=self.get(ptr+4096,count)
        stride=cmds[74]&0xfff
        assert stride in ((24,28) if count==92 else (16,20))
        screen=stride in (20,28)
        assert cmds[25] in ((0,) if screen else (0,2,6))
        assert cmds[27]==(base+0x201 if cmds[25] else 1)
        nv=cmds[-5]
        off=0x600 if nv==3 and cmds[75]==base+0x600 else 0x800
        if nv==3 and off==0x800: assert any(page[0x600:0x700])
        assert nv and nv%3==0 and stride*nv<=2048
        assert cmds[75:77]==(base+off,base+off+stride*nv-1)
        assert not any(page[0x800 if off==0x600 else off+nv*stride:])
        assert cmds[32]==0x300 and cmds[66]==0x440
        assert self.get(job+20,2)==(0x18800000,base+4096)
        assert self.control(9,i)==1
        assert self.uc.mem_read(OUT,4096)==page
        batch=self.get(OUT+4096,159+count)
        assert batch[40:47]==(0x79160000,0,0x7a000003,0x100002,0,0,0)
        assert batch[-6:-4]==(0x7a000003,0x11450a1)
        k=batch.index(0x782f0000)
        assert batch[k+1]==(0x740 if count==92 else 0)
        assert batch[-4:]==(addr,seq,epoch,0x05000000)
        n=len(batch)*4
        assert self.uc.mem_read(OUT+4096+n,8192-n)==bytes(8192-n)
        return page,cmds,base
    def register(self,i,handle,local=LOCAL,flags=0,levels=1):
        more=obj(i)+160
        self.put(more,word(levels,0,0,0,0,0,handle))
        self.put(obj(i)+32,word(more))
        return self.request(self.misc[3],12,flags,local,obj(i),-1)
    def free_local(self,local=LOCAL):
        return self.request(self.misc[5],8,0,local,-1)
    def textured(self,c,cmd,vb=TVERTS):
        return self.draw(c,cmd,vb,flags=1,fvf=0x142,stride=24,count=len(vb)//24)
    def ctx(self,i=0,z=0,pid=77,rc=1,local=LOCAL):
        self.put(IN,word(local,obj(i),z,pid,0,0xffffffff))
        assert self.call(self.cb[1],IN)==rc
        return self.get(IN+16,2)
    def new(self,i=0):
        assert not self.create(i,caps=RT)
        c,hr=self.ctx(i)
        assert not hr and c
        return c
    def end_context(self,c,rc=1):
        self.put(IN,word(c,0xffffffff))
        assert self.call(self.cb[2],IN)==rc
        return self.get(IN+4)[0]
    def target(self,c,i,z=0):
        return self.request(self.cb2[2],12,c,obj(i),z,-1)
    def validate(self,c):
        hr=self.request(self.cb3[4],16,c,0,0,-1,-1)
        return hr,self.get(IN+12)[0]
    def clear(self,c,color=0xff123456,rects=(),flags=1,depth=0):
        token=self.snap(4,b''.join(pack('<4i',*r) for r in rects)) if rects else 0
        return self.request(self.cb3[2],28,c,flags,color,depth,0,token,len(rects),-1)
    def draw(self,c,cmd,vb=VERTS,flags=0,rc=1,**changes):
        # Offsets in bytes. Vertex *length* is a count, never a byte size.
        ct=self.snap(1,b'HEAD'+cmd)
        vt=self.snap(3 if flags&1 else 2,b'PADDING!'+vb) if vb else 0
        params=dict(ctx=c,flags=flags,fvf=0x42,token=ct,offset=4,size=len(cmd),
                    vertex=vt,voff=8,count=len(vb)//16,reqv=0,reqc=0,rs=0,stride=16,err=0xffffffff)
        assert set(changes)<=set(params)
        params.update(changes)
        self.put(IN,word(*params.values()))
        assert self.call(self.cb3[5],IN)==rc
        return self.get(IN+48,2)

class Driver3D(unittest.TestCase):
    def test_tables(self):
        d=D3D()
        for g,n in zip(GUIDS,(140,28,24)):
            assert d.info_for(g,n-1)==(n,dd(690))
            assert d.uc.mem_read(TABLE,256)==b'\xcc'*256
            assert d.info_for(g,n+1)==(n,0)
            assert d.get(TABLE+n)[0]==0xcccccccc
        assert d.info_for(GUIDS[2][:-1]+'a',24)==(0,dd(40))
        d.close()
    def test_info2(self):
        d=D3D()
        guid=UUID('f828169c-a8e8-11d2-a1f2-00a0c983eaf6').bytes_le
        def query(kind,n,index=0,magic=0xffffffff,outer=0):
            original=word(0xabcd,magic,kind,n,index,0x900)+b'\xcc'*48
            d.put(TABLE,original)
            d.put(IN,word(d.pdev,44,0)+guid+word(outer,TABLE,0xcccccccc,1))
            assert d.call(d.gdi,IN)==1
            size,hr=d.get(IN+36,2)
            actual=bytes(d.uc.mem_read(TABLE,len(original)))
            assert actual[:16]==original[:16] and actual[size:]==original[size:]
            return size,hr
        for kind in (1,16,35,0xffffffff):
            assert query(kind,128)==(0,dd(40))
        assert query(2,24,magic=480)==(0,dd(40))
        assert query(2,23,outer=0xffffffff)==(0,dd(690))
        assert query(4,24,0x900)==(24,0)
        assert query(4,24,0x800)==(24,0)
        assert query(4,24,0xffff)==(0,UNSUPPORTED)
        assert query(2,24,outer=1)==(24,0)
        assert d.get(TABLE+16,2)==(3,0x900)
        assert query(3,51,0)==(0,dd(690))
        for i in range(2):
            assert query(3,52,i)==(52,0)
            assert d.get(TABLE+16,9)==(i,32,0x200000,22-i,0,9 if i else 0x4009,0,0,0)
        assert query(3,52,2)==(52,0)
        assert d.get(TABLE+16,9)==(2,32,0x200000,80,0,0xc0,0,0,0)
        assert query(3,52,3)==(0,PARAM)
        d.put(IN,word(d.pdev,8,0)+guid+word(0,TABLE,0xcccccccc,1))
        assert d.call(d.gdi,IN)==0 and d.get(IN+36,2)==(0xcccccccc,1)
        d.close()
    def test_format_contract_and_dx_version(self):
        from test_hal import DESC
        from test_owner import Board
        guid=UUID('f828169c-a8e8-11d2-a1f2-00a0c983eaf6').bytes_le
        # Independent contract mapping: FourCC -> (ops, allowed_caps, rejected_caps, pf_tuple)
        contract={
            22: (0x4009,(TEX,RT,TEX_RT,0x4040),(),(32,0x40,0,32,0xff0000,0xff00,0xff,0)),
            21: (0x0009,(TEX,RT,TEX_RT),(0x4040,),(32,0x41,0,32,0xff0000,0xff00,0xff,0xff000000)),
            80: (0x00c0,(0x24000,),(),(32,0x400,0,16,0,0xffff,0,0)),
        }
        def info2(d,kind,n,index=0):
            original=word(0xabcd,0xffffffff,kind,n,index,0x900)+b'\xcc'*48
            d.put(TABLE,original)
            d.put(IN,word(d.pdev,44,0)+guid+word(0,TABLE,0xcccccccc,1))
            assert d.call(d.gdi,IN)==1
            size,hr=d.get(IN+36,2)
            actual=bytes(d.uc.mem_read(TABLE,len(original)))
            assert actual[:16]==original[:16] and actual[size:]==original[size:]
            return size,hr
        def probe_create(d,i,caps,pf):
            d.desc(32,16,caps)
            d.put(DESC+4,word(0x1007))
            d.put(DESC+72,word(*pf))
            can_hr=d.request(d.d[7],12,GLOBAL,DESC,1,-1,0)
            l,g=obj(i),obj(i)+64
            d.put(l,word(g,0,caps)+bytes(52))
            d.put(g,bytes(24)+word(16,32)+bytes(44))
            d.put(DESC+128,word(l))
            cr_hr=d.request(d.d[3],16,GLOBAL,DESC,DESC+128,1,-1,0)
            assert can_hr==cr_hr
            if cr_hr:
                assert not d.get(g+32)[0] and not d.get(l+12)[0]
            return cr_hr
        for cls,expected_queries in ((D3D,0),(Board,1)):
            d=cls()
            assert d.get(INFO+84)[0]&1==0  # DDCAPS_3D remains undeclared
            assert info2(d,2,24)==(24,0)
            assert d.get(TABLE+16,1)==(3,)
            raw_enum={}
            for idx in range(3):
                assert info2(d,3,52,idx)==(52,0)
                fields=d.get(TABLE+16,9)
                assert fields[0]==idx and fields[1:3]==(32,0x200000) and fields[4]==0 and fields[6:]==(0,0,0)
                fourcc,ops=fields[3],fields[5]
                assert fourcc in contract and ops==contract[fourcc][0]
                raw_enum[fourcc]=fields[1:9]
                _,allowed,rejected,pf=contract[fourcc]
                for caps in allowed:
                    assert probe_create(d,0,caps,pf)==0
                    assert d.stats()[0]==1 and d.stats()[3]>0
                    assert not d.destroy(0)
                    assert d.stats()[0]==0 and d.stats()[3]==0
                for caps in rejected:
                    assert probe_create(d,0,caps,pf)==dd(145)
                    assert d.stats()[0]==0 and d.stats()[3]==0
            # Raw enumerated DDPF_D3DFORMAT must never be accepted as a surface description.
            for fourcc,enum_pf in raw_enum.items():
                for caps in (TEX,RT,0x4040,0x24000):
                    assert probe_create(d,0,caps,enum_pf)==dd(145)
                    assert d.stats()[0]==0 and d.stats()[3]==0
            # Mismatched alpha masks and bad RGB pixel formats.
            bad_pfs=(
                (32,0x41,0,32,0xff0000,0xff00,0xff,0),
                (32,0x41,0,32,0xff0000,0xff00,0xff,0x000000ff),
                (32,0x41,0,32,0xff0000,0xff00,0xff,0x7f000000),
                (32,0x41,0,32,0xff0000,0xff00,0xff,0x80000000),
                (32,0x40,0,32,0xff0000,0xff00,0xff,0xff000000),
                (32,0x40,0,32,0x0000ff,0x00ff00,0xff0000,0),
                (32,0x40,22,32,0xff0000,0xff00,0xff,0),
                (32,0x41,21,32,0xff0000,0xff00,0xff,0xff000000),
                (32,0x40,0,16,0xf800,0x07e0,0x001f,0),
            )
            for caps in (TEX,RT,0x4040):
                for bad in bad_pfs:
                    assert probe_create(d,0,caps,bad)==dd(145)
                    assert d.stats()[0]==0 and d.stats()[3]==0
                valid_pf=contract[22][3]
                assert probe_create(d,0,caps,valid_pf)==0
                assert d.stats()[0]==1 and not d.destroy(0)
                assert d.stats()[0]==0 and d.stats()[3]==0
            # Interleaved DX_VERSION notifications must not pollute enumeration or callbacks.
            for ver in (0x700,0x600,0x900,0x901,0x800,0,0xffff,0x700):
                want=(24,0) if ver in (0x700,0x800,0x900) else (0,UNSUPPORTED)
                assert info2(d,4,24,ver)==want
                assert info2(d,2,24)==(24,0) and d.get(TABLE+16,1)==(3,)
                for idx,(fourcc,(ops,*_)) in enumerate(((22,contract[22]),(21,contract[21]),(80,contract[80]))):
                    assert info2(d,3,52,idx)==(52,0)
                    assert d.get(TABLE+16,9)==(idx,32,0x200000,fourcc,0,ops,0,0,0)
                assert info2(d,33,20)==(20,0) and d.get(TABLE+16,1)==(expected_queries,)
                if expected_queries:
                    assert info2(d,34,20,0)==(20,0) and d.get(TABLE+16,1)==(8,)
                else:
                    assert info2(d,34,20,0)==(0,PARAM)
                for forbidden in (1,16,35):
                    assert info2(d,forbidden,32)==(0,dd(40))
                assert d.query() and d.get(INFO+84)[0]&1==0
                assert d.get_table(GUIDS[0],140)==d.cb
                assert d.get_table(MISC2,24)==d.misc
                assert probe_create(d,0,TEX,contract[21][3])==0
                assert not d.destroy(0) and d.stats()[0]==0 and d.stats()[3]==0
            d.close()
    def test_context(self):
        d=D3D()
        assert not d.create(0) and d.ctx()==(0,PARAM)
        assert not d.create(1,caps=RT)
        assert d.ctx(1,pid=1)==(0,INVALID) and d.ctx(1,obj(0))==(0,UNSUPPORTED)
        contexts=[d.ctx(1)[0] for _ in range(4)]
        assert len(set(contexts))==4 and all(contexts)
        assert d.ctx(1,rc=0x201)==(0,0x8007000e)
        assert d.destroy(1)==LOCKED
        for c in contexts[1:]: assert not d.end_context(c)
        c=contexts[0]
        assert not d.create(2,45,47,RT)
        assert d.target(c,0)==PARAM and d.target(c,2,obj(0))==UNSUPPORTED
        assert d.destroy(1)==LOCKED and not d.target(c,2)
        assert not d.destroy(1) and d.destroy(2)==LOCKED
        assert not d.clear(c)
        assert d.plan(0)[3]==(47<<16|45)
        assert not d.step()
        d.control(3,92)
        assert d.end_context(c,0x200)==INVALID
        assert d.request(d.cb[3],4,77,0)==INVALID
        d.control(3,77)
        assert not d.request(d.cb[3],4,77,0)
        assert d.draw(c,TRI,rc=0x200)[0]==INVALID
        c2,hr=d.ctx(2)
        assert not hr and c2!=c
        d.close()
        d.begin()
        assert d.end_context(c2,0x200)==INVALID
        d.close()
    def test_plan(self):
        d=D3D()
        c=d.new()
        assert d.validate(c)==(UNSUPPORTED,0)
        assert d.draw(c,STATES,b'')==(0,0) and d.validate(c)==(0,1)
        assert d.summary()==(0,0,0)
        assert d.draw(c,CLEAR+TRI,flags=1)==(0,0)
        assert d.lock(0)[0]==BUSY and d.draw(c,TRI)[0]==BUSY
        assert d.summary()==(2,1,2)
        fill=d.plan(0)
        page,cmds,base=d.plan(1)
        assert fill==(0x54300004,0x03f00100,0,0x400040,0x106000,0xff123456)
        assert unpack_from('<I',page,0x44)[0]==fill[4]!=base
        vs,ps=kernels(page)
        coeff,vertices=inputs(page)
        assert run_vs(vs,coeff,vertices[:2])==((-.5,-.5,.5,1.,.5,-.5,.5,1.),
                                                 (1.,0.,0.,1.,0.,1.,0.,1.))
        assert len(ps)==80 and cmds[83:]==(0x7b000005,4,3,0,1,0,0)
        assert not d.step() and d.summary()==(2,0,0)
        assert not d.clear(c,rects=[(3,2,7,8),(0,0,1,1)])
        assert d.plan(0)[2:4]==(0x20003,0x80007) and d.plan(1)[3]==0x10001
        assert not d.step()
        assert d.clear(c,flags=3)==UNSUPPORTED
        assert d.clear(c,rects=[(1,2,3,4),(3,2,1,0)])==PARAM
        assert not d.lock(0)[0] and d.draw(c,TRI)[0]==LOCKED
        assert not d.unlock(0)
        assert not d.end_context(c) and not d.destroy(0)
        d.close()
    def test_indexed_strips_fans(self):
        d=D3D()
        c=d.new()
        vertices=b''.join(pack('<fffI',i*.1,.25,.5,0xffabcdef) for i in range(10))
        strip=op(20,3)+pack('<6H',0,1,3,6,4,5)
        fan=op(22,3)+pack('<6H',4,3,0,1,2,5)
        want=[(1,3,6),(3,4,6),(6,4,5),(4,5,7),(5,6,7),(6,9,7)]
        header=STATES+op(47,1,0x42)+op(56,1,0)
        assert d.draw(c,header+strip+fan,vertices)==(0,0)
        assert d.summary()==(2,2,2)
        for i,ids in enumerate(want):
            page,cmds,_=d.plan(i//3)
            for j,index in enumerate(ids):
                pos=0x800+16*(3*(i%3)+j)
                assert page[pos:pos+16]==vertices[16*index:16*index+12]+bytes.fromhex('abcdefff')
            assert cmds[84:86]==(4,9)
        assert not d.step()
        assert d.draw(c,strip+fan,vertices[:-16])==(PARAM,4+len(strip))
        assert d.draw(c,strip+op(56,1,99),vertices)==(UNPARSED,4+len(strip))
        assert d.summary()==(2,0,0)
        assert d.draw(c,op(47,1,0),b'')==(0,0)
        assert d.draw(c,TRI)[0]==PARAM
        assert d.draw(c,op(47,1,0x42)+TRI)==(0,0)
        d.close()
    def test_bounds(self):
        d=D3D()
        c=d.new()
        for args in [dict(offset=0xfffffffe),dict(size=len(TRI)+1),dict(voff=0xfffffff1),
                     dict(count=48),dict(count=0xffffffff),dict(stride=0),dict(stride=20),
                     dict(token=0),dict(token=0x77777777),dict(vertex=0x90000001),
                     dict(vertex=0xfffffffe),dict(vertex=0x90000003),dict(size=0)]:
            assert d.draw(c,TRI,**args)[0]==PARAM,args
        assert d.draw(c,TRI,flags=2)[0]==UNSUPPORTED
        assert d.draw(c,TRI,fvf=0x44)[0]==PARAM  # XYZ stride with XYZRHW
        assert d.draw(c,TRI,fvf=0x46)[0]==UNSUPPORTED
        assert d.draw(c,STATES+TRI,count=2)==(PARAM,4+len(STATES)+12)
        assert d.draw(c,STATES+op(255,1))==(UNPARSED,4+len(STATES))
        assert d.draw(c,STATES+TRI[:-1])==(PARAM,4+len(STATES)+12)
        assert d.draw(c,STATES+TRI*17)[0]==0x8007000e
        assert d.validate(c)==(UNSUPPORTED,0) and d.summary()==(0,0,0)
        assert d.draw(c,STATES+TRI,flags=0x3d)==(0,0)
        d.close()
    def test_transaction(self):
        d=D3D()
        c=d.new()
        # A clear and an otherwise valid first draw may not slip through.
        seq=STATES+CLEAR+TRI+state((7,1))+TRI
        assert d.draw(c,seq)==(UNSUPPORTED,4+len(seq)-16)
        assert d.validate(c)==(UNSUPPORTED,0) and d.summary()==(0,0,0)
        for fault,error in ((7,NOMEM),(8,NOMEM),(9,BUSY)):
            d.control(4,fault)
            assert d.draw(c,STATES+CLEAR+TRI*2)[0]==error
            assert d.summary()==(0,0,0) and d.validate(c)==(UNSUPPORTED,0)
        d.control(4)
        assert d.draw(c,STATES+TRI+state((22,2))+TRI)==(0,0)
        a,b=d.plan(0),d.plan(1)
        assert a[2]!=b[2] and a[1][38]==0x10000 and b[1][38]==0x20000
        assert not d.step() and d.summary()==(2,0,0)
        assert d.draw(c,TRI*16)==(0,0)
        assert len({d.plan(i)[2] for i in range(16)})==16
        assert not d.step() and d.summary()==(18,0,0)
        assert d.draw(c,TRI)==(0,0) and d.step(50)==LOST
        assert d.summary()==(19,1,1) and d.lock(0)[0]==LOST
        d.close()
        assert d.summary()==(19,0,0)
    def test_argb(self):
        d=D3D()
        assert d.can(caps=RT,different=1,alpha=0xff000000)==0
        assert d.can(caps=RT,different=1,alpha=0x80000000)==dd(145)
        assert not d.create(0,caps=RT,alpha=0xff000000) and not d.create(1)
        assert d.blt(1,(0,0,3,3),0,(0,0,3,3))==dd(145)
        c,hr=d.ctx()
        assert not hr
        assert d.draw(c,STATES+CLEAR+TRI)==(0,0)
        assert d.plan(0)[5]==0xff123456
        assert not d.step()
        d.close()

    def test_target_switch(self):
        d=D3D()
        c=d.new()
        assert not d.register(0,11)
        assert not d.create(1,37,21,TEX_RT) and not d.register(1,12)
        assert not d.create(2,16,32,RT) and not d.register(2,13)
        vp=op(28,1,1,3,4,5)
        switch=op(85,1,0,12)+op(86,1,0)
        seq=STATES+vp+CLEAR+switch+CLEAR+TRI+op(41,1,13,0)+CLEAR+TRI
        assert d.draw(c,seq)==(0,0) and d.summary()==(5,2,5)
        a,b,e=[d.plan(i) for i in (0,1,3)]
        assert a[2:4]==(0x30001,0x80005) and b[2:4]==(0,21<<16|37)
        assert e[2:4]==(0,32<<16|16) and len({a[4],b[4],e[4]})==3
        for i,fill in ((2,b),(4,e)):
            page,_,_=d.plan(i)
            assert unpack_from('<I',page,0x44)[0]==fill[4]
            assert unpack_from('<II',page,0x120)==(0,fill[3]-0x10001)
        assert all(d.lock(i)[0]==BUSY for i in (0,1,2))
        assert not d.step() and not d.destroy(0) and d.destroy(2)==LOCKED
        assert not d.clear(c) and d.plan(0)==e and not d.step()
        assert d.draw(c,switch,b'')==(0,0)
        assert not d.destroy(2) and d.destroy(1)==LOCKED
        assert not d.clear(c) and d.plan(0)==b
        assert not d.end_context(c) and d.lock(1)[0]==BUSY
        assert not d.step() and not d.destroy(1)
        d.close()
    def test_target_errors(self):
        d=D3D()
        c=d.new()
        assert not d.create(1,20,23,TEX_RT) and not d.register(1,71)
        assert not d.create(2,32,48,TEX) and not d.register(2,72)
        alt=LOCAL+64
        d.put(alt,word(GLOBAL))
        assert not d.create(3,caps=RT) and not d.register(3,73,alt)
        switch=op(41,1,71,0)
        for cmd,hr in ((op(85,1,1,71),UNPARSED),(op(85,1,0,0),INVALID),
                       (op(41,1,72,0),INVALID),(op(41,1,71,72),INVALID),
                       (op(41,1,73,0),INVALID),(op(86,1,72),INVALID),
                       (op(85,2,0,71),PARAM),(op(28,1,0,0,21,24),PARAM)):
            assert d.draw(c,switch+CLEAR+cmd,b'')==(hr,4+len(switch+CLEAR))
            assert d.summary()==(0,0,0) and d.destroy(0)==LOCKED
        assert not d.lock(1)[0] and d.draw(c,switch,b'')==(LOCKED,4)
        assert not d.unlock(1)
        seq=TSTART+switch+tss((0,71))+TTRI
        assert d.textured(c,seq)==(INVALID,4+len(seq)-len(TTRI))
        for fault,error in ((7,NOMEM),(9,BUSY)):
            d.control(4,fault)
            assert d.draw(c,STATES+CLEAR+switch+TRI)[0]==error
            assert d.summary()==(0,0,0) and d.destroy(0)==LOCKED
        d.control(4)
        assert not d.destroy(1)
        assert not d.clear(c) and d.plan(0)[3]==0x400040
        d.close()
    def test_render_to_texture(self):
        d=D3D()
        c=d.new()
        assert not d.register(0,91)
        assert not d.create(1,20,24,TEX_RT) and not d.register(1,92)
        seq=op(85,1,0,92)+CLEAR+op(85,1,0,91)+TSTART+tss((0,92))+TTRI
        assert d.textured(c,seq)==(0,0)
        fill=d.plan(0)
        page,_,_=d.plan(1)
        assert unpack_from('<I',page,0x704)[0]==fill[4]!=unpack_from('<I',page,0x44)[0]
        assert d.lock(0)[0]==d.lock(1)[0]==BUSY
        assert not d.step() and not d.destroy(1) and d.destroy(0)==LOCKED
        d.close()
    def test_texture_bindings(self):
        d=D3D()
        c=d.new()
        other=LOCAL+64
        d.put(other,word(GLOBAL))
        assert not d.create(1,15,63,TEX,0xff000000)
        assert not d.create(2,15,63,TEX)
        assert not d.create(3,caps=RT)
        assert not d.register(0,3) and not d.register(3,3,other)
        assert d.ctx(3)==(0,INVALID)
        c2,hr=d.ctx(3,local=other)
        assert not hr and c2
        assert d.register(1,0)==PARAM
        assert d.register(1,5,levels=2)==UNSUPPORTED
        assert d.register(1,5,flags=1)==UNSUPPORTED
        assert not d.register(1,5) and not d.register(1,5)
        assert d.register(1,6)==INVALID
        assert d.register(2,5)==INVALID
        op5=tss((0,5))
        assert d.textured(c2,TSTART+op5+TTRI)[0]==INVALID
        assert not d.register(2,5,other)
        assert d.textured(c,TSTART+op5+TTRI)==(0,0)
        page,cmds,base=d.plan(0)
        address=unpack_from('<I',page,0x704)[0]
        assert address and address!=base
        assert len(cmds)==92 and cmds[67]==0x08080000 and cmds[83]==0x02850010
        assert d.lock(1)[0]==BUSY
        assert not d.lock(2)[0] and not d.unlock(2)
        assert not d.step()
        assert d.textured(c2,TSTART+op5+TTRI)==(0,0)
        page2,_,_=d.plan(0)
        assert unpack_from('<I',page2,0x704)[0]!=address
        assert not d.step() and not d.free_local(other)
        assert d.end_context(c2,0x200)==INVALID
        assert d.validate(c)==(0,1)
        assert not d.destroy(1) and not d.register(2,5)
        # Same numeric handle reused. No stale texture binding in c.
        assert d.validate(c)==(UNSUPPORTED,0) and d.textured(c,TTRI)[0]==UNSUPPORTED
        assert d.textured(c,state((1,5))+TTRI)==(0,0)
        assert not d.free_local() and d.lock(2)[0]==BUSY
        assert not d.step() and not d.destroy(2) and not d.destroy(0)
        d.close()
    def test_texture_lifetime(self):
        d=D3D()
        c=d.new()
        assert d.can(caps=TEX|0x40)==UNSUPPORTED and d.can(caps=TEX)==0
        assert not d.create(1,2,2,TEX,0xff000000) and not d.register(1,123)
        assert not d.create(2,2,2,TEX_RT) and not d.register(2,124)
        assert not d.create(3,2,2,TEX) and not d.register(3,125)
        a=tss((0,123),(1,4),(2,2),(3,0),(13,3),(14,3),(16,1),(17,1))
        b=tss((0,124),(4,4),(13,1),(14,1))
        hr,addr=d.lock(1)
        assert not hr
        d.put(addr,word(0x40802010,0x800040ff))
        d.put(addr+64,word(0xc0aa55ff,0xff00ffff))
        memory=bytes(d.uc.mem_read(addr,192))
        assert d.textured(c,TSTART+a+TTRI)[0]==LOCKED and d.summary()==(0,0,0)
        assert not d.unlock(1) and not d.lock(2)[0]
        mixed=TSTART+a+TTRI+b+TTRI
        assert d.textured(c,mixed)[0]==LOCKED and d.summary()==(0,0,0)
        assert not d.unlock(2)
        d.control(4,9)
        assert d.textured(c,mixed)[0]==BUSY and d.summary()==(0,0,0)
        d.control(4)
        assert d.textured(c,mixed)==(0,0)
        assert d.lock(1)[0]==d.lock(2)[0]==BUSY
        assert not d.lock(3)[0] and not d.unlock(3)
        first,second=d.plan(0)[0],d.plan(1)[0]
        assert first[0x700:0x704]!=second[0x700:0x704]
        assert unpack_from('<ff',first,0x610)==(0.,1.)
        assert unpack_from('<ff',first,0x628)==(1.,1.)
        assert unpack_from('<ff',first,0x640)==(.5,0.)
        # The alpha route uses different PS programs. Decode and execute
        # both on the same four sample positions in an independent model.
        grad=(0.,0.,0.,.5)*4+(1.,0.,0.,0.,0.,1.,0.,0.)
        for page in (first,second):
            result=run_ps(page[0x440:0x500],grad,(.25,.75,.25,.75)*2,(.25,.25,.75,.75)*2,
                          texture_sampler(page,memory,False))
            assert result[0][:3]==(64/255,16/255,8/255)
            assert result[0][3]==(64/255 if page==first else .5)
            assert result[3][:3]==(0,.5,.5) and result[:4]==result[4:]
        assert not d.step()
        assert not d.target(c,2)
        assert d.textured(c,TTRI)[0]==INVALID
        assert not d.target(c,0)
        assert d.textured(c,TTRI)==(0,0)
        assert not d.destroy(2) and d.summary()==(3,0,0)
        d.close()

    def test_render_shutdown(self):
        d=D3D()
        c=d.new()
        assert d.draw(c,STATES+TRI*2)==(0,0) and d.summary()==(2,2,2)
        assert d.control(11)==1
        d.control(4,6)
        d.call(d.disable,d.pdev)
        assert d.end_context(c,0x200)==INVALID
        assert d.summary()==(2,2,2) and d.stats()==(1,0,0,16448,1,0)
        d.control(4)
        d.close()
        assert d.summary()==(2,0,0)
    def test_engine_order(self):
        def progress():
            assert d.control(10)
            return d.get(OUT,7)
        d=D3D()
        c=d.new()
        assert d.draw(c,STATES+CLEAR+TRI+CLEAR)==(0,0)
        assert progress()==(1,0,3,0,0,3,0)
        d.control(4,15)
        assert d.status(0)==BUSY and progress()==(2,1,3,0,1,3,0)
        assert d.status(0)==BUSY and progress()==(3,2,3,2,1,3,0)
        assert d.status(0)==0 and progress()==(3,0,0,2,3,3,0)
        d.control(4)
        assert not d.blt(0,(0,0,1,1))
        assert not d.step() and progress()==(4,0,0,2,4,4,0)
        d.close()
        for fault in (11,12,13,14):
            d=D3D()
            c=d.new()
            d.control(4,fault)
            assert d.draw(c,STATES+CLEAR+TRI)[0]==(LOST if fault==12 else 0)
            assert d.step()==LOST and d.summary()==(2,1,2)
            assert progress()[-1]==4 and d.lock(0)[0]==LOST
            d.close()
            assert d.summary()==(2,0,0)

if __name__=='__main__': unittest.main(verbosity=2)

"""D16 allocation, binding, clear and depth-test state in actual x86 HAL code.
The coverage/depth reference below is CPU-only. It uses logical Y tile offsets
before any memory-controller address swizzle and checks constant Z only.
"""
from struct import pack, unpack_from, pack_into
import unittest
from test_driver import OUT, word
from test_hal import GLOBAL, LOCAL, DESC, obj, dd, UNSUPPORTED, PARAM, BUSY, LOCKED
from test_d3dhal import D3D, RT, STATES, TRI, INVALID, UNPARSED, op, state
from test_pixel import coverage, scissor

Z16=0x24000
PF=(32,0x400,0,16,0,0xffff,0,0)
ZON=state((7,1))
FAR=0x3f800000
HALF=0x3f000000

class Depth(D3D):
    def z(self,i,w=64,h=64,pf=PF,caps=Z16,pitch=None,only_query=False):
        self.desc(w,h,caps)
        self.put(DESC+4,word(0x1007 if pitch is None else 0x100f))
        if pitch is not None: self.put(DESC+16,word(pitch))
        self.put(DESC+72,word(*pf))
        hr=self.request(self.d[7],12,GLOBAL,DESC,1,-1,0)
        if only_query: return hr
        l,g=obj(i),obj(i)+64
        self.put(l,word(g,0,caps)+bytes(52))
        self.put(g,bytes(24)+word(h,w)+bytes(44))
        self.put(DESC+128,word(l))
        err=self.request(self.d[3],16,GLOBAL,DESC,DESC+128,1,-1,0)
        assert hr==err
        if not hr:
            row=(w*2+127)&~127
            assert self.get(g,2)==(1,row*((h+31)&~31))
            assert self.get(g+12)[0]==self.get(DESC+16)[0]==row
            assert self.get(g+36,8)==PF and self.get(g+32)[0]
        else: assert not self.get(g+32)[0] and not self.get(l+12)[0]
        return hr
    def depth_plan(self,i,func=4,write=1,w=64,h=64):
        page,cmd,base=self.plan(i)
        batch=self.get(OUT+4096,159+len(cmd))
        pos=batch.index(0x78050005)
        assert [batch[pos-j] for j in (14,9,4)]==[0x102000,0x100001,0x102000]
        a,b,c,policy,x,y=batch[pos+1:pos+7]
        row=(w*2+127)&~127
        assert (a,c,policy,x,y)==(0x20140000|write<<28|(row-1),(h-1)<<18|(w-1)<<4,1,0,0)
        assert b and b%4096==0 and b not in (base,unpack_from('<I',page,0x44)[0])
        assert (cmd[42]>>12)&7==5
        assert unpack_from('<3I',page,0x180)==(0,0,0x80000000|(func%8)<<27|write<<26)
        return b,page,cmd
    def start(self,w=64,h=64):
        assert not self.create(0,w,h,RT) and not self.z(1,w,h)
        c,hr=self.ctx(0,obj(1))
        assert not hr
        return c

def z_address(x,y,pitch):
    return (y//32)*pitch*32+(x//64)*4096+((x%64)//8)*512+(y%32)*16+(x%8)*2

def constant_triangles(page,cmd):
    n=cmd[-5]
    assert n in (3,6) and cmd[74]&0xfff==20
    at=0x800 if n==6 else 0x600
    verts=[unpack_from('<4f4B',page,at+20*i) for i in range(n)]
    assert all(t[2:]==verts[0][2:] for t in verts) and verts[0][3]==1
    return verts

def fragment_model(page,cmd,pitch,zbuf,colors):
    # Only examples using constant Z, constant diffuse and integer sample centers.
    verts=constant_triangles(page,cmd)
    assert not (unpack_from('<I',page,0x140)[0]>>31)
    left,top,right,bottom=coverage(page)
    z=round(verts[0][2]*65535)
    zctl=unpack_from('<I',page,0x188)[0]
    func=zctl>>27&7
    mask=unpack_from('<I',page,0x144)[0]
    assert mask>>16&1==cmd[63]>>25&1
    if mask>>16&1:
        a=verts[0][7]
        ref=unpack_from('<I',page,0x1c4)[0]
        assert ref<=255
        if not (True,False,a<ref,a==ref,a<=ref,a>ref,a!=ref,a>=ref)[mask>>13&7]:
            return set()
    color_mask=mask>>24&15
    assert color_mask in (0,15)
    touched=set()
    for i in range(0,len(verts),3):
        tri=verts[i:i+3]
        def inside(a,b,x,y):
            dx,dy=b[0]-a[0],b[1]-a[1]
            edge=dx*(y-a[1])-dy*(x-a[0])
            return edge>0 or (not edge and (dy<0 or (not dy and dx>0)))
        for y in range(top,bottom):
            for x in range(left,right):
                if not all(inside(tri[k],tri[(k+1)%3],x,y) for k in range(3)): continue
                assert (x,y) not in touched
                touched.add((x,y))
                at=z_address(x,y,pitch)
                old,=unpack_from('<H',zbuf,at)
                if not (True,False,z<old,z==old,z<=old,z>old,z!=old,z>=old)[func]: continue
                if zctl>>26&1: pack_into('<H',zbuf,at,z)
                if not color_mask: colors[x,y]=verts[0][4:]
    return touched

class DepthTests(unittest.TestCase):
    def test_descriptor(self):
        d=Depth()
        for i,(w,h) in enumerate(((1,1),(63,32),(64,33),(65,31),(127,65))):
            assert not d.z(i,w,h)
            assert d.lock(i)[0]==UNSUPPORTED and d.set_key(i,0)==UNSUPPORTED
            assert d.blt(i,(0,0,1,1))==UNSUPPORTED
            assert not d.destroy(i)
        for k,bad in enumerate((0,0x440,80,24,8,0xff,1,1)):
            pf=list(PF)
            pf[k]=bad
            assert d.z(0,pf=pf)==dd(145)
        for caps in (0x20000,Z16|0x40,Z16|0x2000,Z16|0x1000,Z16|0x800):
            assert d.z(0,caps=caps)==UNSUPPORTED
        for w,h in ((0,16),(4097,8),(4096,4097),(4,0)):
            assert d.z(0,w,h,only_query=True)==PARAM
        assert d.z(0,65,7,pitch=128)==PARAM
        assert not d.z(0,65,7,pitch=256)
        assert not d.create(1,caps=RT) and d.blt(1,(0,0,1,1),0,(0,0,1,1))==UNSUPPORTED
        assert d.ctx(1,obj(0))==(0,PARAM)
        assert not d.destroy(0) and not d.destroy(1)
        d.close()

    def test_color_and_z_clear(self):
        d=Depth()
        c=d.start(67,35)
        assert d.destroy(1)==LOCKED
        assert not d.clear(c,flags=3,color=0xff1256ab,depth=FAR)
        addr,page,cmd=d.depth_plan(0,8,1,67,35)
        mem=bytearray(b'\xcd'*16384)
        img={}
        full={(x,y) for x in range(67) for y in range(35)}
        assert fragment_model(page,cmd,256,mem,img)==full
        assert set(img.values())=={(0x12,0x56,0xab,255)}
        assert not d.step()
        seq=state((174,1))+scissor(12,5,66,33)+op(42,0,10,0xffffffff,0,0)
        assert d.draw(c,seq,b'')==(0,0)
        a,page,cmd=d.depth_plan(0,8,1,67,35)
        assert a==addr
        assert fragment_model(page,cmd,256,mem,img)=={(x,y) for x in range(12,66) for y in range(5,33)}
        assert set(img.values())=={(0x12,0x56,0xab,255)}
        # Visible D16 samples, tile boundaries, remaining columns and rows.
        for y in range(64):
            for x in range(128):
                expected=0xcdcd if x>=67 or y>=35 else 0 if 12<=x<66 and 5<=y<33 else 0xffff
                assert unpack_from('<H',mem,z_address(x,y,256))==(expected,)
        assert not d.step()
        assert not d.clear(c,rects=((1,1,13,6),(0,0,1,1)),flags=2,depth=HALF)
        assert coverage(d.depth_plan(0,8,1,67,35)[1])==(12,5,13,6)
        assert d.summary()==(3,1,1) and not d.step()
        assert not d.end_context(c) and not d.destroy(1)
        d.close()

    def test_zfunc(self):
        d=Depth()
        c=d.start()
        seq=STATES+ZON+b''.join(state((14,i&1),(23,i))+TRI for i in range(1,9))
        assert d.draw(c,seq)==(0,0)
        assert len({d.depth_plan(i-1,i,i&1)[0] for i in range(1,9)})==1
        assert not d.step()
        # Disabling Z leaves both write gates closed and a matched null surface.
        assert d.draw(c,state((7,0),(14,1))+TRI)==(0,0)
        page,w,_=d.plan(0)
        assert not any(page[0x180:0x18c]) and w[42]==0x1002
        assert not d.step()
        for z in (0x80000001,0xbf800000,0x3f800001,0x7f800000,0x7fc00001):
            assert d.clear(c,flags=2,depth=z)==PARAM
        assert d.clear(c,flags=4)==UNSUPPORTED and not d.clear(c,flags=2,depth=0x80000000)
        assert not d.step()
        d.close()

    def test_occlusion(self):
        d=Depth()
        c=d.start()
        cmd=STATES+ZON+op(42,0,11,0xff123456,FAR,0)+op(47,1,0x44)+op(50,1,0,20)
        streams=[]
        # Two passing fragments, one rejected by depth, then a nearer
        # non-writing fragment followed by a successful depth write.
        for i,(z,color,write) in enumerate(((.75,0xffff0000,1),(.5,0xff00ff00,1),
            (.625,0xff0000ff,1),(.125,0xffffff00,0),(.25,0xff00ffff,1))):
            streams.extend(pack('<4fI',x,y,z,1.,color) for x,y in ((1.5,1.5),(43.5,1.5),(1.5,43.5)))
            cmd+=state((14,write),(23,2))+op(59,1,4,60*i,1)
        assert d.draw(c,cmd,b''.join(streams),flags=1,fvf=0x44,stride=20,count=15)==(0,0)
        colors={}
        zmem=bytearray(8192)
        for i,(func,write,rgb,z) in enumerate(((8,1,0x123456,1.),(2,1,0xff0000,.75),
                (2,1,0x00ff00,.5),(2,1,0x00ff00,.5),(2,0,0xffff00,.5),(2,1,0x00ffff,.25))):
            _,page,w=d.depth_plan(i,func,write)
            fragment_model(page,w,128,zmem,colors)
            assert colors[8,8]==tuple((rgb>>n)&255 for n in (16,8,0))+(255,)
            assert unpack_from('<H',zmem,z_address(8,8,128))[0]==round(65535*z)
            assert colors[48,48]==(0x12,0x34,0x56,255)
        assert not d.step()
        d.close()

    def test_binding_transaction(self):
        d=Depth()
        c=d.start()
        assert not d.register(0,11) and not d.register(1,12)
        assert not d.z(2) and not d.register(2,13)
        assert not d.z(3,16,21) and not d.register(3,14)
        assert not d.create(4,16,21,RT) and not d.register(4,15)
        other=LOCAL+64
        d.put(other,word(GLOBAL))
        assert not d.z(5) and not d.register(5,16,other)
        assert d.draw(c,op(86,1,16),b'')==(INVALID,4)
        assert d.target(c,0,obj(5))==INVALID
        assert d.ctx(0,obj(5))==(0,INVALID)
        assert d.draw(c,op(86,1,11),b'')==(INVALID,4)
        assert d.draw(c,op(85,1,0,12),b'')==(INVALID,4)
        assert d.draw(c,op(86,1,14),b'')[0]==PARAM
        assert d.destroy(1)==LOCKED
        seq=STATES+ZON+TRI+op(86,1,13)+TRI+op(41,1,15,14)+TRI
        d.control(4,8)
        assert d.draw(c,seq)[0]==dd(380) and not any(d.summary())
        assert d.destroy(1)==LOCKED
        d.control(4)
        assert d.draw(c,seq)==(0,0) and d.summary()==(3,3,3)
        old,second=d.depth_plan(0)[0],d.depth_plan(1)[0]
        current=d.depth_plan(2,w=16,h=21)[0]
        assert len({old,second,current})==3
        assert d.status(1)==d.status(2)==BUSY
        assert not d.step() and not d.destroy(1) and not d.destroy(2) and d.destroy(3)==LOCKED
        assert d.draw(c,TRI)==(0,0) and d.depth_plan(0,w=16,h=21)[0]==current
        assert not d.step()
        assert d.draw(c,op(86,1,0)+TRI)[0]==UNSUPPORTED and d.destroy(3)==LOCKED
        assert d.draw(c,op(86,1,0),b'')==(0,0) and not d.destroy(3)
        assert d.draw(c,op(42,0,10,0,0,0),b'')==(UNPARSED,4)
        d.close()

    def test_format_enum_and_rejection_contract(self):
        from uuid import UUID
        from test_driver import IN
        from test_hal import INFO
        from test_d3dhal import TABLE
        from test_owner import Board
        guid=UUID('f828169c-a8e8-11d2-a1f2-00a0c983eaf6').bytes_le
        def info2(d,kind,n,index=0):
            original=word(0xabcd,0xffffffff,kind,n,index,0x900)+b'\xcc'*48
            d.put(TABLE,original)
            d.put(IN,word(d.pdev,44,0)+guid+word(0,TABLE,0xcccccccc,1))
            assert d.call(d.gdi,IN)==1
            return d.get(IN+36,2)
        for cls,expected_queries in ((Depth,0),(Board,1)):
            d=cls()
            assert d.get(INFO+84)[0]&1==0  # no DDCAPS_3D
            assert info2(d,2,24)==(24,0) and d.get(TABLE+16,1)==(3,)
            assert info2(d,3,52,2)==(52,0)
            fields=d.get(TABLE+16,9)
            assert fields==(2,32,0x200000,80,0,0xc0,0,0,0)
            # Raw enumerated DDPF_D3DFORMAT must be rejected by both CanCreate and Create.
            enum_pf=fields[1:9]
            assert d.z(0,pf=enum_pf)==dd(145)
            assert d.stats()[0]==0 and d.stats()[3]==0
            # Missing DDSD_PIXELFORMAT on Z16 must be rejected consistently.
            d.desc(64,64,Z16)
            d.put(DESC+4,word(0x1007))
            can_hr=d.request(d.d[7],12,GLOBAL,DESC,1,-1,0)
            l,g=obj(0),obj(0)+64
            d.put(l,word(g,0,Z16)+bytes(52))
            d.put(g,bytes(24)+word(64,64)+bytes(44))
            d.put(DESC+128,word(l))
            cr_hr=d.request(d.d[3],16,GLOBAL,DESC,DESC+128,1,-1,0)
            assert can_hr==cr_hr==dd(145) and d.stats()[0]==0 and d.stats()[3]==0
            # Bad depth pixel formats and invalid caps combinations.
            bad_pfs=(
                (32,0x4400,0,16,0,0xffff,0,0),    # DDPF_ZBUFFER | DDPF_STENCILBUFFER
                (32,0x400,80,16,0,0xffff,0,0),    # non-zero dwFourCC
                (32,0x400,0,24,0,0xffff,0,0),     # wrong bit depth 24
                (32,0x400,0,32,0,0xffff,0,0),     # wrong bit depth 32
                (32,0x400,0,16,0,0x00ffffff,0,0), # wrong Z mask
                (32,0x400,0,16,0,0xff00,0,0),     # partial Z mask
                (32,0x400,0,16,8,0xffff,0xff,0),  # stencil depth/mask
                (32,0x400,0,16,0,0xffff,0,0xff000000),  # alpha mask
            )
            for bad in bad_pfs:
                assert d.z(0,pf=bad)==dd(145)
                assert d.stats()[0]==0 and d.stats()[3]==0
            for bad_caps in (Z16|RT,Z16|0x5000,Z16|0x40):
                assert d.z(0,caps=bad_caps)==UNSUPPORTED
                assert d.stats()[0]==0 and d.stats()[3]==0
            # Subsequent valid Z16 creation (with LOCALVIDMEM) still succeeds and frees cleanly.
            assert d.z(0,64,64,caps=Z16|0x10000000)==0
            assert d.stats()[0]==1 and d.stats()[3]>0
            assert not d.destroy(0)
            assert d.stats()[0]==0 and d.stats()[3]==0
            # Distinguish hal.pe (no reply -> 0 queries) vs owner.pe (reply -> 1 query).
            assert info2(d,33,20)==(20,0) and d.get(TABLE+16,1)==(expected_queries,)
            for forbidden in (1,16,35):
                assert info2(d,forbidden,32)==(0,dd(40))
            d.close()

if __name__=='__main__': unittest.main(verbosity=2)

"""Test-only DMA interpreter for the x86 owner's actual MMIO writes.
Code below is an independent CPU oracle. No Intel GPU or XP kernel runs.
"""
import struct
import unittest
from unicorn import UC_HOOK_MEM_WRITE
import pefile
from test_driver import BIN, OUT, word
from test_hal import obj, dd, PARAM, UNSUPPORTED, RECT, LOCKED, LOST
from test_owner import RGB, Indexed, Board
from test_upload import SYS_OFF, SYSTEM, SYS_TEX, texture, Upload
from test_buffers import VB, IB
from test_d3dhal import TEX, RT
from test_scene import Scene, RESULT, TX_PITCH, PITCH, raster, reference

WAIT=0x01000000
FULL=(0,0,64,64)
def system(d,i,w,h,pitch,token=SYSTEM,alpha=False):
    l,g=obj(i),obj(i)+64
    d.put(l,word(g,0,SYS_OFF)+bytes(52))
    rgb=(0xf800,0x7e0,31) if d.bpp==2 else (0xff0000,0xff00,255)
    d.put(g,word(0,0,token,pitch,0,0,h,w,0,32,64+int(alpha),0,8*d.bpp,
                 *rgb,0xff000000 if alpha else 0,0,0))

class Model:
    def __init__(self,d):
        self.d=d
        self.events=[]
        self.covered=set()
        self.temps=[]
        d.uc.mem_map(SYSTEM,0x100000)
        for reg in (0x2030,0x22030):
            d.uc.hook_add(UC_HOOK_MEM_WRITE,self.tail,begin=d.bar+reg,end=d.bar+reg+3)

    def row(self,gpu,n,data=None,source=False):
        # Translate across each modeled page, verifying write permission.
        d=self.d
        result=bytearray()
        while n:
            k=min(4096-(gpu&4095),n)
            addr=d.gpu(gpu,1 if source else 3)
            if data is not None:
                assert not source and len(data)>=k
                d.put(addr,data[:k])
                data=data[k:]
            else: result.extend(d.uc.mem_read(addr,k))
            n-=k
            gpu+=k
        return result

    def tail(self,uc,op,addr,size,value,unused):
        d=self.d
        assert size==4 and value<4096 and value%8==0
        head,start,ctl=d.get(addr+4,3)
        assert ctl==1
        head&=4095
        # A command that would straddle the end is padded first.
        ring=d.gpu(start,1)
        first=0 if value and head>value else head
        if first!=head: assert not any(uc.mem_read(ring+head,4096-head))
        n=((value-first)&4095)//4
        p=d.get(ring+first,n)
        if addr==d.bar+0x2030:
            assert n==2 and p[0]==0x18800000
            self.render(p[1])
            self.events.append('draw')
            return
        assert n in (10,12,14) and p[-4]==0x13004002
        unit=d.bpp
        assert p[0]==(({10:0x54000004,12:0x54c00006,14:0x5cc20008}[n])|(0x300000 if unit==4 else 0))
        stride=p[1]&65535
        x,y=p[2]&65535,p[2]>>16
        width,height=(p[3]&65535)-x,(p[3]>>16)-y
        assert width>0 and height>0 and (x+width)*unit<=stride
        # Check actual PTEs and addresses, without using the driver's job object.
        source=n==12 and d.get(d.bar+0x200000+4*(p[7]>>12))[0]&4095==1
        if source: self.temps.append(d.gpu(p[7],1))
        else: self.temps.append(d.gpu(p[4],3))
        for i in range(height):
            if n==10:
                data=word(p[5])[:unit]*width
            else:
                sx,sy=p[5]&65535,p[5]>>16
                assert (sx+width)*unit<=p[6]
                data=self.row(p[7]+(sy+i)*p[6]+sx*unit,width*unit,source=source)
                if n==14:
                    assert p[8]==p[9]
                    mask=0xffff if unit==2 else 0xffffff
                    old=self.row(p[4]+(y+i)*stride+x*unit,width*unit)
                    for j in range(0,width*unit,unit):
                        if int.from_bytes(data[j:j+unit],'little')&mask==p[8]:
                            data[j:j+unit]=old[j:j+unit]
                if source:
                    assert sx==sy==0
                    assert not any(self.row(p[7]+i*p[6]+width*unit,p[6]-width*unit,source=True))
            self.row(p[4]+(y+i)*stride+x*unit,width*unit,data)
        self.events.append('fill' if n==10 else 'key' if n==14 else 'upload' if source else 'copy')

    def render(self,cmd):
        # Only the single 64x64 indexed scene used below.
        d=self.d
        base=cmd-4096
        page=bytes(d.uc.mem_read(d.gpu(base,1),4096))
        batch=d.get(d.gpu(cmd,1),251)
        assert batch[11]==0x61010008 and batch[12]==base|0x111
        assert batch[-1]==0x05000000 and batch[-12:-10]==(4,6)
        pos=batch.index(0x78080003)
        stride,vertex,end=batch[pos+1:pos+4]
        assert stride&4095==24 and end==vertex+6*24-1 and vertex==base+0x800
        target=struct.unpack_from('<I',page,0x44)[0]
        tex=struct.unpack_from('<I',page,0x704)[0]
        assert d.gpu(target,3)==d.dma+d.off(0)
        assert d.gpu(tex,3)==d.dma+d.off(3)
        texels=self.row(tex,192)
        image=bytearray()
        for y in range(64): image.extend(self.row(target+256*y,256)+b'\xcd'*(PITCH-256))
        for start in (0,72):
            raster(page,texels,image,self.covered,vertex-base+start)
        for y in range(64): self.row(target+y*256,256,image[y*PITCH:y*PITCH+256])

    def totals(self):
        assert self.d.control(17)
        return self.d.get(OUT,4)

class ExchangeTest(unittest.TestCase):
    def test_roundtrip(self):
        for bpp in (2,4):
            d=RGB(2) if bpp==2 else Board()
            m=Model(d)
            assert not d.create(0,77,80)
            size=90*bpp+12
            src=bytes((i*7+i//256)&255 for i in range(90*size))
            system(d,1,90,90,size)
            system(d,2,90,90,size,SYSTEM+0x10000)
            dst=bytearray(b'\xcc'*len(src))
            d.put(SYSTEM,src)
            d.put(SYSTEM+0x10000,dst)
            a,b,c=(3,9,72,69),(5,8,74,68),(13,19,82,79)
            before=m.totals()
            assert not d.blt(0,b,1,a,flags=WAIT)
            assert not d.blt(2,c,0,b,flags=WAIT)
            assert m.events==['upload','copy'] and m.totals()==(1,0,before[2],1)
            for y in range(60):
                f=(y+9)*size+3*bpp
                t=(y+19)*size+13*bpp
                dst[t:t+69*bpp]=src[f:f+69*bpp]
            assert d.uc.mem_read(SYSTEM+0x10000,len(dst))==dst
            assert d.uc.mem_read(SYSTEM,len(src))==src
            for addr in m.temps:
                assert not any(d.uc.mem_read(addr,60*192 if bpp==2 else 60*320))
                assert not any(d.uc.mem_read(d.stage+addr-d.dma,69*60*bpp))
            d.close()

    def test_rejections(self):
        d=Board()
        m=Model(d)
        assert not d.create(0)
        for i in (1,2): system(d,i,64,64,272)
        for flags in (0,0x8000000,WAIT|0x200,WAIT|0x8000000,WAIT|0x8000):
            assert d.blt(1,FULL,0,FULL,flags=flags)==UNSUPPORTED
        assert d.blt(2,FULL,1,FULL,flags=WAIT)==UNSUPPORTED
        assert d.blt(1,(1,1,65,63),0,FULL,flags=WAIT)==RECT
        assert d.blt(0,FULL,1,(-1,0,63,64),flags=WAIT)==RECT
        assert d.blt(1,(0,0,62,62),0,FULL,flags=WAIT)==UNSUPPORTED
        assert d.blt(1,FULL,0,FULL,flags=WAIT,rop=0)==UNSUPPORTED
        assert not d.lock(0)[0]
        assert d.blt(1,FULL,0,FULL,flags=WAIT)==LOCKED
        assert not d.unlock(0)
        system(d,1,64,64,272,alpha=True)
        assert d.blt(1,FULL,0,FULL,flags=WAIT)==dd(145)
        for token in (0,1,0x7ffff000,0xffffffff):
            system(d,1,64,64,272,token)
            assert d.blt(1,FULL,0,FULL,flags=WAIT)==PARAM
        assert not m.events and not m.totals()[0] and not m.totals()[3]
        d.close()

    def test_retirement(self):
        for fault in (4,10,12,13,23):
            d=Board()
            m=Model(d)
            assert not d.create(0)
            system(d,1,64,64,272)
            image=bytes([0xae])*(64*272)
            d.put(SYSTEM,image)
            d.put(d.dma+d.off(0),bytes([3])*(64*256))
            d.control(4,fault)
            assert d.blt(1,FULL,0,FULL,flags=WAIT)==(PARAM if fault==23 else LOST)
            assert not m.totals()[3] and d.uc.mem_read(SYSTEM,len(image))==image
            if fault!=23:
                d.control(4,5)
                assert not d.control(11)
                assert d.report()[6]==8
                d.control(4,0)
                d.finish()
                assert not any(d.uc.mem_read(d.dma,0x100000))
            else:
                assert d.report()[6]==7
                d.control(4,0)
                assert not d.blt(1,FULL,0,FULL,flags=WAIT)
                assert m.totals()[3]==1
                d.close()

    def test_indexed_scene(self):
        with pefile.PE(str(BIN/'j19scene.exe')) as app:
            run=Scene(app,'pass')
            run.run(0,RESULT)
            cmd,vb,ib,pixels=run.record
            d=Indexed()
            m=Model(d)
            assert not d.create(0,64,64,RT,0xff000000) and not d.register(0,13)
            c,hr=d.ctx()
            assert not hr
            for i,h,kind,data in ((1,17,VB,vb),(2,18,IB,ib)):
                assert not d.allocate(i,len(data),kind) and not d.associate(i,h)
                d.upload(i,data)
            assert not d.create(3,2,2,TEX,0xff000000) and not d.register(3,20)
            assert not Upload.system(d,4,21,2,2,TX_PITCH,SYSTEM,SYS_TEX,True)
            d.put(SYSTEM,pixels)
            system(d,5,64,64,PITCH,SYSTEM+65536,True)
            d.put(SYSTEM+65536,b'\xcd'*(64*PITCH))
            # Synthetic runtime uploads managed pixels via TEXBLT. The
            # diagnostic itself runs native x86, with a modeled D3D9 runtime.
            upload=texture(21,(0,0,2,2),20,0,0)
            assert d.textured(c,upload+cmd,b'')==(0,0) and d.summary()==(3,1,3)
            assert m.events==['upload']
            # Blocking readback first retires the earlier BCS/RCS jobs.
            assert not d.blt(5,FULL,0,FULL,flags=WAIT)
            assert m.events==['upload','fill','draw','copy']
            assert m.covered=={(x,y) for y in range(8,56) for x in range(8,56)}
            assert d.report()[0]==4 and d.report()[2:5]==(0,0,0)
            image=d.uc.mem_read(SYSTEM+65536,64*PITCH)
            assert image==reference()
            assert d.uc.mem_read(SYSTEM,len(pixels))==pixels
            assert m.totals()[3]==1 and not m.totals()[1]
            d.close()
            Scene(app,'xp_sp2',(run.record,image)).run(0,RESULT)

    def test_page_crossing_roundtrip(self):
        cases=(
            (2,135,16,320,(
                ('cross',(127,12,129,13),4094,4098),
                ('page_end',(126,12,128,13),4092,4096),
                ('next_page',(128,12,130,13),4096,4100),
            )),
            (4,67,16,320,(
                ('cross',(63,12,65,13),4092,4100),
                ('page_end',(62,12,64,13),4088,4096),
                ('next_page',(64,12,66,13),4096,4104),
            )),
        )
        for bpp,vw,vh,vpitch,rects in cases:
            for name,vrect,want_start,want_end in rects:
                with self.subTest(bpp=bpp,case=name):
                    d=RGB(2) if bpp==2 else Board()
                    m=Model(d)
                    assert not d.create(0,vw,vh)
                    off=d.off(0)
                    actual_pitch=d.get(obj(0)+76)[0]
                    assert off%4096==0 and actual_pitch==vpitch
                    vx0,vy0,vx1,vy1=vrect
                    assert vy1-vy0==1
                    start=vy0*actual_pitch+vx0*bpp
                    end=vy0*actual_pitch+vx1*bpp
                    assert (start,end)==(want_start,want_end)
                    if name=='cross':
                        assert start//4096==0 and (end-1)//4096==1
                    elif name=='page_end':
                        assert start//4096==0 and end==4096
                    else:
                        assert start==4096 and (end-1)//4096==1
                    rw,rh=vx1-vx0,vy1-vy0
                    # Distinct sentinel in video DMA across both pages.
                    video_bg=bytes((0x51+i*3)&255 for i in range(vh*actual_pitch))
                    d.put(d.dma+off,video_bg)
                    # Independent source and destination system buffers with
                    # non-zero origins, different legal pitches, and distinct padding.
                    sw,sh=20,11
                    spitch=sw*bpp+12
                    src_buf=bytearray(b'\xa5'*(sh*spitch))
                    for y in range(sh):
                        for x in range(sw*bpp):
                            src_buf[y*spitch+x]=(0x11+y*29+x*13)&255
                    src_snap=bytes(src_buf)
                    dw,dh=24,13
                    dpitch=dw*bpp+20
                    assert spitch!=dpitch and spitch%4==0 and dpitch%4==0
                    dst_buf=bytearray(b'\xe7'*(dh*dpitch))
                    for y in range(dh):
                        dst_buf[y*dpitch:y*dpitch+dw*bpp]=b'\x3c'*(dw*bpp)
                    dst_before=bytes(dst_buf)
                    system(d,1,sw,sh,spitch,SYSTEM)
                    system(d,2,dw,dh,dpitch,SYSTEM+0x10000)
                    d.put(SYSTEM,src_snap)
                    d.put(SYSTEM+0x10000,dst_before)
                    srect=(5,3,5+rw,3+rh)
                    drect=(7,6,7+rw,6+rh)
                    before=m.totals()
                    # Upload: system 1 -> video 0, check intermediate DMA directly
                    # so upload and readback cannot cancel each other out.
                    assert not d.blt(0,vrect,1,srect,flags=WAIT)
                    assert m.events==['upload']
                    assert m.totals()==(before[0]+1,0,before[2],before[3])
                    src_slice=src_snap[3*spitch+5*bpp:3*spitch+(5+rw)*bpp]
                    exp_video=bytearray(video_bg)
                    exp_video[start:end]=src_slice
                    assert bytes(d.uc.mem_read(d.dma+off,len(video_bg)))==bytes(exp_video)
                    assert bytes(d.uc.mem_read(SYSTEM,len(src_snap)))==src_snap
                    assert bytes(d.uc.mem_read(SYSTEM+0x10000,len(dst_before)))==dst_before
                    # Download: video 0 -> system 2, verify full destination buffer.
                    assert not d.blt(2,drect,0,vrect,flags=WAIT)
                    assert m.events==['upload','copy']
                    assert m.totals()==(before[0]+1,0,before[2],before[3]+1)
                    exp_dst=bytearray(dst_before)
                    d_off=6*dpitch+7*bpp
                    exp_dst[d_off:d_off+rw*bpp]=src_slice
                    assert bytes(d.uc.mem_read(SYSTEM+0x10000,len(exp_dst)))==bytes(exp_dst)
                    assert bytes(d.uc.mem_read(SYSTEM,len(src_snap)))==src_snap
                    assert bytes(d.uc.mem_read(d.dma+off,len(video_bg)))==bytes(exp_video)
                    assert len(m.temps)==2
                    for addr in m.temps:
                        temp_bytes=rh*((rw*bpp+63)&~63)
                        assert not any(d.uc.mem_read(addr,temp_bytes))
                        assert not any(d.uc.mem_read(d.stage+addr-d.dma,rw*rh*bpp))
                    d.close()

    def test_page_crossing_rejections_and_timeout(self):
        configs=(
            (2,135,16,(127,12,129,13),4094,4098),
            (4,67,16,(63,12,65,13),4092,4100),
        )
        for bpp,vw,vh,vrect,start,end in configs:
            with self.subTest(bpp=bpp):
                d=RGB(2) if bpp==2 else Board()
                m=Model(d)
                assert not d.create(0,vw,vh)
                off=d.off(0)
                assert off%4096==0 and d.get(obj(0)+76)[0]==320
                rw,rh=vrect[2]-vrect[0],vrect[3]-vrect[1]
                sw,sh=20,11
                dw,dh=24,13
                spitch=sw*bpp+12
                dpitch=dw*bpp+20
                src=bytes((0x21+i*11)&255 for i in range(sh*spitch))
                dst_init=bytes([0xe1])*(dh*dpitch)
                vid_init=bytes([0x47])*(vh*320)
                d.put(SYSTEM,src)
                d.put(SYSTEM+0x10000,dst_init)
                d.put(d.dma+off,vid_init)
                srect=(5,3,5+rw,3+rh)
                drect=(7,6,7+rw,6+rh)
                before=m.totals()
                # Reject bad pitches before submission on both upload and download.
                bad_spitches=(sw*bpp-4,sw*bpp+2,sw*bpp+1,65540)
                bad_dpitches=(dw*bpp-4,dw*bpp+2,dw*bpp+1,65540)
                for bad_p in bad_spitches:
                    system(d,1,sw,sh,bad_p,SYSTEM)
                    assert d.blt(0,vrect,1,srect,flags=WAIT)==PARAM
                    assert not m.events and m.totals()==before
                    assert bytes(d.uc.mem_read(d.dma+off,len(vid_init)))==vid_init
                for bad_p in bad_dpitches:
                    system(d,2,dw,dh,bad_p,SYSTEM+0x10000)
                    assert d.blt(2,drect,0,vrect,flags=WAIT)==PARAM
                    assert not m.events and m.totals()==before
                    assert bytes(d.uc.mem_read(SYSTEM+0x10000,len(dst_init)))==dst_init
                # Valid page-crossing roundtrip still succeeds after rejections.
                system(d,1,sw,sh,spitch,SYSTEM)
                system(d,2,dw,dh,dpitch,SYSTEM+0x10000)
                assert not d.blt(0,vrect,1,srect,flags=WAIT)
                assert not d.blt(2,drect,0,vrect,flags=WAIT)
                src_slice=src[3*spitch+5*bpp:3*spitch+(5+rw)*bpp]
                exp_vid=bytearray(vid_init)
                exp_vid[start:end]=src_slice
                exp_dst=bytearray(dst_init)
                exp_dst[6*dpitch+7*bpp:6*dpitch+(7+rw)*bpp]=src_slice
                assert bytes(d.uc.mem_read(d.dma+off,len(vid_init)))==bytes(exp_vid)
                assert bytes(d.uc.mem_read(SYSTEM+0x10000,len(dst_init)))==bytes(exp_dst)
                # Timeout after TAIL publication must not be treated as unsubmitted.
                d.put(SYSTEM+0x10000,dst_init)
                prev_delivered=m.totals()[3]
                prev_events=len(m.events)
                d.control(4,12)
                assert d.blt(2,drect,0,vrect,flags=WAIT)==LOST
                assert len(m.events)==prev_events+1 and m.events[-1]=='copy'
                assert m.totals()[3]==prev_delivered
                assert bytes(d.uc.mem_read(SYSTEM+0x10000,len(dst_init)))==dst_init
                d.control(4,5)
                assert not d.control(11)
                assert d.report()[6]==8
                d.control(4,0)
                d.finish()
                assert not any(d.uc.mem_read(d.dma,0x100000))

if __name__=='__main__': unittest.main(verbosity=2)

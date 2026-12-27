"""Run x86 j19dd7.exe with emulated DD7 vtables and replay successful
requests through x86 HAL callbacks. No real runtime, OS or hardware."""
import struct
import pefile
from test_tools import MockXP, API, DEVICE, TARGET, SYSTEM, IMPORTS, PIXELS, FILE
from test_driver import BIN, Image, IN, OUT, word

IMPORTS.update(GetTickCount=0,Sleep=1)
DD=SYSTEM+r'\ddraw.dll'
BUSY=0x8876021c

class DDTest(MockXP):
    def __init__(self,pe,case):
        super().__init__(pe,case)
        self.create=self.stub("DirectDrawCreateEx",4)
        self.buffers={}
        self.key=None
        self.encoder=Image('trace_dd.pe')
        self.bpp=2 if case in ('rgb565','stretch565') else 4
        for obj in [API,DEVICE,TARGET]:
            slots=({2:("Release",1),6:("CreateSurface",4),11:("GetCaps",3),
                    20:("Normal",3),27:("Id",3)} if obj==API else
                   {2:("Release",1),5:("Blt",6),22:("Desc",2),25:("Lock",5),
                    29:("SetColorKey",3),32:("Unlock",2)})
            for slot,(name,n) in slots.items():
                self.put(obj+16+slot*4,self.stub(name,n,obj))

    def win32(self,name,*a):
        if name=="CreateFileA":
            assert self.string(a[0])=="j19dd7.txt" and a[4]==1
            return FILE
        if name=="GetTickCount": return self.calls.count("Sleep")*10
        if name=="LoadLibraryW":
            assert self.string(a[0],True)==DD
            return int(self.case!="no_dll")
        if name=="GetModuleFileNameW": return self.write_wide(a[1],DD)
        if name=="GetProcAddress":
            return self.create if self.string(a[1])=="DirectDrawCreateEx" else 0
        if name=="DirectDrawCreateEx":
            assert a[0]==1 and not a[3] and self.uc.mem_read(a[2],16)==bytes.fromhex(
                'c05ee6159c3bd211b92f00609797ea5b')
            if self.case=="no_hal": return 0x80004005
            self.put(a[1],API)
            self.live.add(API)
            return 0
        return super().win32(name,*a)

    def d3d(self,name,obj,*a):
        def rect(addr):
            return struct.unpack('<4i',self.uc.mem_read(addr,16)) if addr else (0,0,64,64)
        if name=="Release": self.live.remove(obj)
        elif name=="Normal": assert a==(0,8)
        elif name=="Id":
            self.uc.mem_write(a[0],b"C:\\PRIVATE\\test.dll\0")
            self.put(a[0]+1032,0x8086,0x162 if self.case=="ivy" else 0xf31)
        elif name=="GetCaps":
            assert not a[1]
            self.put(a[0]+4,0x40 if self.case=="no_fill" else 0x4000040 if self.case=="no_key" else 0x4400040)
            self.put(a[0]+12,0x200)
            if self.case.startswith('stretch'):
                self.put(a[0]+4,0x4400240)
                self.put(a[0]+16,0x8000 if self.case=='stretch_x' else 0x28000)
        elif name=="CreateSurface":
            assert struct.unpack('<IIII',self.uc.mem_read(a[0],16))==(124,7,64,64)
            assert self.uc.mem_read(a[0]+104,4)==struct.pack('<I',0x4040)
            ptr=TARGET if self.buffers else DEVICE
            if ptr==TARGET and self.case=="alloc": return 0x8007000e
            self.live.add(ptr)
            self.buffers[ptr]=[0x9999]*4096
            self.put(a[1],ptr)
        elif name=="Desc":
            self.put(a[0]+8,64,64)
            masks=(0xf800,0x7e0,31) if self.bpp==2 else (0xff0000,0xff00,255)
            self.put(a[0]+72,32,64,0,8*self.bpp,*masks)
            self.put(a[0]+104,0x840 if self.case=="sysmem" else 0x4040)
        elif name=="SetColorKey":
            assert obj==DEVICE and a[0]==8
            lo,hi=struct.unpack('<II',self.uc.mem_read(a[1],8))
            assert lo==hi==(31 if self.bpp==2 else 255)
            if self.case=='set_key': return 0x80004005
            self.key=lo
        elif name=="Blt":
            keyed=bool(a[3]&0x8000)
            assert a[3]==0x8000000+(0x8000 if keyed else 0 if a[1] else 1024)
            if keyed:
                assert self.key and a[1]
                if self.case=='key_busy': return BUSY
            if self.case=="busy" or (self.case=="retry" and self.calls.count("Blt")==1): return BUSY
            l,t,r,b=rect(a[0])
            if a[1]:
                color=self.key if keyed else 0
                assert a[1]==DEVICE and obj==TARGET and not a[4]
                sx,sy,ex,ey=rect(a[2])
                if (ex-sx,ey-sy)!=(r-l,b-t):
                    assert self.case.startswith('stretch') and self.case!='stretch_x'
                    assert not keyed and (l,t,r,b)==(8,8,56,56) and (sx,sy,ex,ey)==(0,0,24,24)
                    if self.case=='stretch_fail': return 0x80004005
                    if self.case=='stretch_busy': return BUSY
                    for y in range(t,b):
                        for x in range(l,r):
                            self.buffers[obj][y*64+x]=self.buffers[a[1]][((y-t)//2)*64+(x-l)//2]
                    if self.case=='stretch_border': self.buffers[obj][7*64+30]^=1
                    if self.case=='stretch_inner': self.buffers[obj][23*64+43]^=1
                    return 0
            else:
                color,=struct.unpack('<I',self.uc.mem_read(a[4]+80,4))
            # Verify the generated packet from the actual Blt coordinates.
            # Read pixels back from the packet model, never from expected colors.
            e=self.encoder
            e.put(IN,word(l,t,r,b))
            idx=int(obj==TARGET)
            if a[1]: e.put(IN+32,word(sx,sy,ex,ey))
            n=e.call(e.entry,self.bpp,idx,IN,IN+32 if a[1] else 0,color,int(keyed),OUT)
            assert n==(10 if keyed else 8 if a[1] else 6)
            packet=e.get(OUT,n)
            depth=3 if self.bpp==4 else 1
            assert packet[0]==((0x5cc20008 if keyed else 0x54c00006 if a[1] else 0x54000004) |
                               (0x300000 if self.bpp==4 else 0))
            assert packet[1]==depth<<24 | (0xcc0000 if a[1] else 0xf00000) | (self.bpp+idx)*64
            assert packet[4]==0x101000+idx*(self.bpp+2)*4096
            if a[1]:
                assert packet[6:8]==(self.bpp*64,0x101000)
                if keyed: assert packet[8:]==(self.key,self.key)
                sx,sy=packet[5]&65535,packet[5]>>16
            else:
                color=packet[5]
            l,t,r,b=struct.unpack('<4H',word(*packet[2:4]))
            for y in range(t,b):
                for x in range(l,r):
                    v=self.buffers[a[1]][(y+sy-t)*64+x+sx-l] if a[1] else color
                    if keyed and (self.case=='key_noop' or (v==packet[8] and self.case!='key_opaque')):
                        continue
                    self.buffers[obj][y*64+x]=v
        elif name=="Lock":
            assert a[0]==a[3]==0 and a[2]==0x4010 and obj==TARGET
            if self.case=="busylock": return BUSY
            pitch=64*self.bpp+12
            self.put(a[1]+4,8,64,64,8 if self.case=='bad_pitch' else pitch)
            self.put(a[1]+36,PIXELS)
            buf=self.buffers[obj]
            if self.case=='bad_pixel': buf[-1]^=1
            for y in range(64):
                self.uc.mem_write(PIXELS+y*pitch,struct.pack('<64'+('H' if self.bpp==2 else 'I'),
                                                             *buf[64*y:64*y+64]))
        elif name=="Unlock":
            assert a==(0,)
            if self.case=="unlock": return 0x80004005
        else: raise AssertionError(name)
        return 0

cases={'stretch':0,'stretch565':0,'stretch_x':0,'stretch_busy':1,'stretch_fail':1,
       'stretch_border':1,'stretch_inner':1,'pass':0,'rgb565':0,'xp_sp2':0,'retry':0,'ivy':2,'wow64':2,'xp_sp1':2,
       'no_key':0,'set_key':1,'key_busy':1,'key_opaque':1,'key_noop':1,
       'busy':1,'busylock':1,'no_fill':1,'alloc':1,'sysmem':1,'bad_pitch':1,
       'bad_pixel':1,'unlock':1,'no_hal':3,'no_dll':3}
with pefile.PE(str(BIN/'j19dd7.exe')) as pe:
    for case,status in cases.items():
        mock=DDTest(pe,case)
        mock.uc.emu_start(mock.entry,0,timeout=5000000,count=2000000)
        log=mock.report.decode('ascii')
        assert mock.exit_code==status and not mock.live,(case,mock.exit_code,log)
        assert 'GPU execution=UNVERIFIED' in log and 'PRIVATE' not in log
        if status==0:
            assert 'dd7_readback=PASS' in log
            assert ('source_key=SKIPPED' if case=='no_key' else 'source_key=PASS') in log
        if case in ('stretch','stretch565'):
            assert 'stretch2x_point=PASS' in log and mock.calls.count('Unlock')==3
        if case=='stretch_x': assert 'stretch2x_point=SKIPPED' in log and mock.calls.count('Lock')==2
        if case in ('stretch_busy','stretch_fail','stretch_border','stretch_inner'):
            assert 'stretch2x_point=INCOMPLETE' in log
        if case in ('stretch_border','stretch_inner'): assert 'mismatches=1' in log
        if case=='key_opaque': assert 'mismatches=512' in log
        if case=='key_noop': assert 'mismatches=768' in log
        if case=='bad_pixel': assert 'mismatches=1' in log
        if case in ('bad_pitch','bad_pixel','unlock'): assert mock.calls.count('Unlock')==1
        if case in ('busy','busylock','key_busy'): assert mock.calls.count('Sleep')==100
print('PASS: J19DD7 x86, %d modeled API scenarios, plain and keyed x86 HAL replay, no GPU'%len(cases))

# Translate a DD7 client's requests into NT callbacks. The XP runtime is
# modeled here; the DDI functions and validation are actual x86 objects.
from test_hal import Hal, obj as surf, INFO

class DriverDD(DDTest):
    def __init__(self,pe,case):
        super().__init__(pe,case)
        self.hal=Hal(self.bpp)
    def d3d(self,name,obj,*a):
        h=self.hal
        idx=int(obj==TARGET)
        def rect(p):
            return struct.unpack('<4i',self.uc.mem_read(p,16)) if p else (0,0,64,64)
        if name=="GetCaps":
            self.put(a[0]+4,*h.get(INFO+84,3))
            return 0
        if name=="CreateSurface":
            _,flags,height,width=struct.unpack('<4I',self.uc.mem_read(a[0],16))
            caps,=struct.unpack('<I',self.uc.mem_read(a[0]+104,4))
            assert flags==7 and not h.can(width,height,caps)
            assert not h.create(len(self.buffers),width,height,caps)
        if name=="Desc":
            g=surf(idx)+64
            self.put(a[0]+8,*h.get(g+24,2))
            self.uc.mem_write(a[0]+72,bytes(h.uc.mem_read(g+36,32)))
            self.put(a[0]+104,h.get(surf(idx)+8)[0])
            return 0
        if name=="SetColorKey":
            lo,hi=struct.unpack('<II',self.uc.mem_read(a[1],8))
            assert lo==hi and not h.set_key(idx,lo,a[0])
        if name=="Blt":
            to=rect(a[0])
            if a[1]:
                assert a[1]==DEVICE and a[3] in (0x8000000,0x8008000)
                hr=h.blt(idx,to,0,rect(a[2]),flags=a[3])
            else:
                assert a[3]==0x8000400
                color,=struct.unpack('<I',self.uc.mem_read(a[4]+80,4))
                hr=h.blt(idx,to,color=color)
            assert not hr and h.status(idx)==BUSY
            assert not h.step() and h.status(idx)==0
            # Also run the independent packet decoder from DDTest for comparison.
        if name=="Lock":
            hr,p=h.lock(idx,flags=a[2])
            assert not hr
            pitch=h.get(surf(idx)+76)[0]
            data=bytes(h.uc.mem_read(p,pitch*64))
            reference=struct.pack('<4096'+('H' if self.bpp==2 else 'I'),*self.buffers[obj])
            assert data==reference
            self.put(a[1]+4,8,64,64,pitch)
            self.put(a[1]+36,PIXELS)
            self.uc.mem_write(PIXELS,data)
            return 0
        if name=="Unlock": assert not h.unlock(idx)
        if name=="Release" and obj!=API: assert not h.destroy(idx)
        return super().d3d(name,obj,*a)

with pefile.PE(str(BIN/'j19dd7.exe')) as pe:
    for case in ('xp_sp2','pass','rgb565'):
        client=DriverDD(pe,case)
        client.uc.emu_start(client.entry,0,timeout=5000000,count=2000000)
        assert client.exit_code==0 and not client.live
        assert b'dd7_readback=PASS' in client.report and b'source_key=PASS' in client.report
        assert client.calls.count('Unlock')==2
        assert client.hal.stats()[:3]==(0,0,client.calls.count('Blt'))
        client.hal.close()
print('PASS: x86 DD7 EXE -> modeled runtime -> x86 HAL -> CPU queue -> full readback (no GPU)')

# Only the test runtime exposes synthetic per-axis stretch flags. The device
# under test must still leave the global stretch capability disabled.
from test_exchange import Model, Board, RGB
from test_stretch import check_quad

class StretchModel(Model):
    def render(self,cmd):
        d=self.d
        base=cmd-4096
        page=bytes(d.uc.mem_read(d.gpu(base,1),4096))
        batch=d.get(d.gpu(cmd,1),251)
        assert batch[11:13]==(0x61010008,base|0x111)
        assert batch[-1]==0x05000000 and batch[-12:-10]==(4,6)
        start=batch.index(0x78080003)-73
        src=struct.unpack_from('<I',page,0x704)[0]
        dst=struct.unpack_from('<I',page,0x44)[0]
        assert d.gpu(src,3)==d.dma+d.off(0) and d.gpu(dst,3)==d.dma+d.off(1)
        texels=self.row(src,64*64*d.bpp+64)
        quad=check_quad((page,batch[start:start+92],base),(8,8,56,56),(0,0,24,24),64,64,texels,bpp=d.bpp)
        for (x,y),(r,g,b,a) in quad.items():
            assert a==1.
            if d.bpp==2:
                pixel=struct.pack('<H',(round(r*31)<<11)|(round(g*63)<<5)|round(b*31))
            else:
                pixel=bytes((round(b*255),round(g*255),round(r*255),0))
            self.row(dst+(y*64+x)*d.bpp,d.bpp,pixel)

class RingDD(DriverDD):
    def __init__(self,pe,case):
        DDTest.__init__(self,pe,case)
        self.hal=Board() if self.bpp==4 else RGB(2)
        self.model=StretchModel(self.hal)
    def d3d(self,name,obj,*a):
        if name=='GetCaps':
            assert not self.hal.get(INFO+84)[0]&0x200
            self.put(a[0]+4,0x4400240,0,0x200,0x28000)
            return 0
        return super().d3d(name,obj,*a)

with pefile.PE(str(BIN/'j19dd7.exe')) as pe:
    for case in ('stretch','stretch565'):
        client=RingDD(pe,case)
        client.uc.emu_start(client.entry,0,timeout=10000000,count=2000000)
        assert client.exit_code==0 and not client.live and client.calls.count('Unlock')==3
        assert b'stretch2x_point=PASS' in client.report and b'source_key=PASS' in client.report
        assert client.model.events==['fill']*3+['copy','fill','key']+['fill']*3+['draw']
        assert client.hal.stats()[:3]==(0,0,10)
        client.hal.close()
print('PASS: x86 DD7 EXE -> modeled runtime -> x86 HAL -> BCS/RCS CPU model, RGB565 and 32-bit readbacks (no GPU)')

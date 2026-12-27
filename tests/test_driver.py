"""Run the actual x86 SYS and DLL on Unicorn, with deterministic stub DDIs.
This is a calling-convention, state, and failure-path test. No real Windows
kernel, firmware, GPU, or physical framebuffer is involved.
"""
from pathlib import Path
import struct
import unittest
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP, UC_X86_REG_EIP

BIN = Path(__file__).resolve().parents[1] / "build"
STOP, STUB, MEM, STACK = 0x600000, 0x601000, 0x700000, 0x900000
BASE, GTT, MMIO, SCREEN = 0xf7800000, 0xd0000000, 0xe1000000, 0xe8000000
DX, CI, PKT, STATUS, IN, OUT = [MEM+i*0x2000 for i in range(6)]
NUM, LIST, GET, SET, RESET, MAP, UNMAP = (0x230000 + 4*i for i in
    (0x101, 0x100, 0x102, 0x103, 0x104, 0x116, 0x117))
def word(*v):
    return struct.pack('<'+'I'*len(v), *v)

class Image:
    def __init__(self,path):
        self.uc=Uc(UC_ARCH_X86,UC_MODE_32)
        self.uc.mem_map(STOP,0x10000)
        # The test callback gets one 4 KiB page including the stdcall frame.
        # The page below it is unmapped to catch accidental stack growth.
        # This is a regression budget, not a prediction of XP stack space.
        self.uc.mem_map(MEM,STACK-MEM-8192)
        self.uc.mem_map(STACK-4096,4096)
        self.callbacks={}
        self.uc.hook_add(UC_HOOK_CODE,self.invoke,begin=STUB,end=STUB+0xfff)
        image=pefile.PE(str(BIN/path))
        hdr=image.OPTIONAL_HEADER
        assert hdr.Subsystem==1 and hdr.Magic==0x10b
        assert hdr.CheckSum==image.generate_checksum()
        assert bool(image.FILE_HEADER.Characteristics & 0x2000)==path.endswith(('.dll','.pe'))
        self.uc.mem_map(hdr.ImageBase,hdr.SizeOfImage)
        self.put(hdr.ImageBase,image.get_memory_mapped_image())
        self.entry=hdr.ImageBase+hdr.AddressOfEntryPoint
        for lib in getattr(image,'DIRECTORY_ENTRY_IMPORT',()):
            for imp in lib.imports:
                self.put(imp.address,word(self.bind(getattr(self,imp.name.decode()))))
        image.close()
    def bind(self,fn):
        addr=STUB+len(self.callbacks)*8
        n=fn.__code__.co_argcount-1
        self.callbacks[addr]=(fn,n)
        self.put(addr,struct.pack('<BH',0xc2,4*n))
        return addr
    def invoke(self,uc,pc,length,user):
        fn,n=self.callbacks[pc]
        args=self.get(uc.reg_read(UC_X86_REG_ESP)+4,n)
        uc.reg_write(UC_X86_REG_EAX,fn(*args) or 0)
    def put(self,p,data):
        self.uc.mem_write(p,bytes(data))
    def get(self,p,n=1):
        return struct.unpack('<'+'I'*n,self.uc.mem_read(p,n*4))
    def call(self,addr,*args):
        frame=word(STOP,*args)
        esp=STACK-len(frame)
        self.put(esp,frame)
        self.uc.reg_write(UC_X86_REG_ESP,esp)
        self.uc.emu_start(addr,STOP,count=getattr(self,"instruction_limit",300000))
        assert self.uc.reg_read(UC_X86_REG_EIP)==STOP,'instruction limit'
        assert self.uc.reg_read(UC_X86_REG_ESP)==STACK,'stdcall stack mismatch'
        return self.uc.reg_read(UC_X86_REG_EAX)

class Mini(Image):
    def __init__(self):
        super().__init__('j19mp.sys')
        self.pci=0x0f318086
        self.vga=1
        self.fault=''
        self.rom=bytearray(0x100000)
        self.refcount=self.allocated=self.maps=self.claimed=0
        self.calls=[]
        self.modes={0x110:(800,600,3200),0x122:(1920,1080,7680),0x12a:(800,600,3200),
                    0x11f:(800,600,128),0x130:(1600,900,6400)}
        self.depth16=set()
        self.mapped=set()
        self.pipe=0
        self.reg={}
        self.cb=[self.bind(f) for f in (self.ref,self.deref,self.alloc,self.free,
                                        self.read,self.write,self.bios)]
        assert self.call(self.entry,0x11,0x22)==0
    def VideoPortInitialize(self,drv,path,d,ctx):
        assert (drv,path,ctx)==(0x11,0x22,0)
        self.fn=self.get(d,21)
        assert self.fn[:2]==(84,5) and 0<self.fn[6]<8192
    def VideoPortZeroMemory(self,p,n):
        assert n<32768
        self.put(p,b'\0'*n)
    def VideoPortGetBusData(self,ext,t,slot,out,off,n):
        assert (ext,t,slot,off,n)==(DX,4,0,0,32)
        self.put(out,word(self.pci,7,0x0300000f,0,BASE|4,0,GTT|12,int(self.fault=='above4g')))
        return 32
    def VideoPortGetVgaStatus(self,ext,p):
        self.put(p,word(self.vga))
    def VideoPortGetAccessRanges(self,ext,n,resources,count,p,v,d,s):
        assert not any((n,resources,v,d,s)) and count>=2
        self.claimed+=1
        self.put(p,word(GTT,0,0x10000000,0,BASE,0,0x100000 if self.fault=='short' else 0x400000,0))
    def VideoPortVerifyAccessRanges(self,ext,n,p):
        assert n==p==0
        self.claimed-=1
    def VideoPortGetDeviceBase(self,ext,lo,hi,length,flags):
        assert (lo,hi,length,flags)==(BASE,0,0x200000,0) and self.claimed and self.finding
        return 0 if self.fault=='mmio' else MMIO
    def VideoPortReadRegisterUlong(self,addr):
        assert self.calls[-1][0]==0x4f02
        o=addr-MMIO-0x180000
        assert o in [r+p for r in (0x70008,0x70180,0x70184,0x70188,0x7019c,0x6001c) for p in (0,4096)]
        return self.reg.get(o,0)
    def VideoPortMapMemory(self,ext,lo,hi,n,flags,va):
        assert (lo,hi,self.get(flags)[0],self.get(va)[0])==(GTT,0,0,0)
        assert self.get(n)[0]==self.length
        if self.fault=='map': return 8
        self.maps+=1
        addr=SCREEN
        while addr in self.mapped: addr+=0x02000000
        self.mapped.add(addr)
        self.put(va,word(addr))
        if self.fault=='small_map': self.put(n,word(4096))
    def VideoPortUnmapMemory(self,ext,va,process):
        assert va in self.mapped and not process and self.maps>0
        self.mapped.remove(va)
        self.maps-=1
    def VideoPortQueryServices(self,ext,t,p):
        assert t==4 and self.get(p)[0]==0x10024
        if self.fault=='no_int10': return 1
        self.put(p+4,word(1,*self.cb))
    def ref(self,c): self.refcount+=1
    def deref(self,c): self.refcount-=1
    def alloc(self,c,seg,off,n):
        if self.fault=='alloc': return 8
        self.allocated+=1
        self.put(seg,b'\0\x70')
        self.put(off,b'\0\0')
        if self.fault=='small_buf': self.put(n,word(256))
    def free(self,c,seg,off): self.allocated-=1
    def read(self,c,seg,off,ptr,n):
        addr=seg*16+off
        assert self.allocated==1 and addr+n<=len(self.rom)
        self.put(ptr,self.rom[addr:addr+n])
    def write(self,c,seg,off,ptr,n):
        addr=seg*16+off
        assert self.allocated==1 and addr==0x70000
        self.rom[addr:addr+n]=self.uc.mem_read(ptr,n)
    def bios(self,c,p):
        eax,ebx,ecx,edx,esi,edi,ebp,segs=self.get(p,8)
        self.calls.append((eax,ebx))
        assert self.refcount==1
        addr=16*(segs>>16)+edi
        if eax==0x4f00:
            assert self.rom[addr:addr+4]==b'VBE2'
            self.rom[addr:addr+6]=b'VESA\0\x03'
            if self.fault=='v2': self.rom[addr+5]=2
            struct.pack_into('<HHH',self.rom,addr+14,64,0x7000,256)
            ids=list(self.modes)+[0xffff] if self.fault!='unterminated' else [0x110]*256
            struct.pack_into('<'+'H'*len(ids),self.rom,addr+64,*ids)
        elif eax==0x4f01:
            w,h,pitch=self.modes[ecx]
            b=bytearray(256)
            struct.pack_into('<H',b,0,0x99)
            struct.pack_into('<HHH',b,16,pitch,w,h)
            b[24],b[25],b[27]=1,32,6
            struct.pack_into('<I',b,40,GTT if ecx!=0x130 else GTT+0xffff000)
            struct.pack_into('<H',b,50,pitch)
            b[54:60]=bytes((8,16,8,8,8,0))
            if ecx in self.depth16:
                b[25]=16
                b[54:60]=bytes((5,11,6,5,5,0))
                if self.fault=='555': b[56]=5
            if self.fault=='v2':
                b[31:37]=b[54:60]
                b[50:60]=bytes(10)
            if self.fault=='rgb': b[55]=0
            self.rom[addr:addr+256]=b
        elif eax==0x4f02:
            assert ebx&0x4000
            w,h,pitch=self.modes[ebx&0x1ff]
            self.length=pitch*h
            delta=self.pipe*4096
            fmt=0x94000000 if (ebx&511) in self.depth16 else 0x98000000
            if self.fault=='wrong_format': fmt=0x98000000
            self.reg={i+delta:x for i,x in [(0x70008,0xc0000000),(0x70180,fmt),
                   (0x6001c,((w-1)<<16)|(h-1)),(0x70188,pitch),(0x7019c,0),(0x70184,0)]}
            for f,r,x in [('bad_pitch',0x70188,0),('other_fb',0x7019c,4096),
                          ('tiled',0x70180,0x98000400),('inactive',0x70008,0x80000000),
                          ('lin_offset',0x70184,64),('size',0x6001c,0)]:
                if self.fault==f: self.reg[r+delta]=x
        else: assert eax==3
        self.put(p,word(0x14f if self.fault=='set_fail' and eax==0x4f02 else 0x4f))
    def find(self):
        self.put(CI,word(128))
        self.finding=True
        rc=self.call(self.fn[2],DX,0,0,CI,CI+256)
        self.finding=False
        if not rc: assert self.call(self.fn[3],DX)&255==1
        return rc
    def io(self,code,data=b'',cap=0):
        self.put(IN,data)
        self.put(PKT,word(code,STATUS,IN if data else 0,len(data),OUT if cap else 0,cap))
        self.put(STATUS,word(0xcccccccc,0xcccccccc))
        assert self.call(self.fn[5],DX,PKT)&255==1
        rc,n=self.get(STATUS,2)
        assert n<=cap and (not rc or not n)
        assert self.refcount==self.allocated==0
        return rc,bytes(self.uc.mem_read(OUT,n)) if n else b''

class Display(Image):
    """Mock the GDI engine. Forward its port requests to a second x86 CPU."""
    def __init__(self,mini):
        super().__init__('j19disp.dll')
        self.mini=mini
        self.heap=MEM+0x20000
        self.live=set()
        self.pals=self.surfs=0
        self.bitmaps=[]
        self.fallback=[]
        assert self.call(self.entry,0x30101,8,CI)==0
        assert self.call(self.entry,0x30101,12,CI)==1
        ver,n,t=self.get(CI,3)
        assert ver==0x30000 and n==13
        self.f=dict(self.get(t+8*i,2) for i in range(n))
        assert set(self.f)=={0,1,2,3,4,5,8,18,19,41,59,60,61}
    def EngAllocMem(self,flags,n,tag):
        p=self.heap
        self.heap+=(n+15)&~15
        self.live.add(p)
        self.put(p,bytes(n))
        return p
    def EngFreeMem(self,ptr): self.live.remove(ptr)
    def EngCreatePalette(self,kind,n,cols,r,g,b):
        self.palette=(r,g,b)
        assert self.palette in ((0xff0000,0xff00,0xff),(0xf800,0x7e0,31))
        self.pals+=1
        return 88
    def EngDeletePalette(self,pal):
        assert pal==88
        self.pals-=1
        return 1
    def EngCreateBitmap(self,w,h,pitch,fmt,flags,pixels):
        assert fmt==(4 if self.palette[2]==31 else 6) and flags&1 and pixels in self.mini.mapped and self.mini.maps>=1
        if self.mini.fault=='bitmap': return 0
        self.bitmaps.append((w,h,pitch))
        self.surfs+=1
        return 77
    def EngAssociateSurface(self,surface,device,hooks):
        assert (surface,device,hooks)==(77,66,0x401)
        return int(self.mini.fault!='associate')
    def EngDeleteSurface(self,surface):
        assert surface==77
        self.surfs-=1
        return 1
    def EngDeviceIoControl(self,port,code,arg,n,result,cap,written):
        assert port==55
        payload=bytes(self.uc.mem_read(arg,n)) if n else b''
        status,data=self.mini.io(code,payload,cap)
        if data: self.put(result,data)
        self.put(written,word(len(data)))
        return status
    def EngBitBlt(self,dst,src,mask,clip,xlate,target,pt,maskpt,brush,origin,rop):
        self.fallback.append(('blt',dst,src,clip,xlate,target,pt,rop))
        return 1
    def EngCopyBits(self,dst,src,clip,xlate,target,pt):
        self.fallback.append(('copy',dst,src,clip,xlate,target,pt))
        return 1
    def start(self,index,expected=((800,600),(1920,1080))):
        n=self.call(self.f[41],55,0,0)
        assert n==len(expected)*220 and self.call(self.f[41],55,219,OUT)==0
        assert self.call(self.f[41],55,n,OUT)==n
        dm=OUT+index*220
        assert self.get(dm+64)[0]>>16==0x0400  # DEVMODEW.dmDriverVersion
        assert self.get(dm+172,2)==expected[index]
        pdev=self.call(self.f[0],dm,0,0,0,512,IN,512,IN+512,0,0,55)
        assert pdev and not (self.get(IN+512)[0]&0x4000)
        # The GDI product has no backend, including after successful mode set.
        for addr in (OUT+1024, OUT+1600, OUT+1700):
            self.put(addr, bytes([0x5a])*416)
        assert not self.call(self.f[59],pdev,OUT+1024,OUT+1600,0,OUT+1700,0)
        assert not self.call(self.f[60],pdev,OUT+1024,OUT+1600,OUT+1700)
        self.call(self.f[61],pdev)
        for addr in (OUT+1024, OUT+1600, OUT+1700):
            assert self.uc.mem_read(addr,416)==bytes([0x5a])*416
        self.call(self.f[1],pdev,66)
        return pdev
    def end(self,pdev):
        self.call(self.f[4],pdev)
        self.call(self.f[2],pdev)
        assert not self.live and not self.surfs and not self.pals and not self.mini.maps

class DriverTests(unittest.TestCase):
    def test_01_require_primary_and_assigned_bars(self):
        for fault in ('wrongID','secondary','above4g','short','mmio'):
            with self.subTest(fault=fault):
                d=Mini()
                d.fault=fault
                if fault=='wrongID': d.pci=0x01628086
                if fault=='secondary': d.vga=0
                self.assertNotEqual(d.find(),0)
                self.assertEqual((d.claimed,d.calls),(0,[]))
    def test_02_modes_and_lengths(self):
        d=Mini()
        self.assertEqual(d.find(),0)
        self.assertEqual(d.io(NUM,cap=7),(122,b''))
        self.assertEqual(d.io(NUM,cap=8),(0,word(2,80)))
        self.assertEqual(d.io(LIST,cap=159),(122,b''))
        self.assertEqual(len(d.io(LIST,cap=160)[1]),160)
        self.assertEqual(d.io(SET,b'123'),(122,b''))
        self.assertEqual(d.io(SET,word(2)),(87,b''))
        self.assertEqual(d.io(GET,cap=80),(1,b''))
        self.assertEqual(d.io(MAP,word(0),16),(87,b''))
        self.assertEqual(d.io(0x23aaaa),(1,b''))
    def test_03_int10_refcounts_and_bad_tables(self):
        for fault in ('no_int10','small_buf','alloc','unterminated','rgb'):
            with self.subTest(fault=fault):
                d=Mini(); d.fault=fault
                self.assertEqual(d.find(),0)
                self.assertEqual(d.io(NUM,cap=8),(55,b''))
                self.assertEqual((d.allocated,d.refcount,d.maps),(0,0,0))
    def test_04_refuse_wrong_scanout(self):
        for fault in ('bad_pitch','other_fb','tiled','inactive','lin_offset','size','set_fail'):
            with self.subTest(fault=fault):
                d=Mini(); d.fault=fault
                self.assertEqual(d.find(),0)
                self.assertEqual(d.io(SET,word(1)),(55,b''))
                self.assertEqual(d.calls[-1],(3,0))
                self.assertEqual(d.io(MAP,word(0),16),(87,b''))
    def test_05_mapping_scope(self):
        d=Mini(); self.assertEqual(d.find(),0)
        self.assertEqual(d.io(SET,word(0xc0000001)),(0,b''))
        self.assertEqual(d.calls[-1],(0x4f02,0xc122))
        self.assertEqual(d.io(GET,cap=80)[1][:20],word(80,1,1920,1080,7680))
        self.assertEqual(d.io(MAP,word(123),16),(87,b''))
        self.assertEqual(d.io(MAP,word(0),15),(122,b''))
        self.assertEqual(d.io(MAP,word(0),16),(0,word(SCREEN,8294400,SCREEN,8294400)))
        self.assertEqual(d.io(MAP,word(0),16),(170,b''))
        self.assertEqual(d.io(SET,word(0)),(170,b''))
        self.assertEqual(d.io(UNMAP,word(SCREEN+4)),(87,b''))
        self.assertEqual(d.io(UNMAP,word(SCREEN)),(0,b''))
        self.assertEqual(d.io(UNMAP,word(SCREEN)),(87,b''))
    def test_06_gdi_through_miniport(self):
        for pipe in (0,1):
            d=Mini(); d.pipe=pipe
            self.assertEqual(d.find(),0)
            g=Display(d)
            for index in (0,1,0):
                p=g.start(index)
                self.assertEqual(g.call(g.f[3],p),77)
                self.assertEqual(g.call(g.f[5],p,0),1)
                self.assertEqual(g.call(g.f[5],p,1),1)
                g.end(p)
            self.assertEqual(g.bitmaps,[(800,600,3200),(1920,1080,7680),(800,600,3200)])
            g.call(g.f[8])
    def test_07_gdi_rollback(self):
        for fault in ('map','small_map','bitmap','associate','set_fail'):
            with self.subTest(fault=fault):
                d=Mini(); d.fault=fault
                self.assertEqual(d.find(),0)
                g=Display(d); p=g.start(1)
                self.assertEqual(g.call(g.f[3],p),0)
                self.assertEqual(d.calls[-1],(3,0))
                g.end(p)
    def test_08_pnp_power(self):
        d=Mini(); self.assertEqual(d.find(),0)
        for index,kind in [(0xffffffff,3),(1,1)]:
            d.put(IN,word(20,128,index,0,0))
            d.put(OUT,word(0,0,0xffffffff))
            self.assertEqual(d.call(d.fn[13],DX,IN,OUT,0,OUT+4,OUT+8),1246)
            self.assertEqual(d.get(OUT,3),(kind,index,0))
        for state,expected in [(1,0),(3,1164)]:
            d.put(IN,word(12,1,state))
            self.assertEqual(d.call(d.fn[12],DX,0xffffffff,IN),expected)
            self.assertEqual(d.call(d.fn[11],DX,0xffffffff,IN),0)

    def test_09_live_desktop_switch(self):
        d=Mini(); self.assertEqual(d.find(),0)
        g=Display(d)
        old=g.start(0)
        self.assertEqual(g.call(g.f[3],old),77)
        self.assertEqual(g.call(g.f[5],old,0),1)
        new=g.start(1)
        self.assertEqual(g.call(g.f[3],new),77)
        self.assertEqual(d.maps,2)
        self.assertEqual(g.call(g.f[5],new,0),1)
        self.assertEqual(g.call(g.f[5],old,1),1)
        g.call(g.f[4],new); g.call(g.f[2],new)
        self.assertEqual(d.mapped,{SCREEN})
        self.assertEqual(d.io(GET,cap=80)[1][:20],word(80,0,800,600,3200))
        g.end(old)

    def test_10_vbe20_layout(self):
        d=Mini(); d.fault='v2'
        self.assertEqual(d.find(),0)
        self.assertEqual(d.io(NUM,cap=8),(0,word(2,80)))
        self.assertEqual(d.io(SET,word(0)),(0,b''))
        self.assertEqual(d.io(GET,cap=80)[1][:20],word(80,0,800,600,3200))

if __name__=='__main__':
    unittest.main(verbosity=2)

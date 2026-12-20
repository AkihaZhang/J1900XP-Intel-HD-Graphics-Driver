"""Exercise the offline x86 command path with the diagnostic's actual vertices.
The D3D9 runtime, translation into DP2 and all rasterization are test doubles.
No GPU execution, no claim of a functioning driver HAL.
"""
import struct
import pefile
from test_tools import MockXP, TARGET, CPU, PITCH, PIXELS
from test_driver import Image, BIN, MEM, IN, OUT

class Encoder(Image):
    def __init__(self):
        super().__init__('trace.pe')
    def encode(self,cmd,vb,bg):
        self.put(IN,cmd)
        self.put(MEM,vb)
        status=self.call(self.entry,IN,len(cmd),MEM,bg,OUT,OUT+24)
        assert status==0
        blt=self.get(OUT,6)
        dw=self.get(OUT+24,17)
        assert blt==(0x54300004,0x03f00000|PITCH,0,0x400040,0x220000,bg)
        assert dw[0]==0x78080003 and dw[1]&0xfff==16 and dw[3]-dw[2]==47
        assert dw[5:10]==(0x78090003,0x02400000,0x11130000,0x02c7000c,0x11110000)
        assert dw[10:]==(0x7b000005,4,3,0,1,0,0)
        verts=bytes(self.uc.mem_read(OUT+24+17*4,48))
        return blt[-1],verts

def pixels(clear,vertices):
    # Flat-colour CPU oracle, using the encoded VF bytes and a 64x64 viewport.
    pts=[]
    colors=set()
    for x,y,z,r,g,b,a in struct.iter_unpack('<fffBBBB',vertices):
        assert z==0.5
        pts.append((32*(x+1),32*(1-y)))
        colors.add((a<<24)|(r<<16)|(g<<8)|b)
    assert len(colors)==1
    fg=colors.pop()
    image=bytearray([0xa5])*(PITCH*64)
    for y in range(64):
        for x in range(64):
            edge=[(bx-ax)*(y-ay)-(by-ay)*(x-ax)
                  for (ax,ay),(bx,by) in zip(pts,pts[1:]+pts[:1])]
            inside=min(edge)>=0 or max(edge)<=0
            struct.pack_into('<I',image,y*PITCH+x*4,fg if inside else clear)
    return bytes(image)

class Trace(MockXP):
    def __init__(self,pe):
        super().__init__(pe,'pass')
        self.cmd=bytearray()
        self.encoder=Encoder()
    def d3d(self,name,obj,*a):
        if name=='SetRenderState':
            self.cmd.extend(struct.pack('<BBHII',8,0,1,*a))
        elif name=='SetTextureStageState':
            self.cmd.extend(struct.pack('<BBHHHI',25,0,1,*a))
        elif name=='Clear':
            self.bg=a[3]
        elif name=='DrawPrimitiveUP':
            # Model a possible DP2 stream. No real XP D3D runtime is captured.
            self.cmd.extend(struct.pack('<BBHII',50,0,1,0,a[3]))
            self.cmd.extend(struct.pack('<BBHIII',52,0,1,a[0],0,a[1]))
            vb=bytes(self.uc.mem_read(a[2],48))
            self.image=pixels(*self.encoder.encode(bytes(self.cmd),vb,self.bg))
        elif name=='GetRenderTargetData':
            assert a==(TARGET,CPU)
            self.uc.mem_write(PIXELS,self.image)
            return 0
        return super().d3d(name,obj,*a)

if __name__=='__main__':
    with pefile.PE(str(BIN/'j19d3d.exe')) as app:
        Trace(app).run(0,'hal_hwvp_triangle=PASS')
    print('PASS: x86 diagnostic -> synthetic DP2 -> x86 Gen7 encoder -> CPU pixel oracle -> 8 samples (no GPU)')

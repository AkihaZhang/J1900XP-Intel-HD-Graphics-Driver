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
        size=40+116+372+PITCH*64
        self.put(OUT,b'\xcc'*(size+4))
        for n,vlen,cap in [(len(cmd)-1,48,size),(len(cmd),47,size),(len(cmd),48,size-1)]:
            assert self.call(self.entry,IN,n,MEM,vlen,OUT,cap)==1
            assert self.uc.mem_read(OUT,size)==b'\xcc'*size
        assert self.call(self.entry,IN,len(cmd),MEM,len(vb),OUT,size)==0
        assert self.get(OUT+size)[0]==0xcccccccc
        blt=self.get(OUT,10)
        dw=self.get(OUT+40,17)
        assert blt[:6]==(0x54300004,0x03f00000|PITCH,0,0x400040,0x201000,bg)
        assert blt[6:]==(0x13004002,0x20b004,1,1)
        assert dw[2]==0x20e040
        assert dw[0]==0x78080003 and dw[1]&0xfff==16 and dw[3]-dw[2]==47
        assert dw[5:10]==(0x78090003,0x02400000,0x11130000,0x02c7000c,0x11110000)
        assert dw[10:]==(0x7b000005,4,3,0,1,0,0)
        verts=bytes(self.uc.mem_read(OUT+40+17*4,48))
        state=self.get(OUT+156,93)
        assert state[16:22]==(0x23000000,blt[4],0x3f003f,PITCH-1,0,65536)
        assert state[32]==64 and state[72:74]==(0,0x3f003f)
        assert state[80:]==(0x782a0000,128,0x78210000,192,0x78230000,256,
                            0x780f0000,288,0x79000002,0,0x3f003f,0,0x211000)
        matrix=struct.unpack('<6f',self.uc.mem_read(OUT+156+48*4,24))
        assert matrix==(32,-32,1,32,32,0)
        image=self.uc.mem_read(OUT+528,64*PITCH)
        assert image==(struct.pack('<I',bg)*64+b'\xa5'*64)*64
        return image,verts,matrix

def pixels(image,vertices,matrix):
    # Flat-colour CPU oracle, using the encoded VF bytes and a 64x64 viewport.
    pts=[]
    colors=set()
    for x,y,z,r,g,b,a in struct.iter_unpack('<fffBBBB',vertices):
        assert z==0.5
        pts.append((matrix[0]*x+matrix[3],matrix[1]*y+matrix[4]))
        colors.add((a<<24)|(r<<16)|(g<<8)|b)
    assert len(colors)==1
    fg=colors.pop()
    for y in range(64):
        for x in range(64):
            edge=[(bx-ax)*(y-ay)-(by-ay)*(x-ax)
                  for (ax,ay),(bx,by) in zip(pts,pts[1:]+pts[:1])]
            inside=min(edge)>=0 or max(edge)<=0
            if inside: struct.pack_into('<I',image,y*PITCH+x*4,fg)
    return bytes(image)

class Trace(MockXP):
    def __init__(self,pe):
        super().__init__(pe,'pass')
        self.cmd=bytearray()
        self.encoder=Encoder()
    def d3d(self,name,obj,*a):
        if name=='SetViewport':
            self.cmd.extend(struct.pack('<BBH',28,0,1)+bytes(self.uc.mem_read(a[0],16)))
        elif name=='SetRenderState':
            self.cmd.extend(struct.pack('<BBHII',8,0,1,*a))
        elif name=='SetTextureStageState':
            self.cmd.extend(struct.pack('<BBHHHI',25,0,1,*a))
        elif name=='Clear':
            self.bg=a[3]
            assert a[:3]==(0,0,1)
            self.cmd.extend(struct.pack('<BBHIIII',42,0,0,a[2]|8,*a[3:]))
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
    print('PASS: x86 diagnostic -> synthetic DP2 -> x86 GGTT + BLT queue + Gen7 state and VF -> CPU triangle oracle -> 8 samples (no GPU)')

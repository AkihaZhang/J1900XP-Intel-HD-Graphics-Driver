"""Run the D16 PE and the x86 HAL with modeled XP, DP2 translation and pixels.
The test feeds the image back to the EXE. No firmware or GPU is involved.
"""
from struct import pack_into, unpack_from
import pefile
from test_driver import BIN
from test_tools import MockXP, OBJECTS, DEVICE, TARGET, CPU, PIXELS, PITCH
from test_d3dhal import op, state, tss
from test_depth import Depth, constant_triangles, fragment_model, z_address
from test_pixel import check_alpha, coverage
from test_eu import run_vs, run_ps

Z=OBJECTS+0x1000
BG=0xff112233
RESULT='hal_hwvp_d16=PASS'

def reference():
    # Paint only the visible parts, independently of the driver's packets.
    image=bytearray(b'\xcd'*(PITCH*64))
    for l,t,r,b,argb in ((0,0,64,64,BG),(6,10,58,54,0xffff0000),(38,21,53,41,0xff0000ff),
                         (12,16,38,48,0xff00ff00),(27,13,48,31,0x8000ffff),(33,19,45,37,0xffffffff)):
        for y in range(t,b):
            for x in range(l,r):
                pack_into('<I',image,y*PITCH+4*x,argb)
    return image

class DepthApp(MockXP):
    report_base='j19depth'
    verdict='hal_hwvp_d16'
    primitive='DrawPrimitiveUP'
    samples=1
    def __init__(self,pe,case,replay=None):
        super().__init__(pe,case)
        self.cmd=bytearray()
        self.vb=bytearray()
        self.record=None
        self.replay=replay
        self.put(Z,Z+16)
        self.put(Z+24,self.stub('Release',1,Z))
        for slot,key,n in ((29,'CreateDepthStencilSurface',9),(39,'SetDepthStencilSurface',2),
                           (75,'SetScissorRect',2)):
            self.put(DEVICE+16+4*slot,self.stub(key,n,DEVICE))
    def d3d(self,name,obj,*a):
        if name==self.case: return 0x8876086c
        if name=='CreateDepthStencilSurface':
            assert a[:6]==(64,64,80,0,0,0) and not a[-1] and Z not in self.live
            self.live.add(Z)
            self.put(a[6],Z)
        elif name=='SetDepthStencilSurface':
            assert a==(Z,) and Z in self.live
            self.cmd+=op(86,1,12)
        elif name=='SetViewport':
            dims=unpack_from('<4Iff',self.uc.mem_read(a[0],24))
            assert dims==(0,0,64,64,0.,1.)
            self.cmd+=op(28,1,*dims[:4])
        elif name=='SetFVF':
            assert a==(0x44,)
            self.cmd+=op(47,1,*a)
        elif name=='SetRenderState':
            if self.case=='fail_z_on' and a==(14,1) and self.vb: return 0x8876086c
            self.cmd+=state(a)
        elif name=='SetTextureStageState':
            assert not a[0]
            self.cmd+=tss(a[1:])
        elif name=='Clear':
            assert a==(0,0,3,BG,0x3f800000,0)
            self.cmd+=op(42,0,11,*a[3:])
        elif name=='SetScissorRect':
            self.cmd+=op(79,1,*unpack_from('<4i',self.uc.mem_read(a[0],16)))
        elif name=='DrawPrimitiveUP':
            assert a[:2]==(5,2) and a[3]==20
            self.cmd+=op(50,1,0,20)+op(59,1,5,len(self.vb),2)
            self.vb+=self.uc.mem_read(a[2],80)
        elif name=='GetRenderTargetData':
            assert a==(TARGET,CPU) and len(self.vb)==480 and not self.record
            self.record=(bytes(self.cmd),bytes(self.vb))
            if self.replay: assert self.record==self.replay[0]
            data=self.replay[1] if self.replay else reference()
            if self.case=='bad_pixel': data[63*PITCH+63*4]^=1
            if self.case=='bad_alpha': data[14*PITCH+28*4+3]^=1
            self.uc.mem_write(PIXELS,bytes(data))
        else:
            return super().d3d(name,obj,*a)
        return 0

def driver(record,device=Depth):
    d=device()
    c=d.new()
    assert not d.z(1) and not d.register(1,12)
    assert d.draw(c,*record,flags=1,fvf=0x44,stride=20,count=24)==(0,0)
    assert d.summary()==(7,7,7)
    zmem=bytearray(8192)
    colors={}
    addresses=set()
    for i in range(7):
        addr,page,cmd=d.depth_plan(i,2 if i else 8,int(i!=5))
        addresses.add(addr)
        check_alpha((page,cmd,None),5,127,bool(i))
        assert coverage(page)==((6,10,58,54) if i else (0,0,64,64))
        verts=constant_triangles(page,cmd)
        inputs=[(v[:4],tuple(x/255 for x in v[4:])) for v in verts]
        for j in (0,2,4):
            p,q=inputs[j:j+2]
            assert run_vs(page[0x300:0x360],(),[p,q])==tuple(a+b for a,b in zip(p,q))
        gradients=tuple(x for channel in inputs[0][1] for x in (0.,0.,0.,channel))
        assert run_ps(page[0x440:0x490],gradients,[0.]*8,[0.]*8)==[inputs[0][1]]*8
        touched=fragment_model(page,cmd,128,zmem,colors)
        assert bool(touched)==(i!=4)
    assert len(addresses)==1 and len(colors)==4096
    image=bytearray(b'\xcd'*(PITCH*64))
    for (x,y),(r,g,b,a) in colors.items():
        pack_into('<4B',image,y*PITCH+x*4,b,g,r,a)
        z=1.
        if 6<=x<58 and 10<=y<54: z=.75
        if 22<=x<53 and 21<=y<41: z=.5
        if 12<=x<38 and 16<=y<48: z=.375
        if 33<=x<45 and 19<=y<37: z=.3125
        assert unpack_from('<H',zmem,z_address(x,y,128))==(round(z*65535),)
    assert image==reference()
    assert not d.step() and not d.end_context(c) and not d.destroy(1) and not d.destroy(0)
    d.close()
    return image

def tests(app):
    cases=[('pass',0,RESULT),('xp_sp2',0,RESULT),('existing',0,'report=j19depth-102.txt'),
           ('no_dll',3,'LoadLibrary'),('no_hal',1,'0x8876086A'),('swvp',1,'Rendering skipped'),
           ('bad_pixel',1,'MISMATCH (63,63)'),('bad_alpha',1,'MISMATCH (28,14)'),
           ('short_pitch',1,'invalid readback buffer'),('wrapper',2,'software_or_vm_name_hint=wine'),
           ('wow64',2,'native_arch=9'),('io_error',3,RESULT)]
    for name in ('CreateRenderTarget','CreateDepthStencilSurface','CreateOffscreenPlainSurface',
                 'SetRenderTarget','SetDepthStencilSurface','SetViewport','SetFVF','SetRenderState',
                 'SetTextureStageState','Clear','SetScissorRect','BeginScene','DrawPrimitiveUP',
                 'fail_z_on','EndScene','GetRenderTargetData','UnlockRect'):
        cases.append((name,1,'0x8876086C'))
    for case,code,line in cases:
        DepthApp(app,case).run(code,line)
    print('PASS: j19depth.exe x86, %d API and failure scenarios (modeled)'%len(cases))

if __name__=='__main__':
    with pefile.PE(str(BIN/'j19depth.exe')) as app:
        tests(app)
        capture=DepthApp(app,'pass')
        capture.run(0,RESULT)
        image=driver(capture.record)
        replay=DepthApp(app,'xp_sp2',(capture.record,image))
        replay.run(0,RESULT)
        assert replay.record==capture.record
        print('PASS: x86 D16 diagnostic -> synthetic DP2 -> x86 HAL -> CPU EU model, 4096 ARGB and depth samples (no GPU)')

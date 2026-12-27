"""Native shader EXE, modeled XP runtime, real x86 HAL, CPU model of both rings."""
from struct import pack_into, unpack_from, iter_unpack
import pefile
from test_driver import BIN
from test_tools import MockXP, OBJECTS, DEVICE, TARGET, CPU, PIXELS, PITCH
from test_d3dhal import op, state, RT
from test_owner import Board
from test_exchange import Model, system, SYSTEM, FULL, WAIT
from test_eu import run_vs
from test_shader import model

RESULT='hal_hwvp_shader20=PASS'
DECL,VS,PS=(OBJECTS+0x400*k for k in (4,5,6))
BG=0xff112233
CREATE={'CreateVertexDeclaration':(DECL,71,3),'CreateVertexShader':(VS,74,27),
        'CreatePixelShader':(PS,54,12)}
BIND={'SetVertexDeclaration':(DECL,73),'SetVertexShader':(VS,76),'SetPixelShader':(PS,56)}

def reference():
    image=bytearray(b'\xcd'*(64*PITCH))
    for y in range(64):
        for x in range(64):
            argb=BG
            if 8<=y<56:
                if 4<=x<28: argb=0xffff0000
                if 36<=x<60: argb=0xff0000ff
            pack_into('<I',image,y*PITCH+4*x,argb)
    return image

class ShaderApp(MockXP):
    create_info=CREATE
    report_base='j19shader'
    verdict='hal_hwvp_shader20'
    samples=1
    def __init__(self,app,case,replay=None):
        super().__init__(app,case)
        self.cmd=bytearray()
        self.vb=bytearray()
        self.record=None
        self.replay=replay
        for obj in (DECL,VS,PS):
            self.put(obj,obj+16)
            self.put(obj+24,self.stub('Release',1,obj))
        for slot,name,n in ((86,'CreateVertexDeclaration',3),(87,'SetVertexDeclaration',2),
                  (91,'CreateVertexShader',3),(92,'SetVertexShader',2),(94,'SetVertexShaderConstantF',4),
                  (106,'CreatePixelShader',3),(107,'SetPixelShader',2),(109,'SetPixelShaderConstantF',4)):
            self.put(DEVICE+16+4*slot,self.stub(name,n,DEVICE))
    def d3d(self,name,obj,*a):
        if name==self.case or (self.vb and 'second_'+name==self.case): return 0x8876086c
        if name=='GetDeviceCaps':
            result=super().d3d(name,obj,*a)
            if result: return result
            self.put(a[2]+196,0xfffe0101 if self.case=='old_vs' else 0xfffe0200,256,
                     0xffff0104 if self.case=='old_ps' else 0xffff0200)
        elif name in self.create_info:
            handle,cmd,n=self.create_info[name]
            size=n*8 if handle==DECL else n*4
            data=self.uc.mem_read(a[0],size)
            if handle!=DECL: assert unpack_from('<I',data,size-4)[0]==0xffff
            self.cmd+=op(cmd,1,5,n if handle==DECL else size)+data
            self.put(a[1],handle)
            assert handle not in self.live
            self.live.add(handle)
        elif name in BIND:
            handle,cmd=BIND[name]
            assert a==(handle,) and handle in self.live
            self.cmd+=op(cmd,1,5)
        elif name in ('SetVertexShaderConstantF','SetPixelShaderConstantF'):
            vs=name.startswith('SetVertex')
            assert not a[0] and a[2]==(4 if vs else 1)
            self.cmd+=op(48 if vs else 57,1,0,a[2])+self.uc.mem_read(a[1],16*a[2])
        elif name=='SetViewport':
            assert unpack_from('<4Iff',self.uc.mem_read(a[0],24))==(0,0,64,64,0.,1.)
            self.cmd+=op(28,1,0,0,64,64)
        elif name=='SetRenderState': self.cmd+=state(a)
        elif name=='Clear':
            assert a==(0,0,1,BG,0x3f800000,0)
            self.cmd+=op(42,0,9,*a[3:])
        elif name=='DrawPrimitiveUP':
            assert a[:2]==(5,2) and a[3]==16 and len(self.vb) in (0,64)
            self.cmd+=op(50,1,0,16)+op(52,1,5,len(self.vb)//16,2)
            self.vb+=self.uc.mem_read(a[2],64)
        elif name=='GetRenderTargetData':
            assert a==(TARGET,CPU) and len(self.vb)==128 and self.vb[:64]==self.vb[64:]
            self.record=bytes(self.cmd),bytes(self.vb)
            if self.replay: assert self.record==self.replay[0]
            pixels=self.replay[1] if self.replay else reference()
            if self.case=='bad_pixel': pixels[8*PITCH+4*4]^=1
            if self.case=='bad_alpha': pixels[55*PITCH+59*4+3]^=1
            if self.case=='shift': pixels[25*PITCH+28*4]^=1
            self.uc.mem_write(PIXELS,bytes(pixels))
        else: return super().d3d(name,obj,*a)
        return 0

def tests(app):
    cases=[('pass',0,RESULT),('xp_sp2',0,RESULT),('existing',0,'report=j19shader-102.txt'),
           ('old_vs',1,'capabilities required'),('old_ps',1,'capabilities required'),
           ('no_dll',3,'LoadLibrary'),('no_hal',1,'0x8876086A'),('swvp',1,'Rendering skipped'),
           ('bad_pixel',1,'MISMATCH (4,8)'),('bad_alpha',1,'MISMATCH (59,55)'),
           ('shift',1,'MISMATCH (28,25)'),('short_pitch',1,'invalid readback buffer'),
           ('wrapper',2,'software_or_vm_name_hint=wine'),('wow64',2,'native_arch=9'),
           ('io_error',3,RESULT)]
    for name in (*CREATE,*BIND,'CreateRenderTarget','CreateOffscreenPlainSurface','SetRenderTarget',
                 'SetViewport','SetRenderState','Clear','BeginScene','DrawPrimitiveUP','EndScene',
                 'SetVertexShaderConstantF','SetPixelShaderConstantF','second_DrawPrimitiveUP',
                 'second_SetVertexShaderConstantF','second_SetPixelShaderConstantF',
                 'GetRenderTargetData','UnlockRect'):
        cases.append((name,1,'0x8876086C'))
    for case,code,line in cases:
        run=ShaderApp(app,case)
        run.run(code,line)
        if case in ('old_vs','old_ps'): assert 'CreateDevice' not in run.calls
    print('PASS: j19shader.exe x86, %d API and failure scenarios (modeled)'%len(cases))

class Panels(Model):
    def render(self,cmd):
        # Follow the actual batch address and walk the modeled GGTT. No
        # dependence on a draw plan, expected coordinates or expected color.
        d=self.d
        base=cmd-4096
        page=bytes(d.uc.mem_read(d.gpu(base,1),4096))
        batch=d.get(d.gpu(cmd,1),249)
        assert batch[11]==0x61010008 and batch[12]==base|0x111
        assert batch[-1]==0x05000000 and batch[-12:-10]==(4,6)
        k=batch.index(0x78150005)
        assert batch[k+1]==2 and batch[k+3]==base+0x201
        vi=batch[batch.index(0x78100004)+1]
        pi=batch[batch.index(0x78200006)+1]
        assert (vi,pi)==(0x300,0x440)
        cols=unpack_from('<16f',page,0x200)
        pos=batch.index(0x78080003)
        stride,vertex,end=batch[pos+1:pos+4]
        assert stride&4095==16 and end==vertex+6*16-1 and vertex==base+0x800
        target=unpack_from('<I',page,0x44)[0]
        assert d.gpu(target,3)==d.dma+d.off(0)
        raw=[((x,y,z,1.),tuple(c/255 for c in (r,g,b,a)))
             for x,y,z,r,g,b,a in iter_unpack('<fff4B',self.row(vertex,96,source=True))]
        sx,sy,_,tx,ty,_=unpack_from('<6f',page,0xc0)
        vertices=[]
        for i in range(0,6,2):
            p,colors=run_vs(page[vi:vi+144],cols,raw[i:i+2])
            for j in (0,4):
                x,y,z,w=p[j:j+4]
                assert w==1. and z==.5
                vertices.append((x/w*sx+tx,y/w*sy+ty,colors[j:j+4]))
        # This scene uses constant inputs, so each SIMD8 lane must agree.
        assert all(v[2]==vertices[0][2] for v in vertices)
        prog=page[pi:pi+17*16]
        ref=(BIN/'texture.fixture').read_bytes()
        assert prog[:64]==ref[0x470:0x4b0]
        assert prog[-16:]==bytes.fromhex('32006005a80f0020800f8d0000140388')
        assert not any(page[pi+len(prog):0x600])
        output=model(prog,None,[vertices[0][2]]*8,False)
        assert len(set(output))==1
        r,g,b,a=output[0]
        pixel=bytes(round(255*t) for t in (b,g,r,a))
        for i in (0,3):
            triangle=vertices[i:i+3]
            for y in range(64):
                for x in range(64):
                    for v,w in zip(triangle,triangle[1:]+triangle[:1]):
                        e=(w[0]-v[0])*(y-v[1])-(w[1]-v[1])*(x-v[0])
                        top_left=w[1]<v[1] or (w[1]==v[1] and w[0]>v[0])
                        if e<0 or (not e and not top_left): break
                    else:
                        assert (x,y) not in self.covered
                        self.covered.add((x,y))
                        self.row(target+256*y+4*x,4,pixel)

def driver(record):
    d=Board()
    m=Panels(d)
    assert not d.create(0,64,64,RT,0xff000000)
    c,hr=d.ctx()
    assert c and not hr
    system(d,1,64,64,PITCH,SYSTEM,True)
    d.put(SYSTEM,b'\xcd'*(64*PITCH))
    assert d.draw(c,*record,flags=1,count=8)==(0,0)
    assert m.events==['fill']
    assert not d.blt(1,FULL,0,FULL,flags=WAIT)
    assert m.events==['fill','draw','draw','copy']
    assert len(m.covered)==2*24*48
    image=bytes(d.uc.mem_read(SYSTEM,64*PITCH))
    assert image==reference()
    assert not d.end_context(c) and not d.destroy(0)
    d.close()
    return image

if __name__=='__main__':
    with pefile.PE(str(BIN/'j19shader.exe')) as app:
        tests(app)
        capture=ShaderApp(app,'pass')
        capture.run(0,RESULT)
        image=driver(capture.record)
        replay=ShaderApp(app,'xp_sp2',(capture.record,image))
        replay.run(0,RESULT)
        assert replay.record==capture.record
        print('PASS: x86 shader EXE, synthetic DP2, x86 HAL, modeled dual rings, VS and PS, 4096 ARGB values and pitch padding (no GPU)')

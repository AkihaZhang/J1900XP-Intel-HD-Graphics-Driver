"""j19tex.exe through the actual x86 driver with modeled XP and DMA.
No Intel GPU or real DirectX runtime executes here."""
from struct import pack_into,unpack_from
import pefile
from test_driver import BIN
from test_tools import DEVICE, OBJECTS, TARGET, CPU, PIXELS, PITCH
from test_d3dhal import op,tss,RT,TEX
from test_shader_app import ShaderApp, DECL, VS, PS, BG
from test_shader import model
from test_scene import raster
from test_exchange import Model, Board, Upload, SYSTEM, SYS_TEX, system, texture, FULL, WAIT

SOURCE,DEFAULT=(OBJECTS+0x400*i for i in (7,8))
TEXELS,ROW=PIXELS+0x8000,28
RESULT='hal_hwvp_texture_shader=PASS'

def reference():
    # Tabulated 8-bit UNORM values, independent of the EXE's integer formula.
    red=(159,175,191,207,223,239,255,255)
    blue=(0,16,32,48,64,80,96,112)
    image=bytearray(b'\xcd'*(64*PITCH))
    for y in range(64):
        for x in range(64):
            color=BG
            if 8<=x<56 and 8<=y<56:
                i=(y-8)//12*4+(x-8)//12
                alpha=191 if i>=8 else blue[i]
                color=alpha<<24|red[i%8]<<16|64<<8|blue[i%8]
            pack_into('<I',image,y*PITCH+x*4,color)
    return image

class TextureApp(ShaderApp):
    report_base='j19tex'
    verdict='hal_hwvp_texture_shader'
    create_info={'CreateVertexDeclaration':(DECL,71,4),
                 'CreateVertexShader':(VS,74,20),'CreatePixelShader':(PS,54,32)}
    def __init__(self,app,case,replay=None):
        super().__init__(app,case,replay)
        self.locked=False
        self.texture=None
        self.uc.mem_write(TEXELS,b'\xa5'*(ROW*4))
        for obj in (SOURCE,DEFAULT):
            self.put(obj,obj+16)
            self.put(obj+24,self.stub('Release',1,obj))
        for obj,slot,name,n in ((DEVICE,23,'CreateTexture',9),(DEVICE,31,'UpdateTexture',3),
             (DEVICE,65,'SetTexture',3),(DEVICE,69,'SetSamplerState',4),
             (SOURCE,19,'LockTexture',5),(SOURCE,20,'UnlockTexture',2)):
            self.put(obj+16+4*slot,self.stub(name,n,obj))

    def d3d(self,name,obj,*a):
        if name=='UnlockTexture':
            assert self.locked and a==(0,)
            self.locked=False
        if name==self.case: return 0x8876086c
        if name=='CreateTexture':
            assert a[:5]==(4,4,1,0,21) and a[5] in (0,2) and not a[-1]
            handle=SOURCE if a[5]==2 else DEFAULT
            if handle==DEFAULT and self.case=='default_alloc': return 0x8007000e
            assert handle not in self.live
            self.put(a[6],handle)
            self.live.add(handle)
        elif name=='LockTexture':
            assert obj==SOURCE and not self.locked and a[0]==0 and a[2:]==(0,0)
            self.locked=True
            pitch={'short_texture':12,'huge_texture':0x7fffffff}.get(self.case,ROW)
            self.put(a[1],pitch,0 if self.case=='null_texture' else TEXELS)
        elif name=='UnlockTexture':
            pass
        elif name=='UpdateTexture':
            assert a==(SOURCE,DEFAULT) and not self.locked and set(a)<=self.live
            self.texture=bytes(self.uc.mem_read(TEXELS,4*ROW))
            for i in range(16):
                begin=i//4*ROW
                at=begin+i%4*4
                assert self.texture[at:at+4]==bytes(255*((i>>c)&1) for c in range(4))
                if i%4==3: assert self.texture[begin+16:begin+ROW]==b'\xa5'*(ROW-16)
            self.cmd+=texture(21,(0,0,4,4),20,0,0)
        elif name=='SetTexture':
            assert a==(0,DEFAULT) and self.texture
            self.cmd+=tss((0,20))
        elif name=='SetSamplerState':
            assert not a[0]
            self.cmd+=tss(({1:13,2:14,5:16,6:17,7:18}[a[1]],a[2]))
        elif name=='SetPixelShaderConstantF':
            assert not a[0] and a[2]==3
            self.cmd+=op(57,1,0,3)+self.uc.mem_read(a[1],48)
        elif name=='DrawPrimitiveUP':
            assert a[:2]==(5,2) and a[3]==24 and not self.vb
            self.cmd+=op(50,1,0,24)+op(52,1,5,0,2)
            self.vb+=self.uc.mem_read(a[2],96)
        elif name=='GetRenderTargetData':
            assert a==(TARGET,CPU) and len(self.vb)==96
            self.record=bytes(self.cmd),bytes(self.vb),self.texture
            if self.replay: assert self.record==self.replay[0]
            image=bytearray(self.replay[1] if self.replay else reference())
            if self.case=='bad_pixel': image[8*PITCH+8*4]^=1
            if self.case=='bad_alpha': image[45*PITCH+24*4+3]^=1
            if self.case=='edge': image[56*PITCH+55*4]^=1
            self.uc.mem_write(PIXELS,bytes(image))
        else: return super().d3d(name,obj,*a)
        return 0

    def run(self,code,expected):
        super().run(code,expected)
        assert not self.locked

def tests(app):
    cases=[('pass',0,RESULT),('xp_sp2',0,RESULT),('existing',0,'report=j19tex-102.txt'),
           ('old_vs',1,'capabilities required'),('old_ps',1,'capabilities required'),
           ('no_dll',3,'LoadLibrary'),('no_hal',1,'0x8876086A'),('swvp',1,'Rendering skipped'),
           ('bad_pixel',1,'MISMATCH (8,8)'),('bad_alpha',1,'MISMATCH (24,45)'),
           ('edge',1,'MISMATCH (55,56)'),('short_pitch',1,'invalid readback buffer'),
           ('wrapper',2,'software_or_vm_name_hint=wine'),('wow64',2,'native_arch=9'),
           ('io_error',3,RESULT),('default_alloc',1,'0x8007000E')]
    for case in ('huge_texture','short_texture','null_texture'):
        cases.append((case,1,'invalid texture lock'))
    for name in (*TextureApp.create_info,'CreateRenderTarget','CreateOffscreenPlainSurface',
                 'CreateTexture','LockTexture','UnlockTexture','UpdateTexture','SetTexture',
                 'SetSamplerState','SetVertexDeclaration','SetVertexShader','SetPixelShader',
                 'SetPixelShaderConstantF','SetRenderTarget','SetViewport','SetRenderState',
                 'Clear','BeginScene','DrawPrimitiveUP','EndScene','GetRenderTargetData','UnlockRect'):
        cases.append((name,1,'0x8876086C'))
    for case,code,line in cases: TextureApp(app,case).run(code,line)
    print('PASS: j19tex.exe x86, %d modeled API and failure scenarios'%len(cases))

class TextureModel(Model):
    def render(self,cmd):
        d=self.d
        base=cmd-4096
        page=bytes(self.row(base,4096,source=True))
        batch=d.get(d.gpu(cmd,1),251)
        assert batch[11:13]==(0x61010008,base|0x111)
        assert batch[-1]==0x05000000 and batch[-12:-10]==(4,6)
        assert batch[batch.index(0x78150005)+1]==0
        assert batch[batch.index(0x78100004)+1]==0x300
        assert batch[batch.index(0x78200006)+1]==0x440
        pos=batch.index(0x78080003)
        stride,vertex,end=batch[pos+1:pos+4]
        assert stride&4095==24 and end==vertex+6*24-1 and vertex==base+0x800
        target=unpack_from('<I',page,0x44)[0]
        src=unpack_from('<I',page,0x704)[0]
        assert d.gpu(target,3)==d.dma+d.off(0) and d.gpu(src,3)==d.dma+d.off(1)
        ps_end=0x440+39*16
        assert not any(page[ps_end:0x700])
        texels=self.row(src,4*64+64)
        image=bytearray()
        for y in range(64): image.extend(self.row(target+256*y,256)+b'\xcd'*(PITCH-256))
        for start in (0,72):
            raster(page,texels,image,self.covered,vertex-base+start,model,ps_end)
        for y in range(64): self.row(target+256*y,256,image[y*PITCH:y*PITCH+256])

def driver(record):
    cmd,vb,texels=record
    d=Board()
    m=TextureModel(d)
    assert not d.create(0,64,64,RT,0xff000000)
    c,hr=d.ctx()
    assert c and not hr
    assert not d.create(1,4,4,TEX,0xff000000) and not d.register(1,20)
    assert not Upload.system(d,2,21,4,4,ROW,SYSTEM,SYS_TEX,True)
    d.put(SYSTEM,texels)
    system(d,3,64,64,PITCH,SYSTEM+65536,True)
    d.put(SYSTEM+65536,b'\xcd'*(64*PITCH))
    result=d.textured(c,cmd,vb)
    assert result==(0,0),result
    assert m.events==['upload'] and d.summary()==(3,1,3)
    assert not d.blt(3,FULL,0,FULL,flags=WAIT)
    assert m.events==['upload','fill','draw','copy']
    assert m.covered=={(x,y) for y in range(8,56) for x in range(8,56)}
    assert d.uc.mem_read(SYSTEM,len(texels))==texels
    image=bytes(d.uc.mem_read(SYSTEM+65536,64*PITCH))
    assert image==reference()
    assert not d.end_context(c)
    d.close()
    return image

if __name__=='__main__':
    with pefile.PE(str(BIN/'j19tex.exe')) as app:
        tests(app)
        capture=TextureApp(app,'pass')
        capture.run(0,RESULT)
        image=driver(capture.record)
        TextureApp(app,'xp_sp2',(capture.record,image)).run(0,RESULT)
        print('PASS: x86 texture EXE, modeled upload, x86 HAL, SIMD8 pixel model and full readback (no GPU)')

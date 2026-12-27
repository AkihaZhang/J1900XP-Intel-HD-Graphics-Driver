"""Real x86 j19scene.exe and HAL. Win32, D3D9 -> DP2 translation, memory,
fences, interpolation and EU execution are independent test models only."""
import struct
import pefile
from test_driver import BIN, word
from test_tools import MockXP, OBJECTS, DEVICE, TARGET, CPU, PIXELS, PITCH
from test_buffers import Buffers, VB, IB
from test_d3dhal import op, state, tss, TEX, RT
from test_eu import run_vs, run_ps, texture_sampler

VERTEX,INDEX,TEXTURE=(OBJECTS+0x400*i for i in (4,5,6))
VA,IA,TA=PIXELS+0x6000,PIXELS+0x7000,PIXELS+0x8000
METHODS={23:('CreateTexture',9),26:('CreateVertexBuffer',7),27:('CreateIndexBuffer',7),
         65:('SetTexture',3),69:('SetSamplerState',4),82:('DrawIndexedPrimitive',7),
         100:('SetStreamSource',5),104:('SetIndices',2)}
TX_PITCH=28
COLORS=(0xff800000,0xff00c000,0xff000040,0xff80c040)
BG=0xffff00ff
RESULT='hal_hwvp_indexed_texture=PASS'
def reference():
    data=bytearray(b'\xcd'*(64*PITCH))
    for y in range(64):
        for x in range(64):
            c=COLORS[(x>=32)+2*(y>=32)] if 8<=x<56 and 8<=y<56 else BG
            struct.pack_into('<I',data,y*PITCH+x*4,c)
    return data

class Scene(MockXP):
    report_base='j19scene'
    verdict='hal_hwvp_indexed_texture'
    primitive='DrawIndexedPrimitive'
    samples=12
    def __init__(self,pe,case,replay=None):
        super().__init__(pe,case)
        self.cmd=bytearray()
        self.record=None
        self.replay=replay
        self.locked=set()
        self.uc.mem_write(TA,b'\xa5'*TX_PITCH*2)
        for obj,methods in (
            (DEVICE,METHODS),
            (VERTEX,{11:('LockVB',5),12:('UnlockVB',1)}),
            (INDEX,{11:('LockIB',5),12:('UnlockIB',1)}),
            (TEXTURE,{19:('LockTexture',5),20:('UnlockTexture',2)})):
            self.put(obj,obj+16)
            for slot,(name,n) in methods.items():
                self.put(obj+16+4*slot,self.stub(name,n,obj))
            if obj!=DEVICE:
                self.put(obj+24,self.stub('Release',1,obj))
    def d3d(self,name,obj,*a):
        if self.case==name:
            if name.startswith('Unlock') and obj in self.locked:
                self.locked.remove(obj)
            return 0x8876086c
        if name=='Release':
            assert obj not in self.locked
        if name in ('CreateTexture','CreateVertexBuffer','CreateIndexBuffer'):
            key,expected={
                'CreateVertexBuffer':(VERTEX,(96,8,0x142,0)),
                'CreateIndexBuffer':(INDEX,(12,8,101,0)),
                'CreateTexture':(TEXTURE,(2,2,1,0,21,1))
            }[name]
            assert a[:-2]==expected and not a[-1] and key not in self.live
            self.live.add(key)
            self.put(a[-2],key)
        elif name in ('LockVB','LockIB','LockTexture'):
            assert obj not in self.locked
            self.locked.add(obj)
            if obj==TEXTURE:
                assert a[0]==0 and a[2:]==(0,0)
                self.put(a[1],4 if self.case=='bad_pitch' else TX_PITCH,TA)
            else:
                assert a[:2]==(0,96 if obj==VERTEX else 12) and not a[3]
                self.put(a[2],0 if self.case=='bad_'+name else VA if obj==VERTEX else IA)
        elif name in ('UnlockVB','UnlockIB','UnlockTexture'):
            self.locked.remove(obj)
        elif name=='SetRenderTarget':
            assert a==(0,TARGET)
            self.cmd+=op(85,1,0,13)
        elif name=='SetViewport':
            self.cmd+=op(28,1,*struct.unpack('<4I',self.uc.mem_read(a[0],16)))
        elif name=='SetFVF':
            assert a==(0x142,)
            self.cmd+=op(47,1,*a)
        elif name=='SetStreamSource':
            assert a==(0,VERTEX,0,24) and not self.locked
            self.cmd+=op(80,1,0,17,*a[2:])
        elif name=='SetIndices':
            assert a==(INDEX,)
            self.cmd+=op(51,1,18,2)
        elif name=='SetTexture':
            assert a==(0,TEXTURE)
            self.cmd+=tss((0,20))
        elif name=='SetRenderState':
            self.cmd+=state(a)
        elif name=='SetTextureStageState':
            assert not a[0]
            self.cmd+=tss(a[1:])
        elif name=='SetSamplerState':
            assert not a[0]
            self.cmd+=tss(({1:13,2:14,5:16,6:17,7:18}[a[1]],a[2]))
        elif name=='Clear':
            assert a[:4]==(0,0,1,BG)
            self.cmd+=op(42,0,9,*a[3:])
        elif name=='DrawIndexedPrimitive':
            assert a==(4,0,0,4,0,2) and not self.locked
            self.cmd+=op(53,1,*a)
            assert self.record is None
            self.record=(bytes(self.cmd),*(bytes(self.uc.mem_read(p,n)) for p,n in
                         ((VA,96),(IA,12),(TA,TX_PITCH*2))))
            if self.replay: assert self.record==self.replay[0]
        elif name=='GetRenderTargetData':
            assert a==(TARGET,CPU) and self.record
            result=self.replay[1] if self.replay else reference()
            if self.case=='bad_pixel': result[16*PITCH+16*4]^=1
            self.uc.mem_write(PIXELS,bytes(result))
        else:
            return super().d3d(name,obj,*a)
        return 0
    def run(self,code,expected):
        super().run(code,expected)
        assert not self.locked

def tests(app):
    cases=[('pass',0,RESULT),('xp_sp2',0,RESULT),('existing',0,'report=j19scene-102.txt'),
           ('no_dll',3,'LoadLibrary'),('no_hal',1,'0x8876086A'),('swvp',1,'Rendering skipped'),
           ('bad_pixel',1,'MISMATCH'),('short_pitch',1,'invalid readback buffer'),
           ('wrapper',2,'software_or_vm_name_hint=wine'),('wow64',2,'native_arch=9'),
           ('bad_pitch',1,'invalid texture lock'),('bad_LockVB',1,'missing lock pointer'),
           ('bad_LockIB',1,'missing lock pointer'),('io_error',3,RESULT)]
    for name in ('CreateVertexBuffer','CreateIndexBuffer','CreateTexture','LockVB','LockIB',
                 'LockTexture','UnlockVB','UnlockIB','UnlockTexture','SetTexture','SetFVF',
                 'SetStreamSource','SetIndices','SetSamplerState','DrawIndexedPrimitive',
                 'BeginScene','EndScene','GetRenderTargetData'):
        cases.append((name,1,'0x8876086C'))
    for case,code,line in cases:
        Scene(app,case).run(code,line)
    print('PASS: j19scene.exe x86, %d API and failure scenarios (modeled)'%len(cases))

def raster(page,texture,image,covered,offset,arithmetic=None,ps_end=0x500):
    # Independently model this one XY-aligned, W=1 scene, integer sample
    # centers and the D3D top-left fill rule. Never call this in the driver.
    vs=page[0x300:0x410]
    ps=page[0x440:ps_end]
    coeff=struct.unpack_from('<48f',page,0x200) if arithmetic is None else ()
    matrix=struct.unpack_from('<6f',page,0xc0)
    assert matrix==(32,-32,1,32,32,0)
    raw=[((x,y,z,1.),tuple(c/255 for c in (r,g,b,a)),(s,t,0.,1.))
         for x,y,z,r,g,b,a,s,t in struct.iter_unpack('<fff4Bff',page[offset:offset+72])]
    vertices=[]
    for i in (0,2):
        output=run_vs(vs,coeff,[raw[i],raw[(i+1)%3]])
        for k in range(2 if i==0 else 1):
            p,color,tex=[r[4*k:4*k+4] for r in output]
            assert p[3]==1. and p[2]==.5
            vertices.append((p[0]*matrix[0]+matrix[3],p[1]*matrix[1]+matrix[4],color+tex[:2]))
    def edge(a,b,x,y):
        return (b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0])
    a,b,c=vertices
    det=edge(a,b,*c[:2])
    assert det==48*48
    gradients=tuple(z for l,m,n in zip(a[2],b[2],c[2]) for z in (m-l,n-l,0.,l))
    sampler=texture_sampler(page,texture,False)
    spans=[]
    for y in range(64):
        for x in range(64):
            weights=[]
            for v,w in ((b,c),(c,a),(a,b)):
                e=edge(v,w,x,y)
                inclusive=w[1]<v[1] or (w[1]==v[1] and w[0]>v[0])
                if e<0 or (not e and not inclusive): break
                weights.append(e/det)
            if len(weights)!=3: continue
            assert (x,y) not in covered
            covered.add((x,y))
            spans.append((y*PITCH+x*4,weights[1],weights[2]))
    for start in range(0,len(spans),8):
        block=spans[start:start+8]
        addresses,u,v=zip(*(block+[block[0]]*(8-len(block))))
        rgba=run_ps(ps,gradients,u,v,sampler,arithmetic)
        for ptr,(r,g,b,a) in zip(addresses[:len(block)],rgba):
            image[ptr:ptr+4]=bytes(round(val*255) for val in (b,g,r,a))

def driver(record):
    cmd,vb,ib,pixels=record
    assert ib==struct.pack('<6H',0,1,2,2,1,3)
    assert pixels==word(0xffff0000,0xff00ff00)+b'\xa5'*20+word(0xff0000ff,0xffffffff)+b'\xa5'*20
    d=Buffers()
    assert not d.create(0,64,64,RT,0xff000000) and not d.register(0,13)
    c,hr=d.ctx()
    assert not hr
    for slot,h,kind,data in ((1,17,VB,vb),(2,18,IB,ib)):
        assert not d.allocate(slot,len(data),kind) and not d.associate(slot,h)
        d.upload(slot,data)
    assert not d.create(3,2,2,TEX,0xff000000) and not d.register(3,20)
    # Model the runtime uploading managed texels to the driver-owned surface.
    hr,addr=d.lock(3,flags=0x20)
    assert not hr
    for y in range(2):
        d.put(addr+y*64,pixels[y*TX_PITCH:y*TX_PITCH+8])
    texture=bytes(d.uc.mem_read(addr,192))
    assert not d.unlock(3)
    assert d.textured(c,cmd,b'')==(0,0) and d.summary()==(2,1,2)
    fill=d.plan(0)
    assert fill[2:4]==(0,0x400040) and fill[5]==BG
    image=bytearray((word(fill[5])*64+b'\xcd'*(PITCH-256))*64)
    covered=set()
    page,encoded,base=d.plan(1)
    assert len(encoded)==92 and encoded[86:88]==(4,6)
    assert struct.unpack_from('<I',page,0x44)[0]==fill[4]!=base
    assert struct.unpack_from('<2I',page,0x708)==(0x10001,63)
    for i in (0,1):
        raster(page,texture,image,covered,encoded[75]-base+72*i)
    assert covered=={(x,y) for y in range(8,56) for x in range(8,56)}
    assert image==reference()
    assert not d.step() and not d.end_context(c)
    assert not d.release(2) and not d.release(1) and not d.destroy(3) and not d.destroy(0)
    d.close()
    return image

if __name__=='__main__':
    with pefile.PE(str(BIN/'j19scene.exe')) as app:
        tests(app)
        capture=Scene(app,'pass')
        capture.run(0,RESULT)
        image=driver(capture.record)
        replay=Scene(app,'xp_sp2',(capture.record,image))
        replay.run(0,RESULT)
        assert replay.record==capture.record
        print('PASS: x86 indexed scene -> synthetic DP2 -> x86 HAL -> CPU EU model, 4096 pixels and row padding, 12 readbacks (no GPU)')

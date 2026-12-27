"""XPDM DD stretch to a typed RCS quad. Execute the HAL in x86 emulation
and independently check screen positions, UVs, coverage and texture samples.
No GPU, desktop, DirectX runtime or arbitrary hardware command input.
"""
import unittest
from struct import pack, pack_into, unpack_from
from test_driver import OUT
from test_hal import Hal, BUSY, UNSUPPORTED, RECT, LOCKED, NOMEM, LOST
from test_d3dhal import D3D, RT, TEX, STATES, TRI
from test_eu import run_vs, run_ps, texture_sampler
from test_pixel import coverage

ASYNC,RESERVED,WAIT,NOWAIT=0x200,0x1000,0x1000000,0x8000000

def pixels(w,h,alpha=False):
    pitch=(w*4+63)&~63
    data=bytearray(b'\xdb'*(pitch*((h+1)&~1)+64))
    for y in range(h):
        for x in range(w):
            pack_into('<4B',data,pitch*y+x*4,x%256,y%256,(2*x+y)%256,(x+3*y)%256 if alpha else 0)
    return data

def f32(x):
    return unpack_from('<f',pack('<f',x))[0]

def check_quad(plan,dest,src,w,h,data,alpha=False,linear=False,bpp=4):
    page,cmd,base=plan
    assert cmd[-5]==6 and cmd[74]&0xfff==28 and coverage(page)==dest
    assert len(cmd)==92 and cmd[39]==0xc0008200 and not any(page[0x180:0x18c])
    assert unpack_from('<2I',page,0x140)==(0x31,3)
    fmt,addr,size,pitch=unpack_from('<4I',page,0x700)
    assert bpp==4 or (bpp==2 and not alpha and not linear)
    assert fmt>>18&511==(256 if bpp==2 else 192 if alpha else 233)
    assert (size,pitch)==((h-1)<<16|(w-1),((w*bpp+63)&~63)-1)
    assert unpack_from('<I',page,0x40)[0]==(0x24000000 if bpp==2 else 0x23000000)
    assert len({addr,base,unpack_from('<I',page,0x44)[0]})==3
    mode,_,_,coords=unpack_from('<4I',page,0x740)
    assert (mode,coords)==(1<<29|int(linear)*0x24000,0x92|int(linear)*0x7e000)
    entries=[]
    dx,dy=dest[2]-dest[0],dest[3]-dest[1]
    sx,sy=src[2]-src[0],src[3]-src[1]
    for i,(u,v) in enumerate(((0,0),(1,0),(0,1),(0,1),(1,0),(1,1))):
        vert=unpack_from('<4fI2f',page,0x800+i*28)
        assert vert==(dest[u*2]-.5,dest[v*2+1]-.5,0.,1.,0xffffffff,
                      f32(src[u*2]/w),f32(src[v*2+1]/h))
        entries.append((vert[:4],(1.,)*4,vert[5:]+(0.,1.)))
    for j in range(0,6,2):
        p,q=entries[j:j+2]
        assert run_vs(page[0x300:0x360],(),[p,q])==tuple(a+b for a,b in zip(p,q))
    sampler=texture_sampler(page,data,sx>dx or sy>dy)
    rgba={}
    for j in (0,3):
        a,b,c=entries[j:j+3]
        grad=(0.,0.,0.,1.)*4+tuple(n for l,m,r in zip(a[2][:2],b[2],c[2])
                                  for n in (m-l,r-l,0.,l))
        samples=[]
        for y in range(dy):
            for x in range(dx):
                # Exact sample-center top-left rule on this axis-aligned quad.
                if ((2*x+1)*dy+(2*y+1)*dx>=2*dx*dy)!=(j==3): continue
                u=(x+.5)/dx
                v=(y+.5)/dy
                if j: u,v=1-v,u+v-1
                samples.append((x,y,u,v))
        for k in range(0,len(samples),8):
            block=samples[k:k+8]
            _,_,u,v=zip(*(block+[block[0]]*(8-len(block))))
            colors=run_ps(page[0x440:0x500],grad,u,v,sampler)
            for (x,y,_,_),pixel in zip(block,colors):
                if linear:
                    want=sampler((src[0]+(x+.5)*sx/dx)/w,(src[1]+(y+.5)*sy/dy)/h)
                    assert max(abs(a-b) for a,b in zip(want,pixel))<1e-6
                else:
                    ix=src[0]+(2*x+1)*sx//(2*dx)
                    iy=src[1]+(2*y+1)*sy//(2*dy)
                    if bpp==2:
                        v,=unpack_from('<H',data,iy*(pitch+1)+ix*2)
                        assert tuple(round(c*n) for c,n in zip(pixel,(31,63,31,1)))==(
                            v>>11,v>>5&63,v&31,1)
                    else:
                        b,g,r,a=unpack_from('<4B',data,iy*(pitch+1)+ix*4)
                        assert pixel==(r/255,g/255,b/255,a/255 if alpha else 1.),(x,y,pixel,ix,iy)
                key=(dest[0]+x,dest[1]+y)
                assert key not in rgba
                rgba[key]=pixel
    assert len(rgba)==dx*dy
    return rgba

class Stretch(unittest.TestCase):
    def test_render_copy(self):
        for alpha in (False,True):
            d=D3D()
            mask=0xff000000 if alpha else 0
            assert not d.create(0,31,29,TEX if alpha else 0x4040,mask)
            assert not d.create(1,64,64,RT if alpha else 0x4040,mask)
            assert not d.create(2,5,3)
            data=pixels(31,29,alpha)
            hr,ptr=d.lock(0,flags=0x20)
            assert not hr
            d.put(ptr,bytes(data))
            assert not d.unlock(0)
            for k,(to,fr) in enumerate((((0,0,62,58),(0,0,31,29)),
                                        ((6,3,57,47),(3,5,20,16)),
                                        ((8,11,18,20),(0,0,30,27)),
                                        ((9,2,25,18),(30,28,31,29)),
                                        ((17,17,52,28),(3,7,24,16)))):
                assert not d.blt(1,to,0,fr,flags=ASYNC|NOWAIT)
                assert d.summary()==(k+1,1,1)
                assert d.lock(0)[0]==d.status(1)==d.status(0)==BUSY
                assert d.status(2)==0 and not d.lock(2)[0] and not d.unlock(2)
                assert d.blt(2,(0,0,2,2),flags=ASYNC|WAIT)==BUSY
                check_quad(d.plan(0),to,fr,31,29,data,alpha)
                assert not d.step() and d.summary()==(k+1,0,0)
            # Equal sizes still go through BCS and use no render allocation.
            assert not d.blt(1,(1,1,4,7),0,(2,2,5,8),flags=ASYNC|RESERVED)
            assert d.summary()==(5,0,0) and not d.step()
            assert d.control(10) and d.get(OUT,7)==(6,0,0,5,6,6,0)
            d.close()

    def test_xp_flags(self):
        for bpp in (2,4):
            d=Hal(bpp)
            r=(1,0,13,14)
            assert not d.create(0) and not d.create(1)
            assert not d.blt(0,r,color=123,flags=ASYNC|RESERVED)
            assert d.status(1,1)==BUSY and d.blt(1,r,0,r,flags=ASYNC)==BUSY
            assert d.blt(1,r,0,r,flags=WAIT|NOWAIT)==UNSUPPORTED
            assert not d.blt(1,r,0,r,flags=WAIT) and d.status(1)==BUSY
            assert not d.step() and not d.set_key(0,0)
            assert not d.blt(1,r,0,r,flags=ASYNC|0x8000) and not d.step()
            assert d.stats()[2]==3
            assert d.blt(1,r,0,(0,0,1,1))==UNSUPPORTED
            d.close()

    def test_invalid_and_rollback(self):
        t,s=(0,0,16,16),(2,2,3,3)
        d=D3D()
        assert not d.create(0) and not d.create(1)
        assert d.blt(0,t,0,s)==UNSUPPORTED
        assert d.blt(1,(1,0,18,16),0,s)==UNSUPPORTED
        assert d.blt(1,t,0,s,flags=0x10000)==UNSUPPORTED
        assert d.blt(1,t,0,(2,2,3,65))==RECT
        assert not d.lock(0)[0] and d.blt(1,t,0,s)==LOCKED and not d.unlock(0)
        for fault,result in ((7,NOMEM),(9,BUSY)):
            d.control(4,fault)
            assert d.blt(1,t,0,s)==result and d.summary()==(0,0,0)
            assert not d.status(0) and not d.status(1)
        d.control(4,0)
        c=d.new(2)
        assert not d.blt(1,t,0,s) and d.draw(c,STATES+TRI)[0]==BUSY
        assert not d.step() and d.draw(c,STATES+TRI)==(0,0)
        assert d.blt(1,t,0,s)==BUSY and not d.step()
        assert not d.blt(1,t,0,s) and not d.destroy(0) and d.summary()==(3,0,0)
        d.close()
        for fault in (10,12):
            d=D3D()
            assert not d.create(0) and not d.create(1)
            d.control(4,fault)
            assert d.blt(1,t,0,s)==LOST and d.status(0)==LOST
            assert d.summary()[1]==1 and d.stats()[4]
            d.control(4,0)
            d.close()
            assert d.summary()[1:]==(0,0)

if __name__=='__main__': unittest.main(verbosity=2)

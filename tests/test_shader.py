"""ps_2_0 tokens -> x86 HAL -> private SIMD8 image. No hardware execution."""
from pathlib import Path
from struct import iter_unpack, pack, unpack
import os
import subprocess
import tempfile
import unittest
from test_d3dhal import (D3D, op, state, tss, TEX, TSTART, TTRI, TRI, STATES,
                         UNPARSED, INVALID, NOMEM, PARAM, UNSUPPORTED)
from test_owner import Board

V=12
OUT=13
DEFV=(0x0200001f,0x80000000,0x900f0000)
TEXLD=(0x0200001f,0x80000000,0xb0030000,0x0200001f,0x90000000,0xa00f0800,
       0x03000042,0x800f0000,0xb0e40000,0xa0e40800)
# (operation,destination,first source,optional second source,saturate)
def alu(opcode,dst,a,b=None,sat=False):
    return opcode,dst,a,b,sat

def output(r):
    return alu(1,OUT,r)

def blob(code,sample=True):
    tokens=[0xffff0200,*DEFV]
    if sample: tokens.extend(TEXLD)
    def source(r):
        if r>=16: return 0xa0e40000+r-16
        return 0x90e40000 if r==V else 0x80e40000+r
    for cmd,dst,a,b,sat in code:
        target=0x800f0000+(0x800 if dst==OUT else dst)+(sat<<20)
        tokens.extend([cmd+((2 if b is None else 3)<<24),target,source(a)])
        if b is not None: tokens.append(source(b))
    return tuple(tokens+[0xffff])

def make(h,tokens):
    return op(54,1,h,len(tokens)*4,*tokens)
def use(h): return op(56,1,h)
def drop(h): return op(55,1,h)

def oracle(code,color,texel,constants):
    temps={V:color,0:texel,**constants}
    for cmd,dst,a,b,sat in code:
        x=temps[a]
        if cmd==1: v=x
        else:
            y=temps[b]
            v=[{2:r+s,3:r-s,5:r*s}[cmd] for r,s in zip(x,y)]
        temps[dst]=[max(0.,min(x,1.)) for x in v] if sat else v
    return tuple(temps[OUT])

def model(program,texels,colors,sample):
    # Independent GRF data flow. Use the established PLN and sampler ABI,
    # then interpret the *actual* x86-generated vector arithmetic.
    regs={}
    for i,c in enumerate(zip(*colors)): regs[12+i]=c
    if sample:
        for i,t in enumerate(zip(*texels)): regs[16+i]=t
    start=(7 if sample else 4)*16
    for op0,fmt,a,b in iter_unpack('<4I',program[start:-16]):
        cmd=op0&0x7fffffff
        assert cmd in (0x00600001,0x00600040,0x00600041)
        dst=(fmt>>21)&127
        if fmt&0xf01fffff==0x200073fd:
            assert op0==0x00600001 and a==0 and 64<=dst<80
            regs[dst]=unpack('<f',pack('<I',b))*8
            continue
        assert 16<=dst<=63 or 124<=dst<=127
        assert a&~0xfe0==0x008d0000
        x=regs[(a>>5)&127]
        if cmd==0x00600001:
            assert fmt&0xf01fffff==0x200003bd and not b
            result=x
        else:
            assert fmt&0xf01fffff==0x200077bd and b&~0x4fe0==0x008d0000
            y=regs[(b>>5)&127]
            if b&0x4000: y=[-v for v in y]
            result=[r*s if cmd==0x00600041 else r+s for r,s in zip(x,y)]
        if op0>>31: result=[max(0.,min(1.,v)) for v in result]
        regs[dst]=result
    return list(zip(*(regs[i] for i in range(124,128))))

def assemble(code,sample,constants):
    # Independent lowering via Mesa source syntax, checked when tools exist.
    asm=Path(os.environ['J19_MESA_TOOLS'])/'i965_asm'
    base=(Path(__file__).resolve().parents[1]/'gen7pipe/eu/modulate_ps.asm').read_text()
    text=base[base.index('pln(8)'):base.index('mul.sat')]
    if not sample: text=text[text.index('pln(8) g12'):]
    uniforms={k:64+4*i for i,k in enumerate(sorted(constants))}
    for k,values in sorted(constants.items()):
        for i,value in enumerate(values):
            bits=unpack('<I',pack('<f',value))[0]
            text+='mov(8) g%d<1>F 0x%08xF { align1 1Q };\n'%(uniforms[k]+i,bits)
    for cmd,dst,a,b,sat in code:
        for c in range(4):
            def reg(r): return 'g'+str((uniforms[r] if r>=16 else {OUT:124,V:12}.get(r,16+4*r))+c)
            name={1:'mov',2:'add',3:'add',5:'mul'}[cmd]+('.sat' if sat else '')
            text+=name+'(8) '+reg(dst)+'<1>F '+reg(a)+'<8,8,1>F'
            if b is not None: text+=' '+('-' if cmd==3 else '')+reg(b)+'<8,8,1>F'
            text+=' { align1 1Q };\n'
    text+=base[base.index('sendc(8)'):]
    with tempfile.TemporaryDirectory() as tmp:
        src,dst=Path(tmp)/'ps.asm',Path(tmp)/'ps.bin'
        src.write_text(text)
        subprocess.run([asm,'-g','byt',src,'-o',dst],check=True)
        return dst.read_bytes()

def check(page,code,sample=True,constants=None):
    constants=constants or {}
    start=0x440
    end=start+16*((7 if sample else 4)+4*(len(code)+len(constants))+1)
    assert end<=0x600 and not any(page[end:0x600])
    program=bytes(page[start:end])
    ref=(Path(__file__).resolve().parents[1]/'build/texture.fixture').read_bytes()
    assert program[:(112 if sample else 64)]==ref[(start if sample else start+48):start+112]
    assert program[-16:]==ref[start+176:start+192]
    if os.environ.get('J19_MESA_TOOLS'): assert program==assemble(code,sample,constants)
    colors=[(i/8,(7-i)/8,.75,.25) for i in range(8)]
    texels=[(.625,.75,i/8,1.) for i in range(8)]
    assert model(program,texels,colors,sample)==[oracle(code,c,t,constants) for c,t in zip(colors,texels)]

COMPLEX=(alu(5,11,0,V),alu(3,1,V,11,True),alu(2,0,0,1),alu(1,2,0,sat=True),output(2))
SIMPLE=(output(0),)
FLAT=(alu(5,7,V,V),output(7))
BIND=tss((0,7))
def setup(cls=Board):
    d=cls()
    c=d.new()
    assert not d.create(1,2,2,TEX,0xff000000) and not d.register(1,7)
    return d,c

class Shaders(unittest.TestCase):
    def test_snapshot(self):
        d,c=setup()
        head=TSTART+BIND+make(17,blob(COMPLEX))
        seq=head+TTRI+use(17)+TTRI+use(0)+drop(17)+make(17,blob(SIMPLE))+use(17)+TTRI
        assert d.textured(c,seq)==(0,0)
        p0,p1,p2=[d.plan(i)[0] for i in range(3)]
        assert p0[0x440:0x500]!=p1[0x440:0x500]
        check(p1,COMPLEX)
        check(p2,SIMPLE)
        assert not d.step()
        assert d.textured(c,TTRI)==(0,0)
        check(d.plan(0)[0],SIMPLE)
        assert not d.step()
        assert d.textured(c,use(0)+drop(17)+TTRI)==(0,0)
        assert d.plan(0)[0][0x440:0x500]==p0[0x440:0x500]
        d.close()
    def test_plain(self):
        d,c=setup()
        cmd=state((7,0),(22,1),(137,0))+BIND+make(21,blob(FLAT,False))+use(21)+TRI
        assert d.draw(c,cmd)==(0,0) and d.validate(c)==(0,1)
        check(d.plan(0)[0],FLAT,False)
        assert not d.destroy(1)
        d.close()
    def test_matrix(self):
        d,c=setup(D3D)
        cases=[]
        for r in range(12):
            for k in (1,2,3,5):
                for sat in (False,True):
                    cases.append((alu(k,r,V,None if k==1 else 0,sat),alu(5,r,r,r),output(r)))
        for i in range(0,len(cases),8):
            group=cases[i:i+8]
            seq=TSTART+BIND+b''.join(make(1,blob(case))+use(1)+TTRI+use(0)+drop(1) for case in group)
            assert d.textured(c,seq)==(0,0)
            for j,case in enumerate(group): check(d.plan(j)[0],case)
            assert not d.step()
        d.close()
    def test_lifetime(self):
        d,c=setup(D3D)
        c2,hr=d.ctx()
        assert c2 and not hr
        create=make(1,blob(SIMPLE))
        assert d.textured(c,TSTART+create+use(1))==(0,0)
        assert d.validate(c)==(UNSUPPORTED,0)
        assert d.textured(c,TTRI)==(UNSUPPORTED,4)
        assert d.textured(c2,use(1))==(UNPARSED,4)
        assert d.textured(c2,make(1,blob(FLAT,False))+use(1))==(0,0)
        assert d.validate(c2)==(0,1)
        assert d.textured(c,BIND+TTRI)==(0,0)
        check(d.plan(0)[0],SIMPLE)
        assert not d.step()
        for bad in (make(0,blob(SIMPLE)),drop(0),drop(1),drop(42),create):
            assert d.textured(c,bad)==(INVALID,4)
        seven=b''.join(make(h,blob(COMPLEX))[4:] for h in range(2,9))
        assert d.textured(c,op(54,7)+seven)==(0,0)
        assert d.textured(c,make(9,blob(SIMPLE)))==(0x8007000e,4)  # DDERR_OUTOFMEMORY
        assert d.textured(c,op(56,2,7,2)+op(55,2,8,1)+TTRI)==(0,0)
        check(d.plan(0)[0],COMPLEX)
        assert not d.step()
        assert d.textured(c,use(1))==(UNPARSED,4)
        assert d.draw(c2,STATES+TRI)==(0,0)
        check(d.plan(0)[0],FLAT,False)
        d.close()
    def test_reject(self):
        d,c=setup(D3D)
        base=blob(SIMPLE)
        prefix=TSTART+BIND+make(101,base)+use(101)+TTRI
        malformed=[(),base[:-1],base+(0xffff,),base[:1]+(0x7ffffffe,)+base[1:],
                   base[:4]+base[7:],blob((output(8),)),blob((alu(2,OUT,V,0),)),
                   blob((alu(1,OUT,0,sat=True),)),blob((output(0),)*2),
                   blob((alu(1,0,V),)*5+(output(0),)),blob((output(V),),False)[:1]+(0xffff,)]
        for k,x in ((0,0xffff0300),(1,0x0300001f),(3,0x90070000),(6,0xb0030001),
                    (7,0x4200001f),(8,0xa0000000),(9,0xa00f0801),(10,0x03010042),
                    (11,0x80070000),(12,0xb0e40001),(13,0xa0e40801),(14,0x12000001),
                    (15,0x800f0801),(16,0x80000000),(16,0x80e42000)):
            malformed.append(base[:k]+(x,)+base[k+1:])
        for body in malformed:
            assert d.textured(c,prefix+make(102,body))==(UNPARSED,4+len(prefix)),body
            assert not any(d.summary())
            assert d.textured(c,use(101))==(UNPARSED,4)
        assert d.textured(c,op(54,1,1,0xffffffff))==(PARAM,4)
        d.control(4,7)
        assert d.textured(c,prefix)[0]==NOMEM
        d.control(4)
        assert d.textured(c,use(101))==(UNPARSED,4)
        assert d.textured(c,prefix)==(0,0)
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

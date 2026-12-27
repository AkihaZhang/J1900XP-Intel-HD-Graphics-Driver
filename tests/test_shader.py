"""ps_2_0 tokens -> x86 HAL -> private SIMD8 image. No hardware execution."""
from pathlib import Path
from struct import iter_unpack, pack, unpack
import os
import subprocess
import tempfile
import unittest
from test_d3dhal import (D3D, op, state, tss, TEX, TSTART, TTRI, TRI, STATES, TVERTS,
                         UNPARSED, INVALID, NOMEM, PARAM, UNSUPPORTED)
from test_owner import Board

V=12
OUT=13
DEFV=(0x0200001f,0x80000000,0x900f0000)
TEXLD=(0x0200001f,0x80000000,0xb0030000,0x0200001f,0x90000000,0xa00f0800,
       0x03000042,0x800f0000,0xb0e40000,0xa0e40800)
# (operation,destination,first source,optional second/third sources,saturate,write mask)
def alu(opcode,dst,a,b=None,sat=False,mask=15,addend=None):
    return opcode,dst,a,b,addend,sat,mask

def read(r):
    return r if isinstance(r,tuple) else (r,'xyzw',False)

def output(r):
    return alu(1,OUT,r)

def blob(code,sample=True):
    tokens=[0xffff0200,*DEFV]
    if sample: tokens.extend(TEXLD)
    def source(r):
        r,channels,neg=read(r)
        reg=0xa0000000+r-16 if r>=16 else 0x90000000 if r==V else 0x80000000+r
        return reg|(int(neg)<<24)|sum('xyzw'.index(ch)<<(16+i*2) for i,ch in enumerate(channels))
    for cmd,dst,a,b,third,sat,mask in code:
        target=0x80000000+(mask<<16)+(0x800 if dst==OUT else dst)+(sat<<20)
        args=[source(t) for t in (a,b,third) if t is not None]
        tokens.extend([cmd+((1+len(args))<<24),target,*args])
    return tuple(tokens+[0xffff])

def make(h,tokens):
    return op(54,1,h,len(tokens)*4,*tokens)
def use(h): return op(56,1,h)
def drop(h): return op(55,1,h)

def oracle(code,color,texel,constants):
    temps={V:color,0:texel,**constants}
    for cmd,dst,a,b,third,sat,mask in code:
        vec=list(temps.get(dst,[None]*4))
        for i in range(4):
            if not mask&(1<<i): continue
            def value(r,j=i):
                k,channels,neg=read(r)
                x=temps[k]['xyzw'.index(channels[j])]
                assert x is not None
                return -x if neg else x
            if cmd in (8,9):
                x=sum(value(a,j)*value(b,j) for j in range(cmd-5))
            else:
                x=value(a)
                if cmd!=1:
                    y=value(b)
                    if cmd==4: x=x*y+value(third)
                    elif cmd==18: x=x*y+(1-x)*value(third)
                    else: x={2:x+y,3:x-y,5:x*y}[cmd]
            vec[i]=max(0.,min(x,1.)) if sat else x
        temps[dst]=vec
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
        assert 16<=dst<=63 or 80<=dst<=113 or 124<=dst<=127
        assert a&~0x4fe0==0x008d0000
        x=regs[(a>>5)&127]
        if a&0x4000: x=[-v for v in x]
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
    bases={**{i:16+4*i for i in range(12)},V:12,OUT:124,**uniforms}
    regs={i:[base+c for c in range(4)] for i,base in bases.items()}
    spare=80
    for cmd,dst,a,b,third,sat,mask in code:
        operands=[read(t) for t in (a,b,third) if t is not None]
        target=bases[dst]
        if any(src==dst and sw!='xyzw' for src,sw,_ in operands):
            target=spare
            spare+=4
        def arg(j,c,flip=False):
            src,sw,neg=operands[j]
            sign='-' if neg^flip else ''
            return ' '+sign+'g%d<8,8,1>F'%regs[src]['xyzw'.index(sw[c])]
        def source(c):
            return ''.join(arg(j,c,j==1 and cmd==3) for j in range(len(operands)))
        dot=cmd in (8,9)
        if dot:
            for c in range(cmd-5):
                text+='mul(8) g%d<1>F'%(113 if c else 112)+source(c)+' { align1 1Q };\n'
                if c: text+='add(8) g112<1>F g112<8,8,1>F g113<8,8,1>F { align1 1Q };\n'
        for c in range(4):
            if not mask&(1<<c): continue
            if cmd in (4,18):
                if cmd==18:
                    text+='add(8) g112<1>F'+arg(1,c)+arg(2,c,True)+' { align1 1Q };\n'
                factor=arg(1,c) if cmd==4 else ' g112<8,8,1>F'
                text+='mul(8) g113<1>F'+arg(0,c)+factor+' { align1 1Q };\n'
                text+=('add.sat' if sat else 'add')+'(8) g%d<1>F g113<8,8,1>F'%(target+c)
                text+=arg(2,c)+' { align1 1Q };\n'
                continue
            name={1:'mov',2:'add',3:'add',5:'mul',8:'mov',9:'mov'}[cmd]+('.sat' if sat else '')
            text+=name+'(8) g%d<1>F'%(target+c)
            text+=' g112<8,8,1>F' if dot else source(c)
            text+=' { align1 1Q };\n'
        regs[dst]=[target+c if mask&(1<<c) else old for c,old in enumerate(regs[dst])]
    text+=base[base.index('sendc(8)'):]
    with tempfile.TemporaryDirectory() as tmp:
        src,dst=Path(tmp)/'ps.asm',Path(tmp)/'ps.bin'
        src.write_text(text)
        subprocess.run([asm,'-g','byt',src,'-o',dst],check=True)
        return dst.read_bytes()

def check(page,code,sample=True,constants=None):
    constants=constants or {}
    start=0x440
    end=start+16*((7 if sample else 4)+sum(x[-1].bit_count()*{4:2,18:3}.get(x[0],1)+{8:5,9:7}.get(x[0],0) for x in code)+4*len(constants)+1)
    limit=0x600 if end<=0x600 else 0x700
    assert end<=limit and not any(page[end:limit])
    program=bytes(page[start:end])
    ref=(Path(__file__).resolve().parents[1]/'build/texture.fixture').read_bytes()
    assert program[:(112 if sample else 64)]==ref[(start if sample else start+48):start+112]
    assert program[-16:]==ref[start+176:start+192]
    if sample: assert unpack('<I',page[0x700:0x704])[0] in (0x23000000,0x23a40000)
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
    def test_swizzle(self):
        d,c=setup(D3D)
        channels=('xyzw','xxxx','yyyy','zzzz','wwww','yzxw','zxyw','wzyx')
        for i,lhs in enumerate(channels):
            # All pairs of legal selectors. Alias r0 as both inputs and
            # output. Four consecutive renames use the last reserved GRF.
            cases=[]
            for j,rhs in enumerate(channels):
                cases.append((alu(2,0,(0,lhs,bool(i&1)),(0,rhs,bool(j&1))),
                              alu(3,0,(V,rhs,False),(0,'wzyx',True)),
                              alu(5,0,(0,'yzxw',True),(V,lhs,True),True),
                              alu(1,0,(0,'zxyw',True)),output(0)))
            cmd=TSTART+BIND+b''.join(make(1,blob(code))+use(1)+TTRI+use(0)+drop(1) for code in cases)
            assert d.textured(c,cmd)==(0,0)
            for index,case in enumerate(cases): check(d.plan(index)[0],case)
            assert not d.step()
        # Shader Model 2.0 limits the final write and disallows arbitrary
        # channel orders, unsupported modifiers and texld swizzles.
        invalid=[blob((alu(1,1,(0,'xyyx',False)),output(1))),
                 blob((output((0,'xxxx',False)),)),blob((output((0,'xyzw',True)),))]
        program=blob((alu(1,1,0),output(1)))
        for i,t in ((16,0x8be40000),(16,0x82e40000),(12,0xb0ff0000)):
            invalid.append(program[:i]+(t,)+program[i+1:])
        for bad in invalid:
            assert d.textured(c,make(1,bad))==(UNPARSED,4)
        d.close()

    def test_masks(self):
        d,c=setup(D3D)
        cases=[]
        for m in range(1,16):
            # Write only selected channels in an aliased register and use
            # both old and new components in the next operation.
            cases.append((alu(1,0,(0,'wzyx',False),mask=m),
                          alu(2,0,(0,'yzxw',False),V,True,m),
                          alu(3,0,V,0,False,m),output(0)))
            if m<15:
                cases.append((alu(1,11,V,mask=m),alu(5,11,0,V,mask=m^15),output(11)))
        for i,ch in enumerate('xyzw'):
            cases.append((alu(1,5,V,mask=1<<i),alu(1,7,(5,ch*4,False)),output(7)))
        for i in range(0,len(cases),8):
            group=cases[i:i+8]
            cmd=TSTART+BIND+b''.join(make(1,blob(x))+use(1)+TTRI+use(0)+drop(1) for x in group)
            assert d.textured(c,cmd)==(0,0)
            for j,code in enumerate(group): check(d.plan(j)[0],code)
            assert not d.step()
        # Undefined components, empty masks and masked output are rejected
        # atomically, even after a valid shader and draw in the same packet.
        bad=[(alu(1,3,V,mask=m),output(3)) for m in range(15)]
        bad+=[(alu(1,OUT,0,mask=m),) for m in range(15)]
        bad+=[(alu(1,2,0,mask=1),alu(1,2,(2,'yyyy',False)),output(2)),
              (alu(1,2,0,mask=1),alu(2,3,V,2),output(3))]
        prefix=make(3,blob(SIMPLE))+use(3)+TTRI
        for code in bad:
            before=d.summary()
            assert d.textured(c,prefix+make(4,blob(code)))==(UNPARSED,4+len(prefix))
            assert d.summary()==before and d.textured(c,use(3))==(UNPARSED,4)
        d.close()

    def test_dots(self):
        d,c=setup(D3D)
        cases=[]
        for k in (8,9):
            for mask in range(1,16):
                cases.append((alu(k,0,(0,'yzxw',True),(V,'wzyx',bool(mask&1)),bool(mask&2),mask),
                              output(0)))
        cases.extend([
            # DP3 does not need w. DP4 with both sources aliased reads
            # every original channel before writing the replicated scalar.
            (alu(1,11,V,mask=7),alu(8,0,11,0),output(0)),
            (alu(9,0,0,0),output(0)),
            # Exactly twenty SIMD8 ALUs, plus prologue and EOT.
            (alu(9,0,0,V,mask=1),alu(9,0,V,0,mask=8),output(0)),
            (alu(8,0,0,16,True,7),output(0))])
        for i in range(0,len(cases),8):
            group=cases[i:i+8]
            cmd=TSTART+BIND+b''.join(make(1,blob(x))+use(1)+TTRI+use(0)+drop(1) for x in group)
            assert d.textured(c,cmd)==(0,0)
            for j,code in enumerate(group):
                check(d.plan(j)[0],code,constants={16:(0.,)*4} if code[-2][3]==16 else None)
            assert not d.step()
        for invalid in ((alu(1,11,V,mask=7),alu(9,0,11,0,mask=1),output(0)),
                        (alu(1,11,V,mask=7),alu(8,0,(11,'wzyx',False),V,mask=1),output(0)),
                        (alu(9,0,0,V),alu(9,0,V,0),alu(9,0,V,0),output(0))):
            assert d.textured(c,make(2,blob(invalid)))==(UNPARSED,4)
        d.close()

    def test_ternary(self):
        d,c=setup(D3D)
        for k in (4,18):
            cases=[]
            for flags in range(8):
                a=(0,'wwww',bool(flags&1))
                b=(V,'yzxw',bool(flags&2))
                third=(0,'wzyx',bool(flags&4))
                cases.append((alu(k,0,a,b,bool(flags&1),flags+1,third),output(0)))
                cases.append((alu(1,1,V),alu(1,2,(0,'zxyw',False)),
                              alu(k,1,0,2,True,15,(1,'wzyx',bool(flags&4))),output(1)))
            for i in range(0,len(cases),8):
                group=cases[i:i+8]
                cmd=TSTART+BIND+b''.join(make(1,blob(x))+use(1)+TTRI+use(0)+drop(1) for x in group)
                assert d.textured(c,cmd)==(0,0)
                for j,code in enumerate(group): check(d.plan(j)[0],code)
                assert not d.step()
            # Third register must be defined. c# has one port, two reads.
            bad=[(alu(k,0,V,0,addend=8),output(0)),
                 (alu(1,1,V,mask=7),alu(k,0,V,0,addend=1),output(0)),
                 (alu(k,0,V,16,addend=17),output(0)),
                 (alu(k,0,16,16,addend=16),output(0)),
                 (alu(k,0,V,0),output(0)),
                 (alu(k,0,0,V,addend=(0,'wxxy',False)),output(0))]
            for code in bad: assert d.textured(c,make(1,blob(code)))==(UNPARSED,4)
        # Four MADs + MOV fit exactly. Two LRP + MAD + MOV also fit.
        m=alu(4,0,0,V,addend=V)
        l=alu(18,0,0,V,addend=V)
        for code in ((m,)*4+(output(0),),(l,l,m,output(0))):
            assert d.textured(c,make(1,blob(code))+use(1)+TTRI+use(0)+drop(1))==(0,0)
            check(d.plan(0)[0],code)
            assert not d.step()
        assert d.textured(c,make(1,blob((l,l,l,output(0)))))==(UNPARSED,4)
        d.close()

    def test_long(self):
        d,c=setup()
        rename=alu(1,0,(0,'wzyx',False))
        short=(rename,)*4+(output(0),)
        large=(rename,)*8+(output(0),)
        # The first extra lane past 0x600, exact end at 0x700, and a
        # single extra lane that must reject the transaction.
        above=(rename,)*4+(alu(1,0,V,mask=1),output(0))
        exact=(alu(9,0,0,V),alu(9,0,V,0),alu(9,0,V,0,mask=7),output(0))
        too_big=exact[:2]+(alu(9,0,V,0),output(0))
        for code,off in ((short,0x600),(above,0x800),(large,0x800),(exact,0x800)):
            cmd=TSTART+BIND+make(1,blob(code))+use(1)+TTRI+use(0)+drop(1)
            assert d.textured(c,cmd)==(0,0)
            page,stream,base=d.plan(0)
            check(page,code)
            assert stream[75:77]==(base+off,base+off+71)
            if code==short:
                vertices=page[off:off+72]
                sampler=page[0x700:0x780]
            assert page[off:off+72]==vertices and page[0x700:0x780]==sampler
            assert not d.step()
        # A single draw with multiple triangles already uses the larger
        # vertex slot. No shader/vertex overlap is permitted there either.
        cmd=TSTART+BIND+make(1,blob(large))+use(1)+op(52,1,4,0,2)+use(0)+drop(1)
        assert d.textured(c,cmd,TVERTS*2)==(0,0)
        page,stream,base=d.plan(0)
        assert stream[75:77]==(base+0x800,base+0x800+143) and page[0x800:0x890]==vertices*2
        check(page,large)
        assert not d.step()
        assert d.textured(c,make(1,blob(too_big)))==(UNPARSED,4)
        assert d.textured(c,use(1))==(UNPARSED,4)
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
                   blob((alu(1,0,V),)*9+(output(0),)),blob((output(V),),False)[:1]+(0xffff,)]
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

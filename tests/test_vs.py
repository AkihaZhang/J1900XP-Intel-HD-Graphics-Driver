"""D3D9 vs_2_0 matrix and passthrough effects on the actual x86 state page."""
from struct import unpack_from
import unittest
from test_d3dhal import (op, state, tss, INVALID, PARAM, UNPARSED, TTRI, TEX, D3D)
from test_decl import create,bind
from test_eu import run_vs
from test_owner import Board
from test_shader import blob,make,use,COMPLEX,check
from test_const import bits

ROWS=((2.,.25,0.,.125),(-.5,1.,0.,.25),(0.,0.,.75,.125),(0.,0.,.25,1.))
def program(tex=True,regs=0):
    data=[0xfffe0200,0x0200001f,0x80000000,0x900f0000,0x0200001f,0x8000000a,0x900f0001]
    if tex: data.extend((0x0200001f,0x80000005,0x900f0002))
    if regs is None: data.extend((0x02000001,0xc00f0000,0x90e40000))
    elif isinstance(regs,int): data.extend((0x03000014,0xc00f0000,0x90e40000,0xa0e40000+regs))
    else:
        for i in (2,0,3,1): data.extend((0x03000009,0xc0000000|(1<<(16+i)),0x90e40000,0xa0e40000+regs[i]))
    data.extend((0x02000001,0xd00f0000,0x90e40001))
    if tex: data.extend((0x02000001,0xe00f0000,0x90e40002))
    return tuple(data+[0xffff])
def func(h,p):
    return op(74,1,h,len(p)*4,*p)
def select(h): return op(76,1,h)
def delete(h): return op(75,1,h)
def const(i,rows):
    return op(48,1,i,len(rows),*(v for r in rows for v in bits(r)))
def setup(d,tex):
    c=d.new()
    if tex: assert not d.create(1,2,2,TEX) and not d.register(1,7)
    fvf=0x142 if tex else 0x42
    hdr=state((7,0),(22,1),(137,1))+(tss((0,7)) if tex else tss((1,2),(2,0)))
    hdr+=create(5,fvf)+bind(5)+op(50,1,0,24 if tex else 16)
    return c,hdr,d.textured if tex else d.draw

def verify(plan,tex,rows):
    page,cmds,base=plan
    n=2 if rows else 0
    assert (cmds[25],cmds[27])==(n,base+0x201 if n else 1)
    assert cmds[39]==0xd8000000 and cmds[42]&2
    columns=unpack_from('<16f',page,0x200) if rows else ()
    assert not any(page[0x200+n*32:0x300])
    if rows: assert columns==sum(rows,())
    vertices=[]
    for k in range(2):
        off=0x600+(24 if tex else 16)*k
        pos=unpack_from('<3f',page,off)+(1.,)
        color=tuple(v/255 for v in page[off+12:off+16])
        vertices.append((pos,color)+( (unpack_from('<2f',page,off+16)+(0.,1.),) if tex else () ))
    end=0x300+16*(9 if rows else 6)
    assert not any(page[end:0x440])
    result=run_vs(page[0x300:end],columns,vertices)
    for i,v in enumerate(vertices):
        pos=v[0] if not rows else tuple(sum(x*y for x,y in zip(r,v[0])) for r in rows)
        assert tuple(r[i*4:i*4+4] for r in result)==(pos,)+v[1:]

class VertexShaders(unittest.TestCase):
    def test_snapshot(self):
        for tex in (False,True):
            d=Board()
            c,head,draw=setup(d,tex)
            if tex: head+=make(5,blob(COMPLEX))+use(5)
            m=func(5,program(tex,252))+select(5)+const(252,ROWS)
            passthrough=func(4,program(tex,None))+select(4)
            alt=func(5,program(tex,(255,252,254,253)))+select(5)
            cmd=head+m+TTRI+const(252,(ROWS[1],))+TTRI+passthrough+TTRI+delete(5)+alt+TTRI
            assert draw(c,cmd)==(0,0)
            for i,rows in enumerate((ROWS,(ROWS[1],)+ROWS[1:],None,(ROWS[3],ROWS[1],ROWS[2],ROWS[1]))):
                plan=d.plan(i)
                verify(plan,tex,rows)
                if tex: check(plan[0],COMPLEX)
            assert not d.step()
            assert draw(c,select(0)+delete(5)+state((137,0))+TTRI)==(0,0)
            assert d.plan(0)[1][25]==6
            d.close()
    def test_reject_and_rollback(self):
        d=D3D()
        c,head,draw=setup(d,True)
        body=program()
        assert draw(c,head+func(1,body)+const(0,ROWS)+select(1))==(0,0)
        prefix=const(1,ROWS)+TTRI
        for bad,err in ((func(1,body),INVALID),(func(0,body),INVALID),(delete(1),INVALID),
                        (select(6),UNPARSED),(op(74,1,3,0xffffffff),PARAM),(op(48,1,4,0),PARAM),
                        (const(253,ROWS),UNPARSED),(const(0xffffffff,ROWS),UNPARSED),
                        (const(4,((0.,1.,float('inf'),0.),)),PARAM)):
            assert draw(c,prefix+bad)==(err,4+len(prefix))
        for p in (body[:-1],body+(1,),program(True,253),program(True,(0,1,2,256)),
                  body[:1]+body[4:],body[:-4]+(0xffff,),body[:1]+(0x7ffffffe,0xffff)):
            assert draw(c,func(2,p))==(UNPARSED,4)
        assert draw(c,TTRI)==(0,0)
        verify(d.plan(0),True,ROWS)
        assert not d.step()
        assert d.draw(c,select(0)+func(2,program(False))+select(2))==(0,0)
        assert draw(c,TTRI)==(PARAM,4)
        d.close()
if __name__=='__main__': unittest.main(verbosity=2)

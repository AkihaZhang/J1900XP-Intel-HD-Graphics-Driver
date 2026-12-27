"""Independent stage-zero D3D operation oracle vs x86-selected BYT EU code."""
from itertools import product
import unittest
from test_d3dhal import D3D, TEX, TSTART, TTRI, tss, UNPARSED
from test_eu import run_ps

# Eleven different expressions. CURRENT and DIFFUSE coincide in stage zero.
FORMS=((2,2,0),(3,2,1),(4,0,2),(7,2,1),(10,2,0),(10,1,2),
       (4,0,1),(4,2,2),(7,1,0),(7,2,2),(10,2,2))
def combine(triple,diffuse,texture):
    op,a,b=triple
    inputs=diffuse,diffuse,texture
    x,y=inputs[a],inputs[b]
    return max(0.,min(1.,{2:x,3:y,4:x*y,7:x+y,10:x-y}[op]))

def check(program,color,alpha):
    # Barycentrics and gradients are dyadic so exact arithmetic is sufficient.
    u=[i/8 for i in range(8)]
    v=[(7-i)/8 for i in range(8)]
    grad=(1.,0.,0.,0., 0.,1.,0.,0., .5,.5,0.,.5, 0.,.5,0.,.25,
          1.,0.,0.,0., 0.,1.,0.,0.)
    def sampler(x,y): return (y,x,.25,.75-x*.5)
    results=run_ps(program,grad,u,v,sampler)
    expected=[]
    for x,y in zip(u,v):
        diffuse=(x,y,.5+.5*(x+y),.25+.5*y)
        expected.append(tuple(combine(f,d,t) for f,d,t in
                         zip((color,)*3+(alpha,),diffuse,sampler(x,y))))
    assert expected==results,(color,alpha,results,expected)

def config(c,a):
    return tss((0,7),*enumerate(c+a,1))

def setup():
    d=D3D()
    c=d.new()
    assert not d.create(1,2,2,TEX,0xff000000) and not d.register(1,7)
    return d,c

class Combinations(unittest.TestCase):
    def test_matrix(self):
        d,c=setup()
        programs=set()
        pairs=list(product(FORMS,repeat=2))
        # Also exercise every legal raw input value on each unit.
        aliases=list(product((2,3,4,7,10),range(3),range(3)))
        for cases in (pairs,list(zip(aliases,reversed(aliases)))):
            for k in range(0,len(cases),8):
                group=cases[k:k+8]
                cmd=TSTART+b''.join(config(rgb,a)+TTRI for rgb,a in group)
                assert d.textured(c,cmd)==(0,0) and d.validate(c)==(0,1)
                for i,(rgb,a) in enumerate(group):
                    page=d.plan(i)[0]
                    ps=bytes(page[0x440:0x500])
                    check(ps,rgb,a)
                    programs.add(ps)
                assert not d.step()
            assert len(programs)==121
        d.close()
    def test_rejection(self):
        d,c=setup()
        rgb,a=FORMS[4],FORMS[8]
        assert d.textured(c,TSTART+config(rgb,a)+TTRI)==(0,0)
        ps=d.plan(0)[0][0x440:0x500]
        assert not d.step()
        for k in range(1,7):
            for v in ((0,1,5,6,8,9,11,0xffffffff) if k in (1,4) else (3,16,34,0xffffffff)):
                prefix=config(FORMS[7],FORMS[2])+TTRI
                assert d.textured(c,prefix+tss((k,v)))==(UNPARSED,4+len(prefix))
                assert d.summary()[1:]==(0,0)
        assert d.textured(c,TTRI)==(0,0)
        assert ps==d.plan(0)[0][0x440:0x500]
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

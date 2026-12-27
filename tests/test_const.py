"""API constants, shader-local definitions and captured EU values."""
from struct import pack,unpack
import unittest
from test_shader import (setup,check,alu,output,V,blob,use,make,UNPARSED,PARAM,
                         TSTART,BIND,TTRI,op)

C0,C7=16,23
CODE=(alu(5,0,0,C0),alu(2,11,C7,0,True),output(11))
BASE=(.125,.5,1.,.75)
NEXT=(.25,.25,.5,1.)
BIAS=(.125,-.25,.5,-.5)
ZERO=(0.,)*4

def bits(vals):
    return unpack('<4I',pack('<4f',*vals))

def define(body,i,vals):
    return body[:1]+(0x05000051,0xa00f0000+i,*bits(vals))+body[1:]

def constants(i,*values):
    return op(57,1,i,len(values),*(v for item in values for v in bits(item)))

class Constants(unittest.TestCase):
    def test_capture(self):
        d,c=setup()
        body=blob(CODE)
        h=TSTART+BIND+make(3,body)+make(4,define(body,7,BIAS))
        h+=use(3)+TTRI+constants(0,BASE)+TTRI+use(4)+TTRI
        h+=constants(7,NEXT)+TTRI+constants(0,NEXT)+TTRI+use(3)+TTRI
        assert d.textured(c,h)==(0,0)
        for i,(base,bias) in enumerate(((ZERO,ZERO),(BASE,ZERO),(BASE,BIAS),(BASE,BIAS),
                                        (NEXT,BIAS),(NEXT,NEXT))):
            check(d.plan(i)[0],CODE,constants={C0:base,C7:bias})
        assert not d.step()
        assert d.textured(c,constants(6,BASE,ZERO)+TTRI)==(0,0)
        check(d.plan(0)[0],CODE,constants={C0:NEXT,C7:ZERO})
        assert not d.step()
        both=op(57,2)+constants(7,BIAS)[4:]+constants(0,BASE)[4:]
        assert d.textured(c,both+TTRI)==(0,0)
        check(d.plan(0)[0],CODE,constants={C0:BASE,C7:BIAS})
        d.close()
    def test_max_program(self):
        d,c=setup()
        # Four live constants and four temporary updates. The last byte
        # of the final RT send is immediately before the texture state.
        table={C0:BASE,C7:NEXT,C0+14:BIAS,C0+31:NEXT}
        code=tuple(alu(2,0,(0,'wzyx',False),reg) for reg in reversed(table))+(output(0),)
        cmd=TSTART+BIND+b''.join(constants(reg-C0,v) for reg,v in table.items())
        cmd+=make(1,blob(code))+use(1)+TTRI
        assert d.textured(c,cmd)==(0,0)
        page,stream,base=d.plan(0)
        assert stream[75]==base+0x800
        check(page,code,constants=table)
        d.close()

    def test_full_bank(self):
        d,c=setup()
        code=(alu(5,0,0,C0+31),alu(3,1,C0+27,0,True),output(1))
        bank=[tuple((i+j)/64. for j in range(4)) for i in range(32)]
        body=blob(code)
        seq=TSTART+BIND+constants(0,*bank)+make(1,body)+use(1)+TTRI
        seq+=make(2,define(body,31,BIAS))+use(2)+TTRI
        assert d.textured(c,seq)==(0,0)
        for i,top in enumerate((bank[31],BIAS)):
            check(d.plan(i)[0],code,constants={C0+27:bank[27],C0+31:top})
        assert not d.step()
        for invalid in (define(body,32,BASE),blob((output(C0+32),))):
            assert d.textured(c,make(3,invalid))==(UNPARSED,4)
        d.close()
    def test_ternary_constants(self):
        d,c=setup()
        reg=C0+31
        code=(alu(4,0,V,0,addend=(reg,'yzxw',True)),
              alu(18,0,(C0,'xxxx',False),0,True,15,(C0,'zxyw',True)),output(0))
        cmd=TSTART+BIND+constants(0,BASE)+constants(31,BIAS)+make(1,blob(code))+use(1)+TTRI
        assert d.textured(c,cmd)==(0,0)
        check(d.plan(0)[0],code,constants={C0:BASE,reg:BIAS})
        assert not d.step()
        # The third source is the sole reference to c31. A uniform update
        # must affect the next snapshot even if sources 0 and 1 do not change.
        assert d.textured(c,constants(31,NEXT)+TTRI)==(0,0)
        check(d.plan(0)[0],code,constants={C0:BASE,reg:NEXT})
        d.close()

    def test_swizzled_constants(self):
        d,c=setup()
        # One shader aliases two different temporary names. The second
        # source of SUB is negated twice, including a constant component.
        code=(alu(5,0,(0,'wzyx',True),(C0+31,'wwww',True)),
              alu(1,11,(0,'zxyw',False)),
              alu(3,11,(11,'yzxw',False),(C0+31,'yyyy',True),True),
              output(11))
        body=define(blob(code),31,BIAS)
        assert d.textured(c,TSTART+BIND+make(8,body)+use(8)+TTRI)==(0,0)
        check(d.plan(0)[0],code,constants={C0+31:BIAS})
        d.close()

    def test_invalid(self):
        d,c=setup()
        body=blob(CODE)
        assert d.textured(c,TSTART+BIND+make(2,body)+use(2)+constants(7,BIAS))==(0,0)
        prefix=constants(0,NEXT)+TTRI
        for bad,err in ((constants(32,BASE),UNPARSED),(constants(31,NEXT,BASE),UNPARSED),
                        (constants(0xffffffff,BASE),UNPARSED),(op(57,1,0,1,2,3),PARAM),
                        (op(57,1,0,0),PARAM),(op(57,1,0,0xffffffff),PARAM),
                        (op(57,1,0,1,0,0,0x7f800000,0),PARAM),
                        (make(1,define(body,0,(0.,0.,float('nan'),1.))),UNPARSED),
                        (make(1,define(define(body,0,BASE),7,NEXT)),UNPARSED),
                        (make(1,blob((alu(5,0,C0,C7),output(0)))),UNPARSED),
                        (make(1,blob((alu(1,1,V),)*5+CODE)),UNPARSED)):
            assert d.textured(c,prefix+bad)==(err,4+len(prefix)),bad.hex()
        assert d.textured(c,TTRI)==(0,0)
        check(d.plan(0)[0],CODE,constants={C0:ZERO,C7:BIAS})
        d.close()

if __name__=='__main__': unittest.main(verbosity=2)

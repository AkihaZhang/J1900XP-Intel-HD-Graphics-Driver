"""Negative controls for the kernel build checks."""
from kernel import inspect_text, parse_frame

def reject(fn,*argv):
    try:
        fn(*argv)
    except ValueError:
        return
    raise AssertionError(argv)

for asm,data in [('fld1','d9 e8'),('movsd xmm0, xmm1','f2 0f 10 c1'),
                 ('emms','0f 77'),('movq mm0, qword ptr [eax]','0f 6f 00'),
                 ('vzeroupper','c5 f8 77'),('rep nop','f3 90'),('ud2','0f 0b')]:
    reject(inspect_text,'  1000: '+data+'  \t'+asm,0x1000,bytes.fromhex(data))
good='  1000: f3 a5   \trep\t movsd dword ptr es:[edi], dword ptr [esi]\n  1002: c3  \tret'
assert inspect_text(good,0x1000,b'\xf3\xa5\xc3')==2
reject(inspect_text,good,0x1000,b'\xf3\xa5\xc3\xcc')
reject(inspect_text,good,0x1000,b'\xf3\xa5\xca')
reject(inspect_text,good,0x2000,b'\xf3\xa5\xc3')
assert parse_frame('src.c:1:foo\t1536\tstatic')[0]==1536
reject(parse_frame,'src.c:1:foo\t1537\tstatic')
reject(parse_frame,'src.c:1:foo\t8\tdynamic')
print('PASS: kernel CPU code and static stack checks, 12 negative controls')

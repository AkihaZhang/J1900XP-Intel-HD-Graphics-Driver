"""Build-time checks on the driver images. No PE code is executed here.

Keep the accepted CPU instruction set deliberately small. EU programs are
data for the GPU, so only cover the bytes of executable PE sections.
"""
import re
import subprocess
from pathlib import Path

import pefile

FRAME_LIMIT = 1536
REGISTER = re.compile(r'\b(?:[xyz]?mm[0-9]+|st(?:\([0-9]\))?|k[0-7])\b')
INTEGER = set("""
adc add and bsf bsr bswap bt btc btr bts call cdq cld cmp cmpxchg cwde dec
div idiv imul inc int3 jmp lea leave mov movsx movzx mul neg nop not or pop
push ret rol ror sar sbb shl shld shr shrd sub test xchg xor
""".split())
for cond in 'a ae b be e g ge l le ne no np ns o p s'.split():
    INTEGER.update(prefix+cond for prefix in ('cmov','j','set'))
STRING = {'movsb','movsw','movsd','stosb','stosw','stosd'}
INSTRUCTION = re.compile(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )*[0-9a-f]{2})\s+(.+)$')

def require(ok,detail):
    if not ok:
        raise ValueError(detail)

def inspect_text(report,start,data):
    offset=count=0
    for line in report.splitlines():
        match=INSTRUCTION.match(line)
        if not match:
            continue
        addr,raw,asm=match.groups()
        raw=bytes.fromhex(raw)
        require(int(addr,16)==start+offset and raw==data[offset:offset+len(raw)],
                'disassembly gap or byte mismatch at '+addr)
        parts=asm.split()
        mnemonic=parts[0]
        if mnemonic=='rep':
            require(len(parts)>1 and parts[1] in STRING,'unexpected REP at '+addr)
        else:
            require(mnemonic in INTEGER|STRING,'unreviewed x86 instruction: '+line)
        # movsd may also be an SSE instruction. Reject vector registers
        # independently of the mnemonic.
        require(not REGISTER.search(asm),'vector or FP operand: '+line)
        offset+=len(raw)
        count+=1
    require(count and offset==len(data),'incomplete executable-section coverage')
    return count

def parse_frame(line):
    origin,size,kind=line.split('\t')
    size=int(size)
    require(kind=='static' and 0<=size<=FRAME_LIMIT,'kernel frame: '+line)
    return size,origin.replace('\x01','')

def audit(image,objects,tools):
    frames=[]
    for obj in objects:
        obj=Path(obj)
        if obj.name=='abi.o':  # translation unit contains only static assertions
            continue
        lines=obj.with_suffix('.su').read_text().splitlines()
        require(lines,'missing kernel stack reports for '+obj.name)
        frames.extend(map(parse_frame,lines))
    with pefile.PE(str(image)) as pe:
        sections=[s for s in pe.sections if s.Characteristics&0x20000000]
        require(len(sections)==1 and sections[0].Name.rstrip(b'\0')==b'.text',
                'unexpected executable section(s)')
        code=sections[0]
        base=pe.OPTIONAL_HEADER.ImageBase+code.VirtualAddress
        require(code.Misc_VirtualSize<=code.SizeOfRawData,'unbacked code')
        data=code.get_data()[:code.Misc_VirtualSize]
    listing=subprocess.check_output([tools/'llvm-objdump','-d','-z','-M','intel',image],text=True)
    count=inspect_text(listing,base,data)
    size,origin=max(frames)
    print(f'{image}: {count} integer CPU instructions ({len(data)} bytes), '
          f'{len(frames)} static frames, largest {size} B at {origin}',flush=True)

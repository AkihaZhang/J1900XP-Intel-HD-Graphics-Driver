"""Run COM bytes with synthetic BIOS/DOS services, never a hardware check."""
from pathlib import Path
from struct import pack_into, pack
from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INTR, UC_HOOK_INSN
from unicorn.x86_const import (
    UC_X86_REG_AX as AX, UC_X86_REG_CX as CX, UC_X86_REG_DX as DX,
    UC_X86_REG_ES as ES, UC_X86_REG_DS as DS, UC_X86_REG_CS as CS,
    UC_X86_REG_DI as DI, UC_X86_REG_SP as SP, UC_X86_REG_SS as SS,
    UC_X86_INS_IN, UC_X86_INS_OUT)

COM = Path(__file__).with_name("j19vbe.com").read_bytes()


XRGB = bytes((8,16,8,8,8,0))
RGB565 = bytes((5,11,6,5,5,0))
RGB555 = bytes((5,10,5,5,5,0))


def run(case, **overrides):
    u = Uc(UC_ARCH_X86, UC_MODE_16)
    u.mem_map(0, 0x100000)
    base = 0x12340
    u.mem_write(base + 0x100, COM)
    for reg in (CS, DS, ES, SS):
        u.reg_write(reg, base >> 4)
    u.reg_write(SP, 0xfffe)
    output, exits, queries = [], [], []

    def bad_io(*args):
        raise AssertionError("unexpected port I/O")

    def interrupt(cpu, num, data):
        get = cpu.reg_read
        ax = get(AX)
        if num == 0x21:
            fn = ax >> 8
            if fn == 0x4c:
                exits.append(ax & 255)
                cpu.emu_stop()
            elif fn == 2:
                output.append(chr(get(DX) & 255))
            elif fn == 9:
                raw = cpu.mem_read(get(DS)*16 + get(DX), 120)
                output.append(raw[:raw.index(b'$')].decode('ascii'))
            else:
                raise AssertionError(fn)
            return
        assert num == 0x10 and ax in (0x4f00, 0x4f01), hex(ax)
        buf = get(ES)*16 + get(DI)
        status = 0x4f
        if ax == 0x4f00:
            assert cpu.mem_read(buf, 4) == b"VBE2"
            if case == "absent":
                cpu.reg_write(AX, 0x014f)
                return
            block = bytearray(512)
            block[:4] = b"VESA" if case != "bad_sig" else b"TEST"
            pack_into("<H", block, 4, 0x200 if case == "v2" else 0x300)
            if case != "null":
                offset, segment = overrides.get("ptr", (0x80, 0xc000))
                pack_into("<HH", block, 14, offset, segment)
            pack_into("<H", block, 18, overrides.get("vram", 256))
            modes = pack("<6H", 3, 0x11b, 0x111, 0x115, 0x118, 0xffff)
            if case == "one":
                modes = pack("<2H", overrides.get("mode", 0x11b), 0xffff)
            if case == "empty":
                modes = pack("<H", 0xffff)
            if case == "max":
                modes = b"\x03\x00"*512 + b"\xff\xff"
            if case == "long":
                modes = b"\x03\x00"*514
            cpu.mem_write(0xc0080, modes)
        else:
            mode = get(CX)
            queries.append(mode)
            block = bytearray(256)
            if mode == 0x118:
                status = 0x014f
            attr = overrides.get("attr", {3:1, 0x115:0x11, 0x118:0}.get(mode, 0x99))
            bpp = overrides.get("bpp", 16 if mode == 0x111 else 32)
            fmt = RGB565 if bpp == 16 else XRGB
            pitch = overrides.get("pitch", 3840 if bpp == 16 else 7680)
            linear = overrides.get("linear", 4096 if bpp == 16 else 8192)
            pack_into("<H", block, 0, attr)
            pack_into("<HHH", block, 16, pitch, overrides.get("width", 1920),
                      overrides.get("height", 1080))
            block[24] = overrides.get("planes", 1)
            block[25] = bpp
            block[27] = overrides.get("model", 6)
            block[31:37] = overrides.get("mask", fmt)
            pack_into("<I", block, 40, overrides.get("addr", 0xe0000000))
            pack_into("<H", block, 50, linear)
            block[54:60] = overrides.get("lin_mask", fmt)
        cpu.mem_write(buf, bytes(block))
        cpu.reg_write(AX, status)
        cpu.reg_write(DS, 0)
        cpu.reg_write(ES, 0)

    u.hook_add(UC_HOOK_INTR, interrupt)
    for insn in (UC_X86_INS_IN, UC_X86_INS_OUT):
        u.hook_add(UC_HOOK_INSN, bad_io, None, 1, 0, insn)
    u.emu_start(base + 0x100, 0xfffff, count=1500000)
    assert len(exits) == 1, "missing DOS exit"
    return exits[0], ''.join(output), queries


def one(**opts):
    result, report, requested = run("one", **opts)
    assert result == 0 and len(requested) == 1, report
    lines = report.splitlines()
    assert len(lines) == 4 and len(lines[2].split()) == 12, report
    return lines[2]


for case, src, p32, p16 in [('v3', 'L', 8192, 4096), ('v2', 'B', 7680, 3840)]:
    result, report, requested = run(case)
    assert result == 0 and requested == [3, 0x11b, 0x111, 0x115, 0x118]
    assert 'VRAM_64K=256' in report
    assert f'011B 0099 1920x1080 32 7680 {p32} E0000000 1/6 {src} 8@16/8@8/8@0 XRGB8888 +' in report, report
    assert f'0111 0099 1920x1080 16 3840 {p16} E0000000 1/6 {src} 5@11/6@5/5@0 RGB565 +' in report
    assert '0115 0011 1920x1080 32 7680 - - 1/6 - - - -' in report
    assert '0118 query failed AX=014F' in report
    assert 'Graphics modes listed: 3  Candidates(+): 2  Fallback(?): 0  IDs: 5' in report
    assert max(map(len, report.splitlines())) <= 79

# 3.0 may return different banked and linear color layouts.
assert one(bpp=16, mask=RGB555).endswith(' L 5@11/6@5/5@0 RGB565 +')
assert one(bpp=16, lin_mask=RGB555).endswith(' L 5@10/5@5/5@0 - -')
assert one(bpp=16, linear=0, lin_mask=RGB555).endswith(' F 5@11/6@5/5@0 RGB565 ?')
assert ' 7680 0 E0000000 1/6 F 8@16/8@8/8@0 XRGB8888 ?' in one(linear=0)
assert 'Fallback(?): 1' in run("one", linear=0)[1]
assert one(bpp=16, linear=0, mask=RGB555).endswith(' F 5@10/5@5/5@0 - -')
assert one(addr=0).endswith(' - - 1/6 - - - -')
assert one(width=1024, height=768, linear=4096, vram=48, addr=0xffd00000).endswith(' +')
assert one(width=1024, height=768, linear=4096, vram=47).endswith(' -')

for bad in [dict(bpp=24), dict(planes=2), dict(model=4), dict(attr=0x91),
            dict(width=639), dict(width=2561), dict(height=479), dict(height=1601),
            dict(linear=7616), dict(linear=7684), dict(linear=16448),
            dict(bpp=16, linear=3776), dict(addr=0xe0000004), dict(addr=0xfffff000),
            dict(vram=0), dict(vram=134), dict(mode=0x200), dict(mode=0xff),
            dict(lin_mask=bytes((8,0,8,8,8,16)))]:
    assert one(**bad).endswith(' -'), bad

assert run("absent")[0] == run("bad_sig")[0] == 1
assert run("null")[0] == 2
for ptr in [(0x3fe, 0), (0x0f, 0xffff), (0xffff, 0x1000)]:
    assert run("one", ptr=ptr)[0] == 2
assert 'Graphics modes listed: 0' in run("empty")[1]
assert 'IDs: 512' in run("max")[1]
code, _, attempts = run("long")
assert code == 2 and len(attempts) == 512
print("DOS COM PASS: RGB565, XRGB8888, VBE 2/3, fallback, bounds, INT 10h queries only")

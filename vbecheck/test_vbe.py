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


def run(case):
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
                pack_into("<HH", block, 14, 0x80, 0xc000)
            modes = pack("<5H", 3, 0x11b, 0x115, 0x118, 0xffff)
            if case == "long":
                modes = b"\x03\x00"*514
            cpu.mem_write(0xc0080, modes)
        else:
            mode = get(CX)
            queries.append(mode)
            block = bytearray(256)
            if mode == 0x118:
                status = 0x014f
            attr = {3: 1, 0x115: 0x11, 0x11b: 0x91, 0x118: 0}[mode]
            pack_into("<H", block, 0, attr)
            pack_into("<HHH", block, 16, 7680, 1920, 1080)
            block[25] = 32
            pack_into("<I", block, 40, 0xe0000000)
            pack_into("<H", block, 50, 8192)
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


for version, pitch in [('v3', 8192), ('v2', 7680)]:
    result, report, requested = run(version)
    assert result == 0 and requested == [3, 0x11b, 0x115, 0x118]
    assert f'011B 0091 1920x1080 32 7680 {pitch}\r\n' in report, report
    assert '0115 0011 1920x1080 32 7680 -\r\n' in report
    assert '0118 query failed AX=014F' in report
    assert 'Graphics modes listed: 2' in report
assert run("absent")[0] == run("bad_sig")[0] == 1
assert run("null")[0] == 2
code, _, attempts = run("long")
assert code == 2 and len(attempts) == 512
print("DOS COM PASS: 6 synthetic VBE cases, only INT 10h 4F00/4F01 and DOS output/exit")

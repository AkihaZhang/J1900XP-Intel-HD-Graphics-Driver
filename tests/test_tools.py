"""Execute the real x86 J19D3D PE against synthetic Win32 and D3D9 calls.

No real OS, driver or GPU is involved. These tests exercise the diagnostic's
decisions and report text, not its compatibility with XP or hardware.
Run python tests/test_tools.py [path/to/j19d3d.exe] with pefile and unicorn.
"""
import re
import struct
import sys
from pathlib import Path

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


# Addresses are inside emulated memory only.
STUBS, OBJECTS, PIXELS, STACK = 0x1100000, 0x1200000, 0x1300000, 0x1400000
API, DEVICE, TARGET, CPU = (OBJECTS + 0x400 * i for i in range(4))
PITCH = 320  # 64 pixels at 4 bytes per pixel plus 64 bytes padding
SYSTEM = r"C:\WINDOWS\system32"
LIB = SYSTEM + r"\d3d9.dll"
FILE, STDOUT, WINDOW = 9, 10, 11

# Argument counts include the COM "this" pointer. Slots follow d3d9.h.
IMPORTS = {
    "CreateWindowExW": 12, "DestroyWindow": 1, "GetSystemMetrics": 1,
    "wvsprintfA": 3, "CloseHandle": 1, "CreateFileA": 7, "ExitProcess": 1,
    "FlushFileBuffers": 1, "FreeLibrary": 1, "GetLastError": 0,
    "GetModuleFileNameW": 3, "GetModuleHandleA": 1, "GetModuleHandleW": 1,
    "GetProcAddress": 2, "GetStdHandle": 1, "GetSystemDirectoryW": 2,
    "GetNativeSystemInfo": 1, "GetVersionExW": 1, "LoadLibraryW": 1, "WriteFile": 5,
    "lstrcatW": 2, "lstrcmpiW": 2,
}
API_METHODS = {
    2: ("Release", 1), 4: ("GetAdapterCount", 1), 5: ("GetAdapterIdentifier", 4),
    14: ("GetDeviceCaps", 4), 16: ("CreateDevice", 7),
}
DEVICE_METHODS = {
    2: ("Release", 1), 9: ("GetCreationParameters", 2), 28: ("CreateRenderTarget", 9),
    32: ("GetRenderTargetData", 3), 36: ("CreateOffscreenPlainSurface", 7),
    37: ("SetRenderTarget", 3), 41: ("BeginScene", 1), 42: ("EndScene", 1),
    43: ("Clear", 7), 47: ("SetViewport", 2), 57: ("SetRenderState", 3),
    67: ("SetTextureStageState", 4), 78: ("GetSoftwareVertexProcessing", 1),
    83: ("DrawPrimitiveUP", 5), 89: ("SetFVF", 2),
}
SURFACE_METHODS = {2: ("Release", 1), 13: ("LockRect", 4), 14: ("UnlockRect", 1)}


class MockXP:
    report_base="j19d3d"
    verdict="hal_hwvp_triangle"
    samples=8
    primitive="DrawPrimitiveUP"
    def __init__(self, pe, case):
        self.case = case
        self.exit_code = None
        self.report = bytearray()
        self.calls = []
        self.live = set()
        self.uc = uc = Uc(UC_ARCH_X86, UC_MODE_32)
        self.stubs = {}
        base = pe.OPTIONAL_HEADER.ImageBase
        self.entry = base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
        uc.mem_map(base, (pe.OPTIONAL_HEADER.SizeOfImage + 4095) & ~4095)
        uc.mem_write(base, pe.get_memory_mapped_image())
        for addr in (STUBS, OBJECTS, PIXELS, STACK):
            uc.mem_map(addr, 0x10000)
        uc.reg_write(UC_X86_REG_ESP, STACK + 0xeffc)
        for dll in pe.DIRECTORY_ENTRY_IMPORT:
            for imp in dll.imports:
                name = imp.name.decode("ascii")
                self.put(imp.address, self.stub(name, IMPORTS[name]))
        self.create9 = self.stub("Direct3DCreate9", 1)
        for obj, methods in ((API, API_METHODS), (DEVICE, DEVICE_METHODS),
                             (TARGET, SURFACE_METHODS), (CPU, SURFACE_METHODS)):
            self.put(obj, obj + 16)
            for slot, (name, argc) in methods.items():
                self.put(obj + 16 + slot * 4, self.stub(name, argc, obj))
        uc.hook_add(UC_HOOK_CODE, self.dispatch, begin=STUBS, end=STUBS + 65535)

    def stub(self, name, argc, obj=None):
        addr = STUBS + len(self.stubs) * 16
        self.stubs[addr] = (name, argc, obj)
        self.uc.mem_write(addr, struct.pack("<BH", 0xc2, 4 * argc))  # stdcall ret
        return addr

    def put(self, addr, *values):
        self.uc.mem_write(addr, struct.pack("<%dI" % len(values), *values))

    def string(self, addr, wide=False):
        width = 2 if wide else 1
        raw = bytes(self.uc.mem_read(addr, 1024))
        end = next(i for i in range(0, 1024, width) if raw[i:i+width] == bytes(width))
        return raw[:end].decode("utf-16-le" if wide else "ascii")

    def write_wide(self, addr, value):
        self.uc.mem_write(addr, (value + "\0").encode("utf-16-le"))
        return len(value)

    def dispatch(self, uc, address, size, data):
        name, argc, obj = self.stubs[address]
        self.calls.append(name)
        sp = uc.reg_read(UC_X86_REG_ESP)
        args = struct.unpack("<%dI" % argc, uc.mem_read(sp + 4, argc * 4))
        if obj is not None:
            check(args[0] == obj and obj in self.live, ("invalid this", name, args))
            result = self.d3d(name, *args)
        else:
            result = self.win32(name, *args)
        uc.reg_write(UC_X86_REG_EAX, result)

    def win32(self, name, *a):
        if name == "ExitProcess":
            self.exit_code = a[0]
            self.uc.emu_stop()
        elif name == "CreateFileA":
            idx = self.calls.count("CreateFileA") - 1
            expected = self.report_base+("-%03d.txt" % idx if idx else ".txt")
            check(self.string(a[0]) == expected and a[4] == 1, "expected CREATE_NEW")
            return 0xffffffff if self.case == "existing" and idx < 102 else FILE
        elif name == "GetLastError":
            return 80 if self.case == "existing" else 1
        elif name == "GetStdHandle":
            return STDOUT
        elif name == "WriteFile":
            if a[0] == FILE:
                self.report.extend(self.uc.mem_read(a[1], a[2]))
            self.put(a[3], a[2])
        elif name == "wvsprintfA":
            # Only the fixed, 32-bit format specifiers used by this tool.
            fmt = self.string(a[1])
            argv = []
            for item in re.findall(r"%\d*l?[usXd]", fmt):
                value, = struct.unpack("<I", self.uc.mem_read(a[2] + 4*len(argv), 4))
                argv.append(self.string(value) if item.endswith("s") else value)
            line = (fmt % tuple(argv)).encode("ascii")
            self.uc.mem_write(a[0], line + b"\0")
            return len(line)
        elif name == "GetSystemDirectoryW":
            return self.write_wide(a[0], SYSTEM)
        elif name == "GetModuleFileNameW":
            return self.write_wide(a[1], LIB)
        elif name == "lstrcatW":
            self.write_wide(a[0], self.string(a[0], True) + self.string(a[1], True))
            return a[0]
        elif name == "lstrcmpiW":
            return int(self.string(a[0], True).lower() != self.string(a[1], True).lower())
        elif name == "LoadLibraryW":
            check(self.string(a[0], True) == LIB, "D3D9 must come from system directory")
            return int(self.case != "no_dll")
        elif name == "GetProcAddress":
            return self.create9 if self.string(a[1]) == "Direct3DCreate9" else 0
        elif name == "GetSystemMetrics":
            return 0
        elif name == "GetNativeSystemInfo":
            self.put(a[0], 9 if self.case == "wow64" else 0)  # AMD64 or Intel x86
        elif name == "GetVersionExW":
            # OSVERSIONINFOEXW: major, minor, build, platform, SP and product type.
            check(self.uc.mem_read(a[0], 4) == struct.pack("<I", 284), "unexpected version struct")
            version = (6, 0, 6002) if self.case == "vista_sp2" else (5, 1, 2600)
            sp = {"xp_sp1": 1, "xp_sp2": 2, "vista_sp2": 2, "wow64": 2}.get(self.case, 3)
            self.put(a[0] + 4, *version, 2)
            self.uc.mem_write(a[0] + 276, struct.pack("<HHHBB", sp, 0, 0, 1, 0))
        elif name == "CreateWindowExW":
            return WINDOW
        elif name == "Direct3DCreate9":
            check(a == (32,), "D3D9 SDK version")
            self.live.add(API)
            return API
        elif name == "FlushFileBuffers" and self.case == "io_error":
            return 0
        return 1

    def d3d(self, name, obj, *a):
        if name == "Release":
            self.live.remove(obj)
        elif name == "GetAdapterCount":
            return 1
        elif name == "GetAdapterIdentifier":
            self.uc.mem_write(a[2], bytes(1100))
            self.uc.mem_write(a[2], b"C:\\PRIVATE\\test.dll\0")
            self.uc.mem_write(a[2]+512, b"Wine mock\0" if self.case == "wrapper" else b"Intel HD\0")
            self.put(a[2]+1064, 0x8086, 0x1234 if self.case == "other" else 0x0f31)
        elif name == "GetDeviceCaps":
            check(a[:2] == (0, 1), "must request HAL")
            if self.case == "no_hal":
                return 0x8876086a  # D3DERR_NOTAVAILABLE
            self.uc.mem_write(a[2], bytes(304))
            self.put(a[2]+28, 0x90000)
        elif name == "CreateDevice":
            check(a[:4] == (0, 1, WINDOW, 0x40), "must request HAL, hardware VP only")
            self.put(a[5], DEVICE)
            self.live.add(DEVICE)
        elif name == "GetCreationParameters":
            self.put(a[0], 0, 1, WINDOW, 0x40)
        elif name == "GetSoftwareVertexProcessing":
            return int(self.case == "swvp")
        elif name == "CreateRenderTarget":
            check(a[:6] == (64, 64, 21, 0, 0, 0), "unsupported render target")
            self.put(a[6], TARGET)
            self.live.add(TARGET)
        elif name == "CreateOffscreenPlainSurface":
            check(a[:4] == (64, 64, 21, 2), "unsupported readback target")
            self.put(a[4], CPU)
            self.live.add(CPU)
        elif name == "SetRenderTarget":
            check(a == (0, TARGET), "wrong render target")
        elif name == "SetFVF":
            check(a == (0x42,), "expected XYZ | diffuse")
        elif name == "Clear":
            check(a[2:4] == (1, 0xffff00ff), "expected magenta background")
        elif name == "DrawPrimitiveUP":
            check(a[:2] == (4, 1) and a[3] == 16, "expected one triangle")
            vertices = list(struct.iter_unpack("<fffI", self.uc.mem_read(a[2], 48)))
            check(vertices == [(x, y, 0.5, 0xff00ff00) for x, y in
                               [(-0.75,-0.75), (0,0.75), (0.75,-0.75)]], "vertex data")
            if self.case == "draw_error":
                return 0x8876086c
        elif name == "GetRenderTargetData":
            check(a == (TARGET, CPU), "readback direction")
            # Synthetic triangle. Only interior/exterior samples matter.
            pixels = bytearray(PITCH * 64)
            for y in range(64):
                for x in range(64):
                    inside = 8 <= y <= 56 and 2 * abs(x - 32) <= y - 8
                    rgb = 0xff00ff00 if inside else 0xffff00ff
                    struct.pack_into("<I", pixels, y * PITCH + x * 4, rgb)
            if self.case == "bad_pixel":
                pixels[32 * PITCH + 32 * 4] ^= 1
            self.uc.mem_write(PIXELS, bytes(pixels))
        elif name == "LockRect":
            check(obj == CPU and a[1:] == (0, 0x10), "lock flags")
            self.put(a[0], 128 if self.case == "short_pitch" else PITCH, PIXELS)
        return 0

    def run(self, code, expected):
        self.uc.emu_start(self.entry, 0, timeout=5000000, count=2000000)
        log = self.report.decode("ascii")
        check(self.exit_code == code and expected in log, (self.case, self.exit_code, log))
        check(not self.live, (self.case, "COM objects leaked", self.live))
        check("PRIVATE" not in log and "GPU execution=UNVERIFIED" in log, log)
        if self.case in ("no_hal", "swvp", "no_dll"):
            check(self.primitive not in self.calls, self.calls)
        if self.case in ("pass", "xp_sp2", "xp_sp1", "vista_sp2", "wow64"):
            check(log.count(" OK\r\n") == self.samples and "readback_pitch=320" in log, log)
            check(self.verdict+"=PASS" in log, log)
            accepted = int(self.case in ("pass", "xp_sp2"))
            check(f"XP_SP2_OR_SP3_X86={accepted}" in log, log)
            check(f"suspect_or_inconsistent={1 - accepted}" in log, log)
        if self.case == "bad_pixel":
            check(log.count("MISMATCH") == 1 and log.count(" OK\r\n") == self.samples-1, log)
        if self.primitive in self.calls:
            check(self.calls.count("EndScene") == 1, self.calls)
        if "LockRect" in self.calls:
            check(self.calls.count("UnlockRect") == 1, self.calls)


def test_tools(path=None):
    path = path or Path(__file__).resolve().parents[1] / "build" / "j19d3d.exe"
    cases = [
        ("pass", 0, "reported_os=5.1 build=2600 SP=3"),
        ("xp_sp2", 0, "reported_os=5.1 build=2600 SP=2"),
        ("xp_sp1", 2, "reported_os=5.1 build=2600 SP=1"),
        ("vista_sp2", 2, "reported_os=6.0 build=6002 SP=2"),
        ("wow64", 2, "native_arch=9"),
        ("no_hal", 1, "GetDeviceCaps(HAL) hr=0x8876086A"),
        ("swvp", 1, "Rendering skipped"),
        ("draw_error", 1, "DrawPrimitiveUP hr=0x8876086C"),
        ("bad_pixel", 1, "MISMATCH"),
        ("short_pitch", 1, "invalid readback buffer"),
        ("wrapper", 2, "software_or_vm_name_hint=wine"),
        ("other", 2, "target_id=0"),
        ("no_dll", 3, "LoadLibrary(system d3d9.dll) error"),
        ("io_error", 3, "hal_hwvp_triangle=PASS"),
        ("existing", 0, "report=j19d3d-102.txt"),
    ]
    with pefile.PE(str(path)) as pe:
        check(pe.FILE_HEADER.Machine == 0x14c, "expected an x86 executable")
        for case, code, expected in cases:
            MockXP(pe, case).run(code, expected)
    print("PASS: J19D3D x86, %d mocked Win32/D3D9 scenarios (no OS or GPU)" % len(cases))


if __name__ == "__main__":
    test_tools(*sys.argv[1:])

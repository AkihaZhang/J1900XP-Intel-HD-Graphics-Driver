"""Offline summarizer for HP t628 first-test diagnostic TXT reports.

Reads local j19dd7, j19d3d, j19scene, j19depth, j19shader, and j19tex reports
(including -001..-999 numbered files) from a directory using only the Python 3
standard library. Validates each report independently against the repository's C
output formats without splicing results across adapters or files, redacts raw
driver/description/path strings, and never claims GPU hardware execution.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import os
from pathlib import Path
import re
import stat
import sys

TOOLS = ("j19dd7", "j19d3d", "j19scene", "j19depth", "j19shader", "j19tex")
D3D9_TOOLS = TOOLS[1:]

STATUS_MISSING = "缺失"
STATUS_FAIL = "测试失败"
STATUS_SKIP = "跳过"
STATUS_SUSPECT = "可疑环境"
STATUS_PASS = "候选通过"
STATUS_NON_TARGET = "非目标设备"

TARGET_PCI = "8086:0F31"

MAX_FILE_BYTES = 256 * 1024
MAX_TOTAL_BYTES = 8 * 1024 * 1024
MAX_LINES = 4096
MAX_LINE_CHARS = 1024
MAX_REPORT_FILES = 1024
MAX_DIR_ENTRIES = 10000
MAX_ADAPTERS = 64

# Win32 DirectDraw / Direct3D9 capability bitmasks (ddraw.h / d3d9caps.h / d3d9.h).
DDCAPS_BLT = 0x00000040
DDCAPS_BLTSTRETCH = 0x00000200
DDCAPS_COLORKEY = 0x00400000
DDCAPS_NOHARDWARE = 0x02000000
DDCAPS_BLTCOLORFILL = 0x04000000
DDCKEYCAPS_SRCBLT = 0x00000200
DDFXCAPS_BLTSTRETCHX = 0x00004000
DDFXCAPS_BLTSTRETCHXN = 0x00008000
DDFXCAPS_BLTSTRETCHY = 0x00010000
DDFXCAPS_BLTSTRETCHYN = 0x00020000
DDSCAPS_OFFSCREENPLAIN = 0x00000040
DDSCAPS_SYSTEMMEMORY = 0x00000800
DDSCAPS_VIDEOMEMORY = 0x00004000

D3DDEVCAPS_HWTRANSFORMANDLIGHT = 0x00010000
D3DDEVCAPS_HWRASTERIZATION = 0x00080000
D3DDEVCAPS_PUREDEVICE = 0x00100000
D3DCREATE_PUREDEVICE = 0x00000010
D3DCREATE_SOFTWARE_VERTEXPROCESSING = 0x00000020
D3DCREATE_HARDWARE_VERTEXPROCESSING = 0x00000040
D3DCREATE_MIXED_VERTEXPROCESSING = 0x00000080
D3DCREATE_VP_MASK = (
    D3DCREATE_HARDWARE_VERTEXPROCESSING
    | D3DCREATE_SOFTWARE_VERTEXPROCESSING
    | D3DCREATE_MIXED_VERTEXPROCESSING
)
D3DDEVTYPE_HAL = 1

TOOL_TITLES = {
    "j19dd7": "J19DD7 v3 / XP SP2 or SP3 x86 / target 8086:0F31 / DirectDraw 7 hardware only",
    "j19d3d": "J19D3D v1 / XP SP2 or SP3 x86 / target 8086:0F31 / HAL hardware VP only",
    "j19scene": "J19SCENE v1 / XP SP2 or SP3 x86 / target 8086:0F31 / indexed textured quad",
    "j19depth": "J19DEPTH v1 / XP SP2 or SP3 x86 / target 8086:0F31 / D16 occlusion",
    "j19shader": "J19SHADER v1 / XP SP2 or SP3 x86 / target 8086:0F31 / vs_2_0 + ps_2_0",
    "j19tex": "J19TEX v1 / XP SP2 or SP3 x86 / target 8086:0F31 / UpdateTexture + shaders",
}

TOOL_CASES = {
    "j19d3d": "hal_hwvp_triangle",
    "j19scene": "hal_hwvp_indexed_texture",
    "j19depth": "hal_hwvp_d16",
    "j19shader": "hal_hwvp_shader20",
    "j19tex": "hal_hwvp_texture_shader",
}

SHADER_TOOLS = frozenset(("j19shader", "j19tex"))

UNVERIFIED_LINE = (
    "GPU execution=UNVERIFIED. A wrapper can expose hardware interfaces and spoof IDs."
)

SOFTWARE_MARKERS = (
    "winvbe", "vbemp", "software", "swiftshader", "llvmpipe", "softpipe",
    "swrast", "wine", "dxvk", "dgvoodoo", "d3dref", "virtualbox", "vbox",
    "vmware", "virtio", "qemu", "parallels", "basic render",
)

REPORT_NAME_RE = re.compile(
    r"^(j19dd7|j19d3d|j19scene|j19depth|j19shader|j19tex)"
    r"(?:-(00[1-9]|0[1-9]\d|[1-9]\d\d))?\.txt$",
    re.IGNORECASE,
)
RESULT_RE = re.compile(
    r"^result=([0-3]) \(0=candidate pass, 1=target failure, 2=other or suspect, 3=setup error\)$"
)
HR_LINE_RE = re.compile(r"^  ([A-Za-z][A-Za-z0-9_() ,]*) hr=0x([0-9A-F]{8})$")
DD_ADAPTER_PREFIX_RE = re.compile(rb"^  adapter=([0-9A-F]{4,8}):([0-9A-F]{4,8}) driver=")
DD_CAPS_RE = re.compile(r"^  hw_caps=0x([0-9A-F]{8}) key_caps=0x([0-9A-F]{8})$")
DD_SURFACE_RE = re.compile(r"^  surface=([01]) caps=0x([0-9A-F]{8}) bpp=(\d+)$")
DD_MAP_RE = re.compile(r"^  mapping_valid=([01]) mismatches=(\d+)$")
DD_FX_RE = re.compile(r"^  fx_caps=0x([0-9A-F]{8})$")
DD_END_RE = re.compile(r"^  dd7_readback=(PASS|INCOMPLETE) target=([01]) suspect=([01])$")

OS_LINE_RE = re.compile(
    r"^reported_os=(\d+)\.(\d+) build=(\d+) SP=(\d+) native_arch=(\d+) XP_SP2_OR_SP3_X86=([01])$"
)
RUNTIME_LINE_RE = re.compile(
    r"^system_d3d9_path=([01]) wine_hint=([01]) remote_session=([01])$"
)
ADAPTER_COUNT_RE = re.compile(r"^adapter_count=(\d+)$")
ADAPTER_HDR_RE = re.compile(r"^\[adapter (\d+)\]$")
PCI_RE = re.compile(
    r"^  pci=([0-9A-F]{4,8}):([0-9A-F]{4,8}) revision=([0-9A-F]{2,8}) target_id=([01])$"
)
DRIVER_VER_RE = re.compile(r"^  driver_version=\d+\.\d+\.\d+\.\d+$")
HINT_RE = re.compile(r"^  software_or_vm_name_hint=([a-z0-9 ]+)$")
DEVCAPS_RE = re.compile(
    r"^  DevCaps=0x([0-9A-F]{8}) HW_TnL=([01]) HW_raster=([01]) PUREDEVICE_cap=([01])$"
)
SHADER_VER_RE = re.compile(
    r"^  VS=0x([0-9A-F]{8}) PS=0x([0-9A-F]{8}) MaxTexture=(\d+)x(\d+)$"
)
CP_RE = re.compile(
    r"^  actual_adapter=(\d+) type=(\d+) flags=0x([0-9A-F]{8}) SWVP=([01]) HWVP_only=([01]) PUREDEVICE=([01])$"
)
PITCH_RE = re.compile(r"^  readback_pitch=(-?\d+)$")
TEX_PITCH_RE = re.compile(r"^  texture_pitch=(-?\d+)$")
D3D_SAMPLE_RE = re.compile(
    r"^  (inside|outside) \((\d+),(\d+)\) RGB=([0-9A-F]{6}) expected=([0-9A-F]{6}) (OK|MISMATCH)$"
)
SCENE_SAMPLE_RE = re.compile(
    r"^  \((\d+),(\d+)\) RGB=([0-9A-F]{6}) expected=([0-9A-F]{6}) (OK|MISMATCH)$"
)
FULL_MISMATCH_RE = re.compile(
    r"^  MISMATCH \((\d+),(\d+)\) ARGB=([0-9A-F]{8}) expected=([0-9A-F]{8})$"
)
FULL_COMPARED_RE = re.compile(r"^  compared=4096 errors=(\d+) (OK|FAIL)$")

D3D_SAMPLES = (
    ("inside", 32, 32, "00FF00"),
    ("inside", 32, 16, "00FF00"),
    ("inside", 20, 48, "00FF00"),
    ("inside", 44, 48, "00FF00"),
    ("outside", 6, 6, "FF00FF"),
    ("outside", 12, 24, "FF00FF"),
    ("outside", 52, 24, "FF00FF"),
    ("outside", 32, 60, "FF00FF"),
)

SCENE_SAMPLES = (
    (16, 16, "800000"),
    (27, 26, "800000"),
    (39, 16, "00C000"),
    (48, 23, "00C000"),
    (16, 39, "000040"),
    (24, 48, "000040"),
    (38, 40, "80C040"),
    (50, 51, "80C040"),
    (4, 16, "FF00FF"),
    (60, 48, "FF00FF"),
    (35, 4, "FF00FF"),
    (18, 60, "FF00FF"),
)

D3D9_PRE_STEPS = {
    "j19d3d": (
        "CreateRenderTarget",
        "CreateOffscreenPlainSurface",
        "SetRenderTarget",
        "SetViewport",
        "SetFVF",
        "Lighting off",
        "Cull off",
        "Z off",
        "Diffuse",
        "SelectArg1",
        "Clear",
        "BeginScene",
    ),
    "j19scene": (
        "CreateRenderTarget",
        "CreateOffscreenPlainSurface",
        "CreateVertexBuffer",
        "LockVB",
        "UnlockVB",
        "CreateIndexBuffer",
        "LockIB",
        "UnlockIB",
        "CreateTexture",
        "LockTexture",
        "UnlockTexture",
        "SetRenderTarget",
        "SetViewport",
        "SetFVF",
        "SetStreamSource",
        "SetIndices",
        "Lighting off",
        "Cull off",
        "Z off",
        "SetTexture",
        "Texture",
        "Diffuse",
        "Modulate",
        "ClampU",
        "ClampV",
        "PointMin",
        "PointMag",
        "NoMip",
        "Clear",
        "BeginScene",
    ),
    "j19depth": (
        "CreateRenderTarget",
        "CreateDepthStencilSurface",
        "CreateOffscreenPlainSurface",
        "SetRenderTarget",
        "SetDepthStencilSurface",
        "SetViewport",
        "SetFVF",
        "LIGHTING",
        "CULLMODE",
        "ZENABLE",
        "ZWRITEENABLE",
        "ZFUNC",
        "ALPHABLENDENABLE",
        "ALPHATESTENABLE",
        "ALPHAREF",
        "ALPHAFUNC",
        "Diffuse",
        "SelectColor",
        "DiffuseAlpha",
        "SelectAlpha",
        "Clear",
        "SetScissorRect",
        "SCISSORTESTENABLE",
        "BeginScene",
    ),
    "j19shader": (
        "CreateRenderTarget",
        "CreateOffscreenPlainSurface",
        "CreateVertexDeclaration",
        "CreateVertexShader",
        "CreatePixelShader",
        "SetRenderTarget",
        "SetViewport",
        "SetVertexDeclaration",
        "SetVertexShader",
        "SetPixelShader",
        "Cull off",
        "Z off",
        "Blend off",
        "Clear",
        "BeginScene",
    ),
    "j19tex": (
        "CreateRenderTarget",
        "CreateOffscreenPlainSurface",
        "CreateSystemTexture",
        "CreateDefaultTexture",
        "LockTexture",
        "UnlockTexture",
        "UpdateTexture",
        "CreateVertexDeclaration",
        "CreateVertexShader",
        "CreatePixelShader",
        "SetRenderTarget",
        "SetViewport",
        "SetVertexDeclaration",
        "SetVertexShader",
        "SetPixelShader",
        "SetPixelShaderConstantF",
        "SetTexture",
        "ClampU",
        "ClampV",
        "PointMin",
        "PointMag",
        "NoMip",
        "Cull off",
        "Z off",
        "Blend off",
        "Clear",
        "BeginScene",
    ),
}

D3D9_BANNERS = {
    "j19d3d": ("  target=64x64 A8R8G8B8 samples=NONE FVF=XYZ|DIFFUSE",),
    "j19scene": (
        "  target=64x64 A8R8G8B8 FVF=XYZ|DIFFUSE|TEX1 VB=4 IB=6 INDEX16",
        "  texture=2x2 A8R8G8B8 MANAGED POINT CLAMP color=MODULATE",
    ),
    "j19depth": (
        "  target=64x64 A8R8G8B8 D16 FVF=XYZRHW|DIFFUSE samples=NONE",
        "  6 layers, LESS, alpha > 127, scissor [6,10,58,54), layer 5 Z writes off",
    ),
    "j19shader": (
        "  target=64x64 A8R8G8B8 XYZ|DIFFUSE samples=NONE",
        "  vs_2_0 DP4, ps_2_0 MUL, two draws with independent c0 values",
    ),
    "j19tex": (
        "  target=64x64 A8R8G8B8 texture=4x4 SYSTEMMEM to DEFAULT POINT CLAMP",
        "  vs_2_0 MOV, ps_2_0 TEXLD DP3 MAD_SAT LRP",
    ),
}


class ReportFormatError(ValueError):
    """Raised when a report contains invalid, truncated, or polluted lines."""


@dataclass
class AdapterSummary:
    index: int
    pci: str
    target_id: bool
    status: str
    detail: str


@dataclass
class ReportSummary:
    tool: str
    filename: str
    status: str
    os_summary: str = ""
    notes: list[str] = field(default_factory=list)
    adapters: list[AdapterSummary] = field(default_factory=list)
    result_code: int | None = None


@dataclass
class DirectorySummary:
    reports_by_tool: dict[str, list[ReportSummary]]
    warnings: list[str]
    limit_error: bool
    exit_code: int


SOFTWARE_MARKERS_BYTES = tuple(m.encode("ascii") for m in SOFTWARE_MARKERS)

CODEPAGE_LIMIT_NOTE = (
    "设备描述或驱动名含非 UTF-8 本地代码页字节（编码受限，已按原始字节核对 ASCII 特征与控制字符并脱敏）"
)


def software_hint_bytes(raw: bytes) -> str | None:
    """Match d3dtest/diagnostic.h software_hint() byte-for-byte with ASCII folding."""
    folded = bytes(b + 32 if 0x41 <= b <= 0x5A else b for b in raw)
    for idx in range(len(folded)):
        sub = folded[idx:]
        for marker, marker_bytes in zip(SOFTWARE_MARKERS, SOFTWARE_MARKERS_BYTES):
            if sub.startswith(marker_bytes):
                return marker
    return None


def software_hint(text: str) -> str | None:
    return software_hint_bytes(text.encode("utf-8"))


def inspect_narrow_field(raw: bytes) -> tuple[bool, str | None, bool]:
    """Validate a narrow-char driver/description payload.

    Returns (is_empty, software_hint_marker, is_non_utf8_codepage).
    Never echoes the raw bytes or decoded text.
    """
    for b in raw:
        if b < 0x20 or b == 0x7F:
            raise ReportFormatError("包含异常换行或控制字符")
    hint = software_hint_bytes(raw)
    try:
        decoded = raw.decode("utf-8")
    except UnicodeDecodeError:
        return len(raw) == 0, hint, True
    for ch in decoded:
        code = ord(ch)
        if ch in ("\x85", "\u2028", "\u2029") or 0x80 <= code <= 0x9F:
            raise ReportFormatError("包含异常换行或控制字符")
    return len(raw) == 0, hint, False


def decode_ascii_line(raw_line: bytes) -> str:
    try:
        return raw_line.decode("ascii")
    except UnicodeDecodeError as exc:
        raise ReportFormatError("固定语法行包含非 ASCII 字节") from exc


def parse_hr_line(line: str, expected_op: str | None = None) -> tuple[str, int]:
    match = HR_LINE_RE.fullmatch(line)
    if not match:
        raise ReportFormatError("缺少或异常的 HRESULT 行")
    op, hr_hex = match.group(1), match.group(2)
    if expected_op is not None and op != expected_op:
        raise ReportFormatError("调用顺序与工具输出不符")
    return op, int(hr_hex, 16)


def split_raw_lines_strict(raw: bytes) -> list[bytes]:
    if b"\x00" in raw:
        raise ReportFormatError("包含 NUL 字节")
    if raw.startswith(b"\xef\xbb\xbf"):
        raw = raw[3:]
    raw = raw.replace(b"\r\n", b"\n")
    for b in raw:
        if b == 0x0D or (b < 0x20 and b != 0x0A) or b == 0x7F:
            raise ReportFormatError("包含异常换行或控制字符")
    if raw.endswith(b"\n"):
        raw = raw[:-1]
    if not raw:
        raise ReportFormatError("报告为空")
    lines = raw.split(b"\n")
    if len(lines) > MAX_LINES:
        raise ReportFormatError("报告行数超出限制")
    if any(len(line) > MAX_LINE_CHARS for line in lines):
        raise ReportFormatError("存在超长行")
    return lines


def parse_header_footer(tool: str, filename: str, lines: list[bytes]) -> tuple[list[bytes], int]:
    if len(lines) < 4:
        raise ReportFormatError("报告不完整")
    first = decode_ascii_line(lines[0])
    title = decode_ascii_line(lines[1])
    unverified = decode_ascii_line(lines[2])
    last = decode_ascii_line(lines[-1])
    header_match = re.fullmatch(
        r"report=(" + re.escape(tool) + r"(?:-(?:00[1-9]|0[1-9]\d|[1-9]\d\d))?\.txt)",
        first,
    )
    if not header_match:
        raise ReportFormatError("报告首行与目标工具不匹配")
    if header_match.group(1).lower() != filename.lower():
        raise ReportFormatError("实际文件名与首行 report= 编号不一致（疑似重命名或重复归档）")
    if title != TOOL_TITLES[tool]:
        raise ReportFormatError("报告标题与仓库 C 输出格式不符")
    if unverified != UNVERIFIED_LINE:
        raise ReportFormatError("缺少未验证声明行")
    end_match = RESULT_RE.fullmatch(last)
    if not end_match:
        raise ReportFormatError("报告缺少合法 result 结尾（可能被截断）")
    return lines[3:-1], int(end_match.group(1))


class LineCursor:
    def __init__(self, lines: list[bytes]) -> None:
        self.lines = lines
        self.pos = 0

    def done(self) -> bool:
        return self.pos >= len(self.lines)

    def peek_raw(self) -> bytes:
        if self.done():
            raise ReportFormatError("报告意外提前结束")
        return self.lines[self.pos]

    def take_raw(self) -> bytes:
        line = self.peek_raw()
        self.pos += 1
        return line

    def peek(self) -> str:
        return decode_ascii_line(self.peek_raw())

    def take(self) -> str:
        return decode_ascii_line(self.take_raw())

    def take_exact(self, expected: str) -> None:
        if self.take() != expected:
            raise ReportFormatError("报告字段与工具格式不符")

    def take_re(self, pattern: re.Pattern[str]) -> re.Match[str]:
        match = pattern.fullmatch(self.take())
        if not match:
            raise ReportFormatError("报告字段格式异常")
        return match


def _parse_dd7_readback(cur: LineCursor) -> tuple[bool, bool, str]:
    """Parse j19dd7 readback() lines -> (executed_unlock, ok, detail)."""
    _, lock_hr = parse_hr_line(cur.take(), "Lock")
    if lock_hr >= 0x80000000:
        return False, False, f"Lock 失败 (hr=0x{lock_hr:08X})"
    map_m = cur.take_re(DD_MAP_RE)
    valid = map_m.group(1) == "1"
    mismatches = int(map_m.group(2))
    _, unlock_hr = parse_hr_line(cur.take(), "Unlock")
    ok = (unlock_hr < 0x80000000) and valid and mismatches == 0
    if unlock_hr >= 0x80000000:
        return True, False, f"Unlock 失败 (hr=0x{unlock_hr:08X})"
    if not valid:
        return True, False, "映射参数无效"
    if mismatches:
        return True, False, f"像素不匹配={mismatches}"
    return True, True, "像素一致"


def _parse_dd7_blt_chain(cur: LineCursor, ops: tuple[str, ...]) -> tuple[bool, str]:
    for expected in ops:
        _, hr = parse_hr_line(cur.take(), expected)
        if hr >= 0x80000000:
            return False, f"{expected} 失败 (hr=0x{hr:08X})"
    _, ok, detail = _parse_dd7_readback(cur)
    return ok, detail


def parse_dd7(filename: str, raw: bytes) -> ReportSummary:
    lines = split_raw_lines_strict(raw)
    body, result_code = parse_header_footer("j19dd7", filename, lines)
    cur = LineCursor(body)
    os_note = "由 j19dd7 并入 suspect 判定（报告不单列系统版本）"

    if cur.done():
        if result_code != 3:
            raise ReportFormatError("缺少主体内容但 result 非 3")
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_FAIL,
            os_summary=os_note,
            notes=["硬件 DirectDraw 7 初始化失败（未到达 DDCREATE_HARDWAREONLY）"],
            result_code=result_code,
        )

    _, create_hr = parse_hr_line(cur.take(), "DDCREATE_HARDWAREONLY")
    if create_hr >= 0x80000000:
        if not cur.done() or result_code != 3:
            raise ReportFormatError("DDCREATE_HARDWAREONLY 失败后出现多余行或 result 不一致")
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_FAIL,
            os_summary=os_note,
            notes=[f"DDCREATE_HARDWAREONLY 失败 (hr=0x{create_hr:08X})"],
            result_code=result_code,
        )

    notes: list[str] = []
    fail_reason: str | None = None
    target = False
    suspect_flag = False
    pci = ""
    driver_hint: str | None = None
    driver_empty = False
    pass_state = False
    subtests: list[str] = []
    reached_ops = True

    _, norm_hr = parse_hr_line(cur.take(), "Normal")
    if norm_hr >= 0x80000000:
        fail_reason = f"SetCooperativeLevel 失败 (hr=0x{norm_hr:08X})"
        reached_ops = False

    if reached_ops:
        _, id_hr = parse_hr_line(cur.take(), "GetDeviceIdentifier")
        if id_hr >= 0x80000000:
            fail_reason = f"GetDeviceIdentifier 失败 (hr=0x{id_hr:08X})"
            reached_ops = False

    if reached_ops:
        raw_ad = cur.take_raw()
        ad_m = DD_ADAPTER_PREFIX_RE.match(raw_ad)
        if not ad_m:
            raise ReportFormatError("报告字段格式异常")
        pci = f"{ad_m.group(1).decode('ascii')}:{ad_m.group(2).decode('ascii')}"
        target = pci == TARGET_PCI
        driver_bytes = raw_ad[ad_m.end():]
        driver_empty, driver_hint, non_utf8 = inspect_narrow_field(driver_bytes)
        if non_utf8:
            notes.append(CODEPAGE_LIMIT_NOTE)
        if driver_hint:
            notes.append("驱动名命中软件/虚拟设备特征（已隐去原始值）")
        if driver_empty:
            notes.append("驱动名为空")

        _, caps_hr = parse_hr_line(cur.take(), "GetCaps")
        if caps_hr >= 0x80000000:
            fail_reason = f"GetCaps 失败 (hr=0x{caps_hr:08X})"
            reached_ops = False

    hw_caps = key_caps = fx_caps = 0
    if reached_ops:
        caps_m = cur.take_re(DD_CAPS_RE)
        hw_caps = int(caps_m.group(1), 16)
        key_caps = int(caps_m.group(2), 16)
        required_hw = DDCAPS_BLT | DDCAPS_BLTCOLORFILL
        if (hw_caps & (DDCAPS_NOHARDWARE | required_hw)) != required_hw:
            fail_reason = "硬件能力缺少 BLT/BLTCOLORFILL 或标记 NOHARDWARE"
            reached_ops = False

    bpp: int | None = None
    if reached_ops:
        for idx in (0, 1):
            _, cs_hr = parse_hr_line(cur.take(), "CreateSurface")
            if cs_hr >= 0x80000000:
                fail_reason = f"表面 {idx} CreateSurface 失败 (hr=0x{cs_hr:08X})"
                reached_ops = False
                break
            _, desc_hr = parse_hr_line(cur.take(), "GetSurfaceDesc")
            if desc_hr >= 0x80000000:
                fail_reason = f"表面 {idx} GetSurfaceDesc 失败 (hr=0x{desc_hr:08X})"
                reached_ops = False
                break
            surf_m = cur.take_re(DD_SURFACE_RE)
            if int(surf_m.group(1)) != idx:
                raise ReportFormatError("表面编号顺序错误")
            scaps = int(surf_m.group(2), 16)
            sbpp = int(surf_m.group(3))
            req_surf = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY
            if (scaps & (req_surf | DDSCAPS_SYSTEMMEMORY)) != req_surf:
                fail_reason = f"表面 {idx} 标志不符（可能回退系统内存）"
                reached_ops = False
                break
            if sbpp not in (16, 32):
                fail_reason = f"表面 {idx} 位深不受支持 ({sbpp} bpp)"
                reached_ops = False
                break
            if bpp is None:
                bpp = sbpp
            elif bpp != sbpp:
                fail_reason = "两块离屏表面位深不一致"
                reached_ops = False
                break

    if reached_ops:
        plain_ok, plain_detail = _parse_dd7_blt_chain(
            cur, ("Blt color fill", "Blt color fill", "Blt color fill", "Blt video copy")
        )
        plain_line = cur.take()
        expected_plain = f"  plain_copy={'PASS' if plain_ok else 'INCOMPLETE'}"
        if plain_line != expected_plain:
            raise ReportFormatError("plain_copy 结果与前序记录矛盾")
        subtests.append(f"plain_copy={'PASS' if plain_ok else 'INCOMPLETE'}")
        if not plain_ok:
            fail_reason = f"普通复制未完成: {plain_detail}"
        pass_state = plain_ok

        key_cap_ok = bool(hw_caps & DDCAPS_COLORKEY) and bool(key_caps & DDCKEYCAPS_SRCBLT)
        if pass_state and key_cap_ok:
            key_ok, key_detail = _parse_dd7_blt_chain(
                cur, ("SetColorKey", "Blt color fill", "Blt source key")
            )
            key_line = cur.take()
            if key_line != f"  source_key={'PASS' if key_ok else 'INCOMPLETE'}":
                raise ReportFormatError("source_key 结果与前序记录矛盾")
            subtests.append(f"source_key={'PASS' if key_ok else 'INCOMPLETE'}")
            if not key_ok:
                fail_reason = f"源色键复制未完成: {key_detail}"
            pass_state = key_ok
        else:
            cur.take_exact("  source_key=SKIPPED")
            subtests.append("source_key=SKIPPED")

        fx_m = cur.take_re(DD_FX_RE)
        fx_caps = int(fx_m.group(1), 16)
        stretch_cap_ok = (
            bool(hw_caps & DDCAPS_BLTSTRETCH)
            and bool(fx_caps & (DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHXN))
            and bool(fx_caps & (DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSTRETCHYN))
        )
        if pass_state and stretch_cap_ok:
            stretch_ok, stretch_detail = _parse_dd7_blt_chain(
                cur, ("Blt color fill", "Blt color fill", "Blt color fill", "Blt video copy")
            )
            stretch_line = cur.take()
            if stretch_line != f"  stretch2x_point={'PASS' if stretch_ok else 'INCOMPLETE'}":
                raise ReportFormatError("stretch2x_point 结果与前序记录矛盾")
            subtests.append(f"stretch2x_point={'PASS' if stretch_ok else 'INCOMPLETE'}")
            if not stretch_ok:
                fail_reason = f"2 倍点采样缩放未完成: {stretch_detail}"
            pass_state = stretch_ok
        else:
            cur.take_exact("  stretch2x_point=SKIPPED")
            subtests.append("stretch2x_point=SKIPPED")

    end_m = cur.take_re(DD_END_RE)
    if not cur.done():
        raise ReportFormatError("dd7_readback 之后存在多余或污染内容")
    dd7_verdict = end_m.group(1)
    reported_target = end_m.group(2) == "1"
    suspect_flag = end_m.group(3) == "1"

    if reported_target != target:
        raise ReportFormatError("dd7_readback 的 target 与适配器 PCI ID 矛盾")
    if dd7_verdict != ("PASS" if pass_state else "INCOMPLETE"):
        raise ReportFormatError("dd7_readback 状态与前序检查矛盾")
    if driver_hint and not suspect_flag:
        raise ReportFormatError("驱动名命中软件特征但 suspect=0")
    expected_result = 2 if (not target or suspect_flag) else (0 if pass_state else 1)
    if result_code != expected_result:
        raise ReportFormatError("result 退出码与报告内容矛盾")

    if subtests:
        notes.insert(0, "子项: " + ", ".join(subtests))
    if bpp is not None and pci:
        notes.append(f"离屏表面={bpp} bpp")
    if not pci:
        adapter_label = "未获取 PCI ID"
        if fail_reason:
            notes.append(fail_reason)
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_SUSPECT,
            os_summary=os_note,
            notes=[adapter_label, *notes],
            result_code=result_code,
        )

    adapter_note = f"适配器 PCI={pci}"
    if not target:
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_SUSPECT,
            os_summary=os_note,
            notes=[f"{adapter_note} 非目标 {TARGET_PCI}", *notes],
            result_code=result_code,
        )
    if suspect_flag or driver_hint or driver_empty:
        reason = "suspect=1（可能涉及非 XP SP2/SP3 x86、非系统 ddraw.dll、远程/Wine 或软件描述）"
        if fail_reason:
            notes.append(fail_reason)
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_SUSPECT,
            os_summary=os_note,
            notes=[f"{adapter_note} {reason}", *notes],
            result_code=result_code,
        )
    if pass_state:
        return ReportSummary(
            tool="j19dd7",
            filename=filename,
            status=STATUS_PASS,
            os_summary=os_note,
            notes=[f"{adapter_note} DD7 硬件离屏读回通过", *notes],
            result_code=result_code,
        )
    return ReportSummary(
        tool="j19dd7",
        filename=filename,
        status=STATUS_FAIL,
        os_summary=os_note,
        notes=[f"{adapter_note} {fail_reason or 'DD7 测试未完成'}", *notes],
        result_code=result_code,
    )


def _parse_d3d9_check_pixels(tool: str, cur: LineCursor) -> tuple[bool, str]:
    pitch_m = cur.take_re(PITCH_RE)
    pitch = int(pitch_m.group(1))
    valid_pitch = 256 <= pitch <= 0x7FFFFFFF // 64
    if not valid_pitch:
        cur.take_exact("  invalid readback buffer")
        return False, f"readback_pitch 无效 ({pitch})"
    if not cur.done() and cur.peek() == "  invalid readback buffer":
        cur.take()
        return False, "读回缓冲区指针无效"

    if tool == "j19d3d":
        ok = True
        mismatches = 0
        for kind, ex, ey, e_rgb in D3D_SAMPLES:
            sm = cur.take_re(D3D_SAMPLE_RE)
            if (sm.group(1), int(sm.group(2)), int(sm.group(3)), sm.group(5)) != (
                kind, ex, ey, e_rgb
            ):
                raise ReportFormatError("j19d3d 采样坐标或预期色与源码不符")
            same = sm.group(4) == e_rgb
            if (sm.group(6) == "OK") != same:
                raise ReportFormatError("j19d3d 采样判定与像素值矛盾")
            if not same:
                ok = False
                mismatches += 1
        return ok, f"采样检查={'通过' if ok else f'失败 ({mismatches}/8 不匹配)'}"

    if tool == "j19scene":
        ok = True
        mismatches = 0
        for ex, ey, e_rgb in SCENE_SAMPLES:
            sm = cur.take_re(SCENE_SAMPLE_RE)
            if (int(sm.group(1)), int(sm.group(2)), sm.group(4)) != (ex, ey, e_rgb):
                raise ReportFormatError("j19scene 采样坐标或预期色与源码不符")
            same = sm.group(3) == e_rgb
            if (sm.group(5) == "OK") != same:
                raise ReportFormatError("j19scene 采样判定与像素值矛盾")
            if not same:
                ok = False
                mismatches += 1
        return ok, f"采样检查={'通过' if ok else f'失败 ({mismatches}/12 不匹配)'}"

    # Full 4096-pixel ARGB check (j19depth, j19shader, j19tex).
    has_mismatch = False
    if not cur.done() and FULL_MISMATCH_RE.fullmatch(cur.peek()):
        mm = cur.take_re(FULL_MISMATCH_RE)
        mx, my = int(mm.group(1)), int(mm.group(2))
        if mx >= 64 or my >= 64 or mm.group(3) == mm.group(4):
            raise ReportFormatError("MISMATCH 行坐标或像素值自相矛盾")
        has_mismatch = True
    cmp_m = cur.take_re(FULL_COMPARED_RE)
    errors = int(cmp_m.group(1))
    verdict = cmp_m.group(2)
    if (verdict == "OK") != (errors == 0) or (errors > 0) != has_mismatch or errors > 4096:
        raise ReportFormatError("4096 像素比较计数与判定矛盾")
    if errors:
        return False, f"4096 像素读回失败 (errors={errors})"
    return True, "4096 像素读回一致"


def _parse_d3d9_render(tool: str, cur: LineCursor) -> tuple[bool, str]:
    for banner in D3D9_BANNERS[tool]:
        cur.take_exact(banner)

    for step in D3D9_PRE_STEPS[tool]:
        _, hr = parse_hr_line(cur.take(), step)
        if hr >= 0x80000000:
            return False, f"{step} 失败 (hr=0x{hr:08X})"
        if step in ("LockVB", "LockIB"):
            if not cur.done() and cur.peek() == "  missing lock pointer":
                cur.take()
                unlock_op = "UnlockVB" if step == "LockVB" else "UnlockIB"
                _, ul_hr = parse_hr_line(cur.take(), unlock_op)
                if ul_hr >= 0x80000000:
                    return False, f"{unlock_op} 失败 (hr=0x{ul_hr:08X})"
                return False, f"{step} 返回空指针"
        elif step == "LockTexture":
            tp_m = cur.take_re(TEX_PITCH_RE)
            tp = int(tp_m.group(1))
            min_pitch = 8 if tool == "j19scene" else 16
            max_pitch = 0x7FFFFFFF // (2 if tool == "j19scene" else 4)
            bad_tex = tp < min_pitch or tp > max_pitch
            if bad_tex:
                cur.take_exact("  invalid texture lock")
            elif not cur.done() and cur.peek() == "  invalid texture lock":
                cur.take()
                bad_tex = True
            if bad_tex:
                # Both j19scene and j19tex call UnlockTexture before returning FALSE.
                _, ul_hr = parse_hr_line(cur.take(), "UnlockTexture")
                if ul_hr >= 0x80000000:
                    return False, f"UnlockTexture 失败 (hr=0x{ul_hr:08X})"
                return False, f"纹理锁无效 (texture_pitch={tp})"

    drawn = True
    draw_fail = ""
    if tool in ("j19d3d", "j19tex"):
        _, draw_hr = parse_hr_line(cur.take(), "DrawPrimitiveUP")
        if draw_hr >= 0x80000000:
            drawn = False
            draw_fail = f"DrawPrimitiveUP 失败 (hr=0x{draw_hr:08X})"
    elif tool == "j19scene":
        _, draw_hr = parse_hr_line(cur.take(), "DrawIndexedPrimitive")
        if draw_hr >= 0x80000000:
            drawn = False
            draw_fail = f"DrawIndexedPrimitive 失败 (hr=0x{draw_hr:08X})"
    elif tool == "j19depth":
        for layer in range(1, 7):
            if layer == 5:
                _, zw_hr = parse_hr_line(cur.take(), "ZWrite off")
                if zw_hr >= 0x80000000:
                    drawn = False
                    draw_fail = f"ZWrite off 失败 (hr=0x{zw_hr:08X})"
                    break
            elif layer == 6:
                _, zw_hr = parse_hr_line(cur.take(), "ZWrite on")
                if zw_hr >= 0x80000000:
                    drawn = False
                    draw_fail = f"ZWrite on 失败 (hr=0x{zw_hr:08X})"
                    break
            cur.take_exact(f"  layer={layer}")
            _, draw_hr = parse_hr_line(cur.take(), "DrawPrimitiveUP")
            if draw_hr >= 0x80000000:
                drawn = False
                draw_fail = f"layer={layer} DrawPrimitiveUP 失败 (hr=0x{draw_hr:08X})"
                break
    elif tool == "j19shader":
        for draw_idx in (1, 2):
            cur.take_exact(f"  draw={draw_idx}")
            for op in ("SetVertexShaderConstantF", "SetPixelShaderConstantF", "DrawPrimitiveUP"):
                _, op_hr = parse_hr_line(cur.take(), op)
                if op_hr >= 0x80000000:
                    drawn = False
                    draw_fail = f"draw={draw_idx} {op} 失败 (hr=0x{op_hr:08X})"
                    break
            if not drawn:
                break

    _, end_hr = parse_hr_line(cur.take(), "EndScene")
    if end_hr >= 0x80000000:
        return False, f"EndScene 失败 (hr=0x{end_hr:08X})"
    if not drawn:
        return False, draw_fail

    _, grtd_hr = parse_hr_line(cur.take(), "GetRenderTargetData")
    if grtd_hr >= 0x80000000:
        return False, f"GetRenderTargetData 失败 (hr=0x{grtd_hr:08X})"
    _, lock_hr = parse_hr_line(cur.take(), "LockRect")
    if lock_hr >= 0x80000000:
        return False, f"LockRect 失败 (hr=0x{lock_hr:08X})"
    pixels_ok, pixel_detail = _parse_d3d9_check_pixels(tool, cur)
    _, unlock_hr = parse_hr_line(cur.take(), "UnlockRect")
    if unlock_hr >= 0x80000000:
        return False, f"UnlockRect 失败 (hr=0x{unlock_hr:08X})"
    return pixels_ok, pixel_detail


def _parse_d3d9_adapter(
    tool: str, expected_index: int, runtime_clean: bool, cur: LineCursor
) -> tuple[AdapterSummary, int]:
    hdr_m = cur.take_re(ADAPTER_HDR_RE)
    index = int(hdr_m.group(1))
    if index != expected_index:
        raise ReportFormatError("适配器编号不连续或重复")

    footer_re = re.compile(
        r"^  " + re.escape(TOOL_CASES[tool]) + r"=(PASS|FAIL) target_id=([01]) suspect_or_inconsistent=([01])$"
    )

    target = False
    suspect = not runtime_clean
    passed = False
    skipped = False
    hal_hwvp_ok = False
    hw_tnl = False
    hw_raster = False
    pci = "未知"
    drv_empty = False
    desc_empty = False
    non_utf8 = False
    expected_hint: str | None = None
    detail = ""
    reached_footer = False

    _, id_hr = parse_hr_line(cur.take(), "GetAdapterIdentifier")
    if id_hr >= 0x80000000:
        detail = f"GetAdapterIdentifier 失败 (hr=0x{id_hr:08X})"
    else:
        pci_m = cur.take_re(PCI_RE)
        pci = f"{pci_m.group(1)}:{pci_m.group(2)}"
        target = pci == TARGET_PCI
        if (pci_m.group(4) == "1") != target:
            raise ReportFormatError("target_id 与 PCI ID 矛盾")

        desc_line = cur.take_raw()
        if not desc_line.startswith(b"  description="):
            raise ReportFormatError("缺少 description 字段")
        desc_bytes = desc_line[len(b"  description="):]
        desc_empty, desc_hint, desc_non_utf8 = inspect_narrow_field(desc_bytes)

        drv_line = cur.take_raw()
        if not drv_line.startswith(b"  driver="):
            raise ReportFormatError("缺少 driver 字段")
        drv_bytes = drv_line[len(b"  driver="):]
        drv_empty, drv_hint, drv_non_utf8 = inspect_narrow_field(drv_bytes)
        non_utf8 = desc_non_utf8 or drv_non_utf8

        cur.take_re(DRIVER_VER_RE)

        hint_m = cur.take_re(HINT_RE)
        reported_hint = hint_m.group(1)
        expected_hint = drv_hint or desc_hint
        if reported_hint == "none":
            if expected_hint is not None:
                raise ReportFormatError("驱动或描述命中软件特征但 hint=none")
        else:
            if reported_hint not in SOFTWARE_MARKERS or expected_hint != reported_hint:
                raise ReportFormatError("software_or_vm_name_hint 与驱动/描述矛盾")

        if expected_hint or drv_empty or desc_empty:
            suspect = True

        _, caps_hr = parse_hr_line(cur.take(), "GetDeviceCaps(HAL)")
        if caps_hr >= 0x80000000:
            detail = f"GetDeviceCaps(HAL) 失败 (hr=0x{caps_hr:08X})"
        else:
            dc_m = cur.take_re(DEVCAPS_RE)
            dev_caps = int(dc_m.group(1), 16)
            hw_tnl = dc_m.group(2) == "1"
            hw_raster = dc_m.group(3) == "1"
            pure_cap = dc_m.group(4) == "1"
            if (
                hw_tnl != bool(dev_caps & D3DDEVCAPS_HWTRANSFORMANDLIGHT)
                or hw_raster != bool(dev_caps & D3DDEVCAPS_HWRASTERIZATION)
                or pure_cap != bool(dev_caps & D3DDEVCAPS_PUREDEVICE)
            ):
                raise ReportFormatError("DevCaps 位与布尔标志矛盾")
            if not hw_tnl or not hw_raster:
                suspect = True

            sh_m = cur.take_re(SHADER_VER_RE)
            vs_ver = int(sh_m.group(1), 16)
            ps_ver = int(sh_m.group(2), 16)
            shader20_ok = (
                (vs_ver >> 16) == 0xFFFE
                and (vs_ver & 0xFFFF) >= 0x0200
                and (ps_ver >> 16) == 0xFFFF
                and (ps_ver & 0xFFFF) >= 0x0200
            )
            if tool in SHADER_TOOLS and not shader20_ok:
                cur.take_exact("  Both vs_2_0 and ps_2_0 capabilities required. Rendering skipped.")
                skipped = True
                detail = "缺少 vs_2_0/ps_2_0 能力，已跳过渲染"
                reached_footer = True
            elif tool in SHADER_TOOLS and not cur.done() and cur.peek().endswith("Rendering skipped."):
                raise ReportFormatError("着色器能力满足但仍报告跳过")

            if not reached_footer:
                _, dev_hr = parse_hr_line(cur.take(), "CreateDevice(HAL,HWVP)")
                if dev_hr >= 0x80000000:
                    detail = f"CreateDevice(HAL,HWVP) 失败 (hr=0x{dev_hr:08X})"
                else:
                    _, cp_hr = parse_hr_line(cur.take(), "GetCreationParameters")
                    if cp_hr >= 0x80000000:
                        detail = f"GetCreationParameters 失败 (hr=0x{cp_hr:08X})"
                    else:
                        cp_m = cur.take_re(CP_RE)
                        actual_adapter = int(cp_m.group(1))
                        dev_type = int(cp_m.group(2))
                        flags = int(cp_m.group(3), 16)
                        swvp = cp_m.group(4) == "1"
                        hwvp_only = cp_m.group(5) == "1"
                        pure = cp_m.group(6) == "1"
                        if hwvp_only != (
                            not swvp
                            and (flags & D3DCREATE_VP_MASK) == D3DCREATE_HARDWARE_VERTEXPROCESSING
                        ):
                            raise ReportFormatError("HWVP_only 与 flags/SWVP 矛盾")
                        if pure != bool(flags & D3DCREATE_PUREDEVICE):
                            raise ReportFormatError("PUREDEVICE 与 flags 矛盾")

                        hal_hwvp_ok = (
                            hwvp_only and dev_type == D3DDEVTYPE_HAL and actual_adapter == index
                        )
                        if not hal_hwvp_ok:
                            cur.take_exact(
                                "  Device does not match requested HAL/HWVP. Rendering skipped."
                            )
                            skipped = True
                            detail = (
                                f"返回设备不匹配 HAL/HWVP 或适配器序号"
                                f" (actual_adapter={actual_adapter}, type={dev_type}, SWVP={int(swvp)}, HWVP_only={int(hwvp_only)})"
                            )
                        else:
                            passed, detail = _parse_d3d9_render(tool, cur)

    fm = cur.take_re(footer_re)
    reported_pass = fm.group(1) == "PASS"
    reported_target = fm.group(2) == "1"
    reported_suspect = fm.group(3) == "1"
    if reported_pass != passed:
        raise ReportFormatError("适配器结论与前序测试记录矛盾")
    if reported_target != target:
        raise ReportFormatError("适配器结尾 target_id 与 PCI ID 矛盾")
    if reported_suspect != suspect:
        raise ReportFormatError("suspect_or_inconsistent 与报告字段矛盾")

    # Mirror api9.h return code for cross-checking top-level result=.
    c_status = 2 if not target else (1 if not passed else (2 if suspect else 0))

    if not target:
        status = STATUS_NON_TARGET
        summary_detail = f"非目标设备，不计入 {TARGET_PCI} 通过（原结果={'PASS' if passed else 'FAIL'}）"
    elif not runtime_clean:
        status = STATUS_SUSPECT
        summary_detail = f"运行环境异常（{detail}）" if detail else "运行环境异常"
    elif expected_hint or drv_empty or desc_empty:
        status = STATUS_SUSPECT
        reason = "驱动或描述命中软件/虚拟特征" if expected_hint else "驱动或描述为空"
        summary_detail = f"{reason}（已隐去原始值；{detail}）"
    elif passed and hal_hwvp_ok and hw_tnl and hw_raster and not suspect:
        status = STATUS_PASS
        summary_detail = f"HAL/HWVP 通过，{detail}"
    elif passed:
        status = STATUS_SUSPECT
        summary_detail = f"绘制通过但能力或环境存疑（HW_TnL={int(hw_tnl)}, HW_raster={int(hw_raster)}）"
    elif skipped:
        status = STATUS_SKIP
        summary_detail = detail
    else:
        status = STATUS_FAIL
        summary_detail = detail or "测试未通过"

    if non_utf8:
        summary_detail += f"；{CODEPAGE_LIMIT_NOTE}"

    return AdapterSummary(index, pci, target, status, summary_detail), c_status


def parse_d3d9(tool: str, filename: str, raw: bytes) -> ReportSummary:
    lines = split_raw_lines_strict(raw)
    body, result_code = parse_header_footer(tool, filename, lines)
    cur = LineCursor(body)

    if cur.done():
        raise ReportFormatError("缺少环境检查内容")

    first = cur.peek()
    if first.startswith("GetSystemDirectory length=") or first.startswith(
        "LoadLibrary(system d3d9.dll) error="
    ):
        cur.take()
        if not cur.done() or result_code != 3:
            raise ReportFormatError("早期初始化失败后内容或 result 不一致")
        return ReportSummary(
            tool=tool,
            filename=filename,
            status=STATUS_FAIL,
            os_summary="未完成系统检查",
            notes=["无法加载系统 d3d9.dll（setup error）"],
            result_code=result_code,
        )

    get_ver_failed = False
    if first.startswith("GetVersionEx error="):
        cur.take()
        get_ver_failed = True

    os_m = cur.take_re(OS_LINE_RE)
    major, minor, build, sp, arch = (int(os_m.group(i)) for i in range(1, 6))
    reported_xp = os_m.group(6) == "1"
    os_ok = (not get_ver_failed) and (major, minor, build) == (5, 1, 2600) and sp in (2, 3) and arch == 0
    if reported_xp != os_ok:
        raise ReportFormatError("XP_SP2_OR_SP3_X86 标志与报告版本字段矛盾")

    rt_m = cur.take_re(RUNTIME_LINE_RE)
    system_path = rt_m.group(1) == "1"
    wine_hint = rt_m.group(2) == "1"
    remote_session = rt_m.group(3) == "1"
    runtime_clean = os_ok and system_path and not wine_hint and not remote_session

    arch_label = "x86" if arch == 0 else f"arch={arch}"
    os_summary = f"OS {major}.{minor}.{build} SP{sp} {arch_label}"
    env_issues: list[str] = []
    if get_ver_failed:
        env_issues.append("GetVersionEx 失败")
    if not os_ok:
        env_issues.append("非 XP SP2/SP3 原生 x86")
    if not system_path:
        env_issues.append("非系统目录 d3d9.dll")
    if wine_hint:
        env_issues.append("检测到 Wine 痕迹")
    if remote_session:
        env_issues.append("远程会话")
    if env_issues:
        os_summary += " [" + "、".join(env_issues) + "]"

    next_line = cur.take()
    if next_line.startswith("GetProcAddress(Direct3DCreate9) error=") or re.fullmatch(
        r"Direct3DCreate9\(sdk=\d+\) returned NULL", next_line
    ):
        if not cur.done() or result_code != 3:
            raise ReportFormatError("Direct3DCreate9 失败后内容或 result 不一致")
        return ReportSummary(
            tool=tool,
            filename=filename,
            status=STATUS_FAIL if runtime_clean else STATUS_SUSPECT,
            os_summary=os_summary,
            notes=["Direct3D9 初始化失败（setup error）"],
            result_code=result_code,
        )

    ac_m = ADAPTER_COUNT_RE.fullmatch(next_line)
    if not ac_m:
        raise ReportFormatError("缺少 adapter_count 字段")
    count = int(ac_m.group(1))
    if count > MAX_ADAPTERS:
        raise ReportFormatError("适配器数量超出限制")
    if count == 0:
        if not cur.done() or result_code != 3:
            raise ReportFormatError("adapter_count=0 后内容或 result 不一致")
        return ReportSummary(
            tool=tool,
            filename=filename,
            status=STATUS_FAIL if runtime_clean else STATUS_SUSPECT,
            os_summary=os_summary,
            notes=["未枚举到任何 D3D9 适配器"],
            result_code=result_code,
        )

    if not cur.done() and cur.peek().startswith("CreateWindow error="):
        cur.take()
        if not cur.done() or result_code != 3:
            raise ReportFormatError("CreateWindow 失败后内容或 result 不一致")
        return ReportSummary(
            tool=tool,
            filename=filename,
            status=STATUS_FAIL if runtime_clean else STATUS_SUSPECT,
            os_summary=os_summary,
            notes=["创建隐藏测试窗口失败（setup error）"],
            result_code=result_code,
        )

    adapters: list[AdapterSummary] = []
    c_statuses: list[int] = []
    for idx in range(count):
        ad, c_status = _parse_d3d9_adapter(tool, idx, runtime_clean, cur)
        adapters.append(ad)
        c_statuses.append(c_status)

    if not cur.done():
        raise ReportFormatError("适配器列表之后存在多余或污染内容")

    expected_result = min(c_statuses, default=2)
    if result_code != expected_result:
        raise ReportFormatError("result 退出码与各适配器结果矛盾")

    target_adapters = [a for a in adapters if a.target_id]
    notes: list[str] = []
    if not runtime_clean:
        status = STATUS_SUSPECT
        notes.append("系统或运行环境不符合要求，即使绘制成功也不计候选通过")
    elif not target_adapters:
        status = STATUS_SUSPECT
        notes.append(f"未检测到目标设备 {TARGET_PCI}")
    else:
        passing = [a for a in target_adapters if a.status == STATUS_PASS]
        failing = [a for a in target_adapters if a.status == STATUS_FAIL]
        skipping = [a for a in target_adapters if a.status == STATUS_SKIP]
        if passing:
            status = STATUS_PASS
            idxs = "、".join(str(a.index) for a in passing)
            notes.append(f"目标适配器 {idxs} 满足候选条件（仍未验证 GPU 硬件执行）")
        elif failing:
            status = STATUS_FAIL
            notes.append("目标适配器测试失败，未从其他适配器拼凑通过")
        elif skipping:
            status = STATUS_SKIP
            notes.append("目标适配器缺少所需能力或未满足 HAL/HWVP，已跳过渲染")
        else:
            status = STATUS_SUSPECT
            notes.append("目标适配器存在可疑环境或能力不一致")

    return ReportSummary(
        tool=tool,
        filename=filename,
        status=status,
        os_summary=os_summary,
        notes=notes,
        adapters=adapters,
        result_code=result_code,
    )


def parse_report_bytes(tool: str, filename: str, raw: bytes) -> ReportSummary:
    if tool == "j19dd7":
        return parse_dd7(filename, raw)
    return parse_d3d9(tool, filename, raw)


def _read_regular_bounded(path: str, limit: int) -> bytes:
    flags = os.O_RDONLY
    flags |= getattr(os, "O_NOFOLLOW", 0)
    flags |= getattr(os, "O_NONBLOCK", 0)
    flags |= getattr(os, "O_BINARY", 0)
    fd = os.open(path, flags)
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode):
            raise ReportFormatError("非常规文件")
        chunks: list[bytes] = []
        total = 0
        while True:
            chunk = os.read(fd, min(65536, limit + 1 - total))
            if not chunk:
                break
            chunks.append(chunk)
            total += len(chunk)
            if total > limit:
                raise ReportFormatError("文件超出大小限制")
        return b"".join(chunks)
    finally:
        os.close(fd)


def summarize_directory(directory: Path) -> DirectorySummary:
    reports_by_tool: dict[str, list[ReportSummary]] = {t: [] for t in TOOLS}
    warnings: list[str] = []
    limit_error = False

    if os.path.islink(directory):
        return DirectorySummary(
            reports_by_tool, ["输入目录是符号链接，已拒绝读取"], True, 2
        )
    if not directory.is_dir():
        return DirectorySummary(
            reports_by_tool, ["输入路径不存在或不是目录"], True, 2
        )

    matched: list[tuple[str, str, str]] = []  # (tool, filename, fullpath)
    entries_seen = 0
    try:
        with os.scandir(directory) as it:
            for entry in it:
                entries_seen += 1
                if entries_seen > MAX_DIR_ENTRIES:
                    warnings.append("目录条目数超出限制，已停止扫描")
                    limit_error = True
                    break
                name = entry.name
                m = REPORT_NAME_RE.fullmatch(name)
                if not m:
                    continue
                try:
                    if entry.is_symlink() or not entry.is_file(follow_symlinks=False):
                        continue
                except OSError:
                    continue
                tool = m.group(1).lower()
                matched.append((tool, name, entry.path))
    except OSError:
        return DirectorySummary(
            reports_by_tool, ["无法读取输入目录"], True, 2
        )

    matched.sort(key=lambda item: (TOOLS.index(item[0]), item[1].lower(), item[1]))
    if len(matched) > MAX_REPORT_FILES:
        warnings.append(f"匹配报告数量超过上限 ({MAX_REPORT_FILES})，仅读取前 {MAX_REPORT_FILES} 份")
        matched = matched[:MAX_REPORT_FILES]
        limit_error = True

    total_bytes = 0
    for tool, name, fullpath in matched:
        remaining = MAX_TOTAL_BYTES - total_bytes
        if remaining <= 0:
            warnings.append("目录报告总大小超出限制，后续文件已停止读取")
            limit_error = True
            reports_by_tool[tool].append(
                ReportSummary(tool, name, STATUS_SUSPECT, notes=["目录总大小超限，未读取"])
            )
            continue
        file_limit = min(MAX_FILE_BYTES, remaining)
        try:
            raw = _read_regular_bounded(fullpath, file_limit)
        except ReportFormatError as exc:
            msg = str(exc)
            if "大小" in msg and file_limit < MAX_FILE_BYTES:
                msg = "目录总大小超限，未读取"
                limit_error = True
            reports_by_tool[tool].append(
                ReportSummary(tool, name, STATUS_SUSPECT, notes=[msg])
            )
            continue
        except OSError:
            reports_by_tool[tool].append(
                ReportSummary(tool, name, STATUS_SUSPECT, notes=["无法安全读取文件（可能为链接或权限异常）"])
            )
            continue

        total_bytes += len(raw)
        try:
            summary = parse_report_bytes(tool, name, raw)
        except ReportFormatError as exc:
            summary = ReportSummary(
                tool=tool,
                filename=name,
                status=STATUS_SUSPECT,
                notes=[f"报告污染或格式异常: {exc}"],
            )
        reports_by_tool[tool].append(summary)

    all_reports = [r for tool in TOOLS for r in reports_by_tool[tool]]
    missing_tools = [t for t in TOOLS if not reports_by_tool[t]]
    has_suspect = limit_error or any(r.status == STATUS_SUSPECT for r in all_reports)
    has_incomplete = bool(missing_tools) or any(
        r.status in (STATUS_FAIL, STATUS_SKIP) for r in all_reports
    )
    if has_suspect:
        exit_code = 2
    elif has_incomplete:
        exit_code = 1
    else:
        exit_code = 0

    return DirectorySummary(reports_by_tool, warnings, limit_error, exit_code)


def format_summary(summary: DirectorySummary) -> str:
    out: list[str] = [
        "HP t628 离线报告汇总（逐报告、逐适配器独立核对，不跨适配器或跨文件拼凑通过）",
        f"目标设备: {TARGET_PCI} | 目标系统: Windows XP SP2/SP3 原生 x86 | 要求: HAL/HWVP",
    ]
    for warning in summary.warnings:
        out.append(f"警告: {warning}")

    all_reports = [r for tool in TOOLS for r in summary.reports_by_tool[tool]]
    missing = [t for t in TOOLS if not summary.reports_by_tool[t]]
    counts = {
        STATUS_PASS: sum(1 for r in all_reports if r.status == STATUS_PASS),
        STATUS_FAIL: sum(1 for r in all_reports if r.status == STATUS_FAIL),
        STATUS_SKIP: sum(1 for r in all_reports if r.status == STATUS_SKIP),
        STATUS_SUSPECT: sum(1 for r in all_reports if r.status == STATUS_SUSPECT),
    }
    out.append(
        f"统计: 报告 {len(all_reports)} 份 | "
        f"{STATUS_PASS} {counts[STATUS_PASS]} | "
        f"{STATUS_FAIL} {counts[STATUS_FAIL]} | "
        f"{STATUS_SKIP} {counts[STATUS_SKIP]} | "
        f"{STATUS_SUSPECT} {counts[STATUS_SUSPECT]} | "
        f"缺失工具 {len(missing)}/6"
    )
    if missing:
        out.append("缺失工具: " + "、".join(missing))

    for tool in TOOLS:
        out.append(f"\n[{tool}]")
        reports = summary.reports_by_tool[tool]
        if not reports:
            out.append(f"  [{STATUS_MISSING}] 未找到 {tool}.txt 或 {tool}-001..999.txt")
            continue
        for r in reports:
            suffix = f" (result={r.result_code})" if r.result_code is not None else ""
            out.append(f"  - {r.filename}: [{r.status}]{suffix}")
            if r.os_summary:
                out.append(f"      环境: {r.os_summary}")
            for note in r.notes:
                out.append(f"      说明: {note}")
            for ad in r.adapters:
                out.append(
                    f"      adapter {ad.index} ({ad.pci}): [{ad.status}] {ad.detail}"
                )

    out.append(
        "\n提示: 即使出现「候选通过」，也不构成 GPU 硬件执行结论；"
        "包装层仍可能伪造 HAL 接口与 PCI ID。本工具已隐去原始驱动名、描述与路径。"
    )
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="离线汇总 HP t628 诊断 TXT 报告（仅使用 Python 3 标准库）。"
    )
    parser.add_argument("directory", type=Path, help="存放诊断 TXT 报告的目录")
    args = parser.parse_args(argv)
    summary = summarize_directory(args.directory)
    print(format_summary(summary))
    return summary.exit_code


if __name__ == "__main__":
    raise SystemExit(main())

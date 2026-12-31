"""Unit tests for preflight/j19_reports.py using synthetic C-format reports.

All reports are synthesized offline. No real Windows XP, HP t628, driver, or
GPU hardware is involved.
"""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import j19_reports as jr  # noqa: E402


def _wrap(tool: str, filename: str, body: list[str], result: int, crlf: bool = True, bom: bool = False) -> bytes:
    lines = [
        f"report={filename}",
        jr.TOOL_TITLES[tool],
        jr.UNVERIFIED_LINE,
        *body,
        f"result={result} (0=candidate pass, 1=target failure, 2=other or suspect, 3=setup error)",
    ]
    sep = "\r\n" if crlf else "\n"
    text = sep.join(lines) + sep
    return text.encode("utf-8-sig" if bom else "utf-8")


def _d3d9_env(
    major: int = 5,
    minor: int = 1,
    build: int = 2600,
    sp: int = 3,
    arch: int = 0,
    xp_flag: int | None = None,
    sys_path: int = 1,
    wine: int = 0,
    remote: int = 0,
    adapter_count: int = 1,
) -> list[str]:
    if xp_flag is None:
        xp_flag = int((major, minor, build) == (5, 1, 2600) and sp in (2, 3) and arch == 0)
    return [
        f"reported_os={major}.{minor} build={build} SP={sp} native_arch={arch} XP_SP2_OR_SP3_X86={xp_flag}",
        f"system_d3d9_path={sys_path} wine_hint={wine} remote_session={remote}",
        f"adapter_count={adapter_count}",
    ]


def _render_body(
    tool: str,
    *,
    bad_sample: bool = False,
    draw_hr: int = 0,
    full_errors: int = 0,
    readback_pitch: int = 320,
    tex_pitch: int = 32,
) -> tuple[list[str], bool]:
    out = list(jr.D3D9_BANNERS[tool])
    for step in jr.D3D9_PRE_STEPS[tool]:
        out.append(f"  {step} hr=0x00000000")
        if step == "LockTexture":
            out.append(f"  texture_pitch={tex_pitch}")

    if tool == "j19d3d":
        out.append(f"  DrawPrimitiveUP hr=0x{draw_hr:08X}")
        out.append("  EndScene hr=0x00000000")
        if draw_hr >= 0x80000000:
            return out, False
    elif tool == "j19scene":
        out.append(f"  DrawIndexedPrimitive hr=0x{draw_hr:08X}")
        out.append("  EndScene hr=0x00000000")
        if draw_hr >= 0x80000000:
            return out, False
    elif tool == "j19depth":
        for layer in range(1, 7):
            if layer == 5:
                out.append("  ZWrite off hr=0x00000000")
            elif layer == 6:
                out.append("  ZWrite on hr=0x00000000")
            out.append(f"  layer={layer}")
            hr = draw_hr if layer == 3 else 0
            out.append(f"  DrawPrimitiveUP hr=0x{hr:08X}")
            if hr >= 0x80000000:
                out.append("  EndScene hr=0x00000000")
                return out, False
        out.append("  EndScene hr=0x00000000")
    elif tool == "j19shader":
        for draw_idx in (1, 2):
            out.append(f"  draw={draw_idx}")
            out.append("  SetVertexShaderConstantF hr=0x00000000")
            out.append("  SetPixelShaderConstantF hr=0x00000000")
            hr = draw_hr if draw_idx == 2 else 0
            out.append(f"  DrawPrimitiveUP hr=0x{hr:08X}")
            if hr >= 0x80000000:
                out.append("  EndScene hr=0x00000000")
                return out, False
        out.append("  EndScene hr=0x00000000")
    elif tool == "j19tex":
        out.append(f"  DrawPrimitiveUP hr=0x{draw_hr:08X}")
        out.append("  EndScene hr=0x00000000")
        if draw_hr >= 0x80000000:
            return out, False

    out.append("  GetRenderTargetData hr=0x00000000")
    out.append("  LockRect hr=0x00000000")
    out.append(f"  readback_pitch={readback_pitch}")
    if readback_pitch < 256 or readback_pitch > 0x7FFFFFFF // 64:
        out.append("  invalid readback buffer")
        out.append("  UnlockRect hr=0x00000000")
        return out, False

    pixels_ok = True
    if tool == "j19d3d":
        for i, (kind, x, y, expected) in enumerate(jr.D3D_SAMPLES):
            got = "000000" if (bad_sample and i == 0) else expected
            same = got == expected
            if not same:
                pixels_ok = False
            out.append(f"  {kind} ({x},{y}) RGB={got} expected={expected} {'OK' if same else 'MISMATCH'}")
    elif tool == "j19scene":
        for i, (x, y, expected) in enumerate(jr.SCENE_SAMPLES):
            got = "000000" if (bad_sample and i == 0) else expected
            same = got == expected
            if not same:
                pixels_ok = False
            out.append(f"  ({x},{y}) RGB={got} expected={expected} {'OK' if same else 'MISMATCH'}")
    else:
        if full_errors > 0:
            pixels_ok = False
            out.append("  MISMATCH (10,12) ARGB=FF000001 expected=FF000000")
            out.append(f"  compared=4096 errors={full_errors} FAIL")
        else:
            out.append("  compared=4096 errors=0 OK")

    out.append("  UnlockRect hr=0x00000000")
    return out, pixels_ok


def _adapter_block(
    tool: str,
    index: int = 0,
    pci: str = "8086:0F31",
    desc: str = "Intel HD Graphics",
    driver: str = "igxprd32.dll",
    hint: str | None = None,
    dev_caps: int = 0x00090000,
    vs: int = 0xFFFE0200,
    ps: int = 0xFFFF0200,
    create_hr: int = 0,
    actual_adapter: int | None = None,
    dev_type: int = 1,
    flags: int = 0x00000040,
    swvp: int = 0,
    runtime_clean: bool = True,
    bad_sample: bool = False,
    draw_hr: int = 0,
    full_errors: int = 0,
    readback_pitch: int = 320,
    suspect_override: int | None = None,
    target_override: int | None = None,
    pass_override: str | None = None,
    xp_flag_ok: bool = True,
) -> tuple[list[str], int]:
    vendor, device = pci.split(":")
    target = pci == jr.TARGET_PCI
    if hint is None:
        detected = jr.software_hint(driver) or jr.software_hint(desc)
        hint_text = detected if detected else "none"
    else:
        hint_text = hint
    hw_tnl = int(bool(dev_caps & jr.D3DDEVCAPS_HWTRANSFORMANDLIGHT))
    hw_raster = int(bool(dev_caps & jr.D3DDEVCAPS_HWRASTERIZATION))
    pure_cap = int(bool(dev_caps & jr.D3DDEVCAPS_PUREDEVICE))
    suspect = (not runtime_clean) or (hint_text != "none") or (not driver) or (not desc) or (not hw_tnl) or (not hw_raster)
    if not xp_flag_ok:
        suspect = True

    lines = [
        f"[adapter {index}]",
        "  GetAdapterIdentifier hr=0x00000000",
        f"  pci={vendor}:{device} revision=0E target_id={int(target) if target_override is None else target_override}",
        f"  description={desc}",
        f"  driver={driver}",
        "  driver_version=6.14.10.1234",
        f"  software_or_vm_name_hint={hint_text}",
        "  GetDeviceCaps(HAL) hr=0x00000000",
        f"  DevCaps=0x{dev_caps:08X} HW_TnL={hw_tnl} HW_raster={hw_raster} PUREDEVICE_cap={pure_cap}",
        f"  VS=0x{vs:08X} PS=0x{ps:08X} MaxTexture=4096x4096",
    ]
    passed = False
    shader_ok = (vs >> 16) == 0xFFFE and (vs & 0xFFFF) >= 0x0200 and (ps >> 16) == 0xFFFF and (ps & 0xFFFF) >= 0x0200
    if tool in jr.SHADER_TOOLS and not shader_ok:
        lines.append("  Both vs_2_0 and ps_2_0 capabilities required. Rendering skipped.")
    else:
        lines.append(f"  CreateDevice(HAL,HWVP) hr=0x{create_hr:08X}")
        if create_hr < 0x80000000:
            if actual_adapter is None:
                actual_adapter = index
            hwvp_only = int((not swvp) and (flags & jr.D3DCREATE_VP_MASK) == jr.D3DCREATE_HARDWARE_VERTEXPROCESSING)
            pure = int(bool(flags & jr.D3DCREATE_PUREDEVICE))
            lines.append("  GetCreationParameters hr=0x00000000")
            lines.append(
                f"  actual_adapter={actual_adapter} type={dev_type} flags=0x{flags:08X} "
                f"SWVP={swvp} HWVP_only={hwvp_only} PUREDEVICE={pure}"
            )
            if not hwvp_only or dev_type != 1 or actual_adapter != index:
                lines.append("  Device does not match requested HAL/HWVP. Rendering skipped.")
            else:
                rbody, passed = _render_body(
                    tool,
                    bad_sample=bad_sample,
                    draw_hr=draw_hr,
                    full_errors=full_errors,
                    readback_pitch=readback_pitch,
                )
                lines.extend(rbody)

    pass_str = pass_override if pass_override is not None else ("PASS" if passed else "FAIL")
    s_val = int(suspect) if suspect_override is None else suspect_override
    t_val = int(target) if target_override is None else target_override
    lines.append(f"  {jr.TOOL_CASES[tool]}={pass_str} target_id={t_val} suspect_or_inconsistent={s_val}")
    c_status = 2 if not target else (1 if not passed else (2 if suspect else 0))
    return lines, c_status


def _d3d9_report(
    tool: str,
    filename: str | None = None,
    *,
    env_kwargs: dict | None = None,
    adapter_specs: list[dict] | None = None,
    crlf: bool = True,
    bom: bool = False,
    result_override: int | None = None,
    extra_lines: list[str] | None = None,
) -> bytes:
    fname = filename or f"{tool}.txt"
    ek = dict(env_kwargs or {})
    specs = adapter_specs if adapter_specs is not None else [{}]
    ek.setdefault("adapter_count", len(specs))
    sp = ek.get("sp", 3)
    arch = ek.get("arch", 0)
    major = ek.get("major", 5)
    minor = ek.get("minor", 1)
    build = ek.get("build", 2600)
    sys_path = ek.get("sys_path", 1)
    wine = ek.get("wine", 0)
    remote = ek.get("remote", 0)
    os_ok = (major, minor, build) == (5, 1, 2600) and sp in (2, 3) and arch == 0
    runtime_clean = os_ok and sys_path == 1 and wine == 0 and remote == 0

    body = _d3d9_env(**ek)
    statuses = []
    for idx, spec in enumerate(specs):
        s = dict(spec)
        s.setdefault("index", idx)
        s.setdefault("runtime_clean", runtime_clean)
        lines, st = _adapter_block(tool, **s)
        body.extend(lines)
        statuses.append(st)
    if extra_lines:
        body.extend(extra_lines)
    result = min(statuses, default=2) if result_override is None else result_override
    return _wrap(tool, fname, body, result, crlf=crlf, bom=bom)


def _dd7_report(
    filename: str = "j19dd7.txt",
    *,
    create_hr: int = 0,
    pci: str = "8086:0F31",
    driver: str = "igxprd32.dll",
    hw_caps: int = 0x04400240,
    key_caps: int = 0x00000200,
    fx_caps: int = 0x00028000,
    bpp: int = 32,
    plain_mismatches: int = 0,
    key_mismatches: int = 0,
    stretch_mismatches: int = 0,
    suspect: int = 0,
    crlf: bool = True,
    result_override: int | None = None,
    target_override: int | None = None,
) -> bytes:
    if create_hr >= 0x80000000:
        return _wrap(
            "j19dd7",
            filename,
            [f"  DDCREATE_HARDWAREONLY hr=0x{create_hr:08X}"],
            3 if result_override is None else result_override,
            crlf=crlf,
        )

    target = pci == jr.TARGET_PCI
    if jr.software_hint(driver) and suspect == 0 and result_override is None:
        suspect = 1
    body = [
        "  DDCREATE_HARDWAREONLY hr=0x00000000",
        "  Normal hr=0x00000000",
        "  GetDeviceIdentifier hr=0x00000000",
        f"  adapter={pci} driver={driver}",
        "  GetCaps hr=0x00000000",
        f"  hw_caps=0x{hw_caps:08X} key_caps=0x{key_caps:08X}",
        "  CreateSurface hr=0x00000000",
        "  GetSurfaceDesc hr=0x00000000",
        f"  surface=0 caps=0x00004040 bpp={bpp}",
        "  CreateSurface hr=0x00000000",
        "  GetSurfaceDesc hr=0x00000000",
        f"  surface=1 caps=0x00004040 bpp={bpp}",
        "  Blt color fill hr=0x00000000",
        "  Blt color fill hr=0x00000000",
        "  Blt color fill hr=0x00000000",
        "  Blt video copy hr=0x00000000",
        "  Lock hr=0x00000000",
        f"  mapping_valid=1 mismatches={plain_mismatches}",
        "  Unlock hr=0x00000000",
    ]
    passed = plain_mismatches == 0
    body.append(f"  plain_copy={'PASS' if passed else 'INCOMPLETE'}")

    key_cap = bool(hw_caps & jr.DDCAPS_COLORKEY) and bool(key_caps & jr.DDCKEYCAPS_SRCBLT)
    if passed and key_cap:
        body.extend([
            "  SetColorKey hr=0x00000000",
            "  Blt color fill hr=0x00000000",
            "  Blt source key hr=0x00000000",
            "  Lock hr=0x00000000",
            f"  mapping_valid=1 mismatches={key_mismatches}",
            "  Unlock hr=0x00000000",
        ])
        passed = key_mismatches == 0
        body.append(f"  source_key={'PASS' if passed else 'INCOMPLETE'}")
    else:
        body.append("  source_key=SKIPPED")

    body.append(f"  fx_caps=0x{fx_caps:08X}")
    stretch_cap = (
        bool(hw_caps & jr.DDCAPS_BLTSTRETCH)
        and bool(fx_caps & (jr.DDFXCAPS_BLTSTRETCHX | jr.DDFXCAPS_BLTSTRETCHXN))
        and bool(fx_caps & (jr.DDFXCAPS_BLTSTRETCHY | jr.DDFXCAPS_BLTSTRETCHYN))
    )
    if passed and stretch_cap:
        body.extend([
            "  Blt color fill hr=0x00000000",
            "  Blt color fill hr=0x00000000",
            "  Blt color fill hr=0x00000000",
            "  Blt video copy hr=0x00000000",
            "  Lock hr=0x00000000",
            f"  mapping_valid=1 mismatches={stretch_mismatches}",
            "  Unlock hr=0x00000000",
        ])
        passed = stretch_mismatches == 0
        body.append(f"  stretch2x_point={'PASS' if passed else 'INCOMPLETE'}")
    else:
        body.append("  stretch2x_point=SKIPPED")

    t_val = int(target) if target_override is None else target_override
    body.append(f"  dd7_readback={'PASS' if passed else 'INCOMPLETE'} target={t_val} suspect={suspect}")
    res = (2 if (not target or suspect) else (0 if passed else 1)) if result_override is None else result_override
    return _wrap("j19dd7", filename, body, res, crlf=crlf)


class TestJ19Reports(unittest.TestCase):
    def _write_all_pass(self, root: Path, sp: int = 3, crlf: bool = True, bom: bool = False) -> None:
        (root / "j19dd7.txt").write_bytes(_dd7_report(crlf=crlf))
        for tool in jr.D3D9_TOOLS:
            (root / f"{tool}.txt").write_bytes(
                _d3d9_report(tool, env_kwargs={"sp": sp}, crlf=crlf, bom=bom)
            )

    def test_all_pass_sp2_and_sp3_crlf_and_bom(self) -> None:
        for sp, crlf, bom in ((2, True, False), (3, True, True), (3, False, False)):
            with self.subTest(sp=sp, crlf=crlf, bom=bom), TemporaryDirectory() as tmp:
                root = Path(tmp)
                self._write_all_pass(root, sp=sp, crlf=crlf, bom=bom)
                summary = jr.summarize_directory(root)
                self.assertEqual(summary.exit_code, 0)
                text = jr.format_summary(summary)
                for tool in jr.TOOLS:
                    self.assertIn(f"[{tool}]", text)
                    self.assertEqual(summary.reports_by_tool[tool][0].status, jr.STATUS_PASS)
                self.assertIn("不构成 GPU 硬件执行结论", text)

    def test_dd7_optional_subtests_skipped_still_candidate_pass(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19dd7.txt").write_bytes(_dd7_report(hw_caps=0x04000040, key_caps=0, fx_caps=0, bpp=16))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            dd7 = summary.reports_by_tool["j19dd7"][0]
            self.assertEqual(dd7.status, jr.STATUS_PASS)
            joined = " ".join(dd7.notes)
            self.assertIn("source_key=SKIPPED", joined)
            self.assertIn("stretch2x_point=SKIPPED", joined)

    def test_numbered_and_uppercase_filenames(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19dd7.txt").unlink()
            (root / "J19DD7.TXT").write_bytes(_dd7_report(filename="j19dd7.txt"))
            (root / "j19d3d-102.txt").write_bytes(_d3d9_report("j19d3d", filename="j19d3d-102.txt"))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            self.assertEqual([r.filename for r in summary.reports_by_tool["j19dd7"]], ["J19DD7.TXT"])
            self.assertEqual(len(summary.reports_by_tool["j19d3d"]), 2)

    def test_missing_tools(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            empty = jr.summarize_directory(root)
            self.assertEqual(empty.exit_code, 1)
            text = jr.format_summary(empty)
            for tool in jr.TOOLS:
                self.assertIn(f"未找到 {tool}.txt", text)

            self._write_all_pass(root)
            (root / "j19tex.txt").unlink()
            partial = jr.summarize_directory(root)
            self.assertEqual(partial.exit_code, 1)
            self.assertEqual(partial.reports_by_tool["j19tex"], [])
            self.assertIn("缺失工具: j19tex", jr.format_summary(partial))

    def test_wrong_device_suspect(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(_d3d9_report("j19d3d", adapter_specs=[{"pci": "8086:0162"}]))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 2)
            self.assertEqual(summary.reports_by_tool["j19d3d"][0].status, jr.STATUS_SUSPECT)

        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19dd7.txt").write_bytes(_dd7_report(pci="10DE:1234"))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 2)
            self.assertEqual(summary.reports_by_tool["j19dd7"][0].status, jr.STATUS_SUSPECT)

    def test_skipped_cases(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19shader.txt").write_bytes(
                _d3d9_report("j19shader", adapter_specs=[{"vs": 0xFFFE0101, "ps": 0xFFFF0104}])
            )
            (root / "j19tex.txt").write_bytes(
                _d3d9_report("j19tex", adapter_specs=[{"vs": 0xFFFE0200, "ps": 0xFFFF0104}])
            )
            (root / "j19d3d.txt").write_bytes(
                _d3d9_report("j19d3d", adapter_specs=[{"swvp": 1}])
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            for tool in ("j19shader", "j19tex", "j19d3d"):
                self.assertEqual(summary.reports_by_tool[tool][0].status, jr.STATUS_SKIP)

    def test_failure_cases_across_all_tools(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "j19dd7.txt").write_bytes(_dd7_report(create_hr=0x80004005))
            (root / "j19dd7-001.txt").write_bytes(_dd7_report(filename="j19dd7-001.txt", plain_mismatches=4))
            (root / "j19d3d.txt").write_bytes(_d3d9_report("j19d3d", adapter_specs=[{"bad_sample": True}]))
            (root / "j19scene.txt").write_bytes(_d3d9_report("j19scene", adapter_specs=[{"draw_hr": 0x8876086C}]))
            (root / "j19depth.txt").write_bytes(_d3d9_report("j19depth", adapter_specs=[{"full_errors": 3}]))
            (root / "j19shader.txt").write_bytes(_d3d9_report("j19shader", adapter_specs=[{"create_hr": 0x8876086A}]))
            (root / "j19tex.txt").write_bytes(_d3d9_report("j19tex", adapter_specs=[{"readback_pitch": 128}]))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            for tool in jr.TOOLS:
                for report in summary.reports_by_tool[tool]:
                    self.assertEqual(report.status, jr.STATUS_FAIL, (tool, report))

    def test_suspect_environments(self) -> None:
        bad_envs = [
            {"sp": 1},
            {"major": 6, "minor": 0, "build": 6002, "sp": 2},
            {"arch": 9},
            {"wine": 1},
            {"remote": 1},
            {"sys_path": 0},
        ]
        for env in bad_envs:
            with self.subTest(env=env), TemporaryDirectory() as tmp:
                root = Path(tmp)
                self._write_all_pass(root)
                (root / "j19d3d.txt").write_bytes(_d3d9_report("j19d3d", env_kwargs=env))
                summary = jr.summarize_directory(root)
                self.assertEqual(summary.exit_code, 2)
                self.assertEqual(summary.reports_by_tool["j19d3d"][0].status, jr.STATUS_SUSPECT)

        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(_d3d9_report("j19d3d", adapter_specs=[{"dev_caps": 0x00080000}]))
            (root / "j19dd7.txt").write_bytes(_dd7_report(suspect=1))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 2)
            self.assertEqual(summary.reports_by_tool["j19d3d"][0].status, jr.STATUS_SUSPECT)
            self.assertEqual(summary.reports_by_tool["j19dd7"][0].status, jr.STATUS_SUSPECT)

    def test_multi_adapter_no_splicing(self) -> None:
        # Target fails, other passes -> FAIL (never spliced to PASS)
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(
                _d3d9_report("j19d3d", adapter_specs=[
                    {"pci": "8086:0F31", "bad_sample": True},
                    {"pci": "10DE:1234"},
                ])
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            r = summary.reports_by_tool["j19d3d"][0]
            self.assertEqual(r.status, jr.STATUS_FAIL)
            self.assertEqual(r.adapters[0].status, jr.STATUS_FAIL)
            self.assertEqual(r.adapters[1].status, jr.STATUS_NON_TARGET)

        # Target skips, other passes -> SKIP
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19shader.txt").write_bytes(
                _d3d9_report("j19shader", adapter_specs=[
                    {"pci": "8086:0F31", "vs": 0xFFFE0101, "ps": 0xFFFF0101},
                    {"pci": "10DE:1234"},
                ])
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            self.assertEqual(summary.reports_by_tool["j19shader"][0].status, jr.STATUS_SKIP)

        # Other adapter 0, clean target adapter 1 -> PASS
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(
                _d3d9_report("j19d3d", adapter_specs=[
                    {"pci": "10DE:1234"},
                    {"pci": "8086:0F31", "actual_adapter": 1},
                ])
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            r = summary.reports_by_tool["j19d3d"][0]
            self.assertEqual(r.status, jr.STATUS_PASS)
            self.assertEqual(r.adapters[1].status, jr.STATUS_PASS)

        # Target adapter 1 returns actual_adapter=0 -> SKIP (mismatch)
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(
                _d3d9_report("j19d3d", adapter_specs=[
                    {"pci": "10DE:1234"},
                    {"pci": "8086:0F31", "actual_adapter": 0},
                ])
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            self.assertEqual(summary.reports_by_tool["j19d3d"][0].status, jr.STATUS_SKIP)

    def test_cross_file_fail_and_pass_kept_separate(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").write_bytes(_d3d9_report("j19d3d", adapter_specs=[{"bad_sample": True}]))
            (root / "j19d3d-001.txt").write_bytes(_d3d9_report("j19d3d", filename="j19d3d-001.txt"))
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 1)
            statuses = [(r.filename, r.status) for r in summary.reports_by_tool["j19d3d"]]
            self.assertEqual(statuses, [("j19d3d-001.txt", jr.STATUS_PASS), ("j19d3d.txt", jr.STATUS_FAIL)])

    def test_pollution_tampering_encoding_and_size_limits(self) -> None:
        valid_d3d = _d3d9_report("j19d3d")
        bad_payloads = {
            "truncated": valid_d3d.rsplit(b"\r\n", 2)[0] + b"\r\n",
            "wrong_tool": valid_d3d,  # placed into j19shader.txt below
            "injected_line": _d3d9_report("j19d3d", extra_lines=["  extra=INJECTED_CANARY"]),
            "tampered_target": _d3d9_report("j19d3d", adapter_specs=[{"pci": "8086:0162", "target_override": 1}]),
            "tampered_result": _d3d9_report("j19d3d", adapter_specs=[{"bad_sample": True}], result_override=0),
            "tampered_xp": _d3d9_report("j19d3d", env_kwargs={"sp": 1, "xp_flag": 1}),
            "hidden_hint": _d3d9_report("j19d3d", adapter_specs=[{"desc": "Wine Wrapper", "hint": "none"}]),
            "unicode_sep": valid_d3d.replace(b"Intel HD", "Intel\u2028HD".encode("utf-8")),
            "bare_cr": valid_d3d.replace(b"Intel HD", b"Intel\rHD"),
            "nul_byte": valid_d3d + b"\x00",
            "bad_utf8": valid_d3d.replace(b"reported_os=", b"reported_os=\xff\xfe"),
            "non_ascii_fixed": valid_d3d.replace(b"pci=8086:0F31", "pci=8086:0F31中".encode("cp936")),
            "oversized": b"A" * (jr.MAX_FILE_BYTES + 1),
        }
        for name, data in bad_payloads.items():
            with self.subTest(case=name), TemporaryDirectory() as tmp:
                root = Path(tmp)
                self._write_all_pass(root)
                target_file = "j19shader.txt" if name == "wrong_tool" else "j19d3d.txt"
                (root / target_file).write_bytes(data)
                summary = jr.summarize_directory(root)
                self.assertEqual(summary.exit_code, 2, name)
                checked = summary.reports_by_tool["j19shader" if name == "wrong_tool" else "j19d3d"][0]
                self.assertEqual(checked.status, jr.STATUS_SUSPECT, name)
                self.assertNotIn("INJECTED_CANARY", jr.format_summary(summary))

    def test_symlinks_unrelated_files_and_redaction(self) -> None:
        secret_drv = "SECRET_DRIVER_TOKEN_99"
        secret_desc = "SECRET_DESC_WINE_TOKEN_88"
        secret_file = "SECRET_UNRELATED_NAME_77.txt"
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            outside = Path(tmp) / "outside_dir"
            outside.mkdir()
            (outside / "real_j19d3d.txt").write_bytes(_d3d9_report("j19d3d"))

            self._write_all_pass(root)
            (root / "j19d3d.txt").unlink()
            os.symlink(outside / "real_j19d3d.txt", root / "j19d3d.txt")

            # Unrelated files and invalid numeric suffixes must be ignored.
            (root / "j19probe.txt").write_text("probe data", encoding="utf-8")
            (root / "J19VBE.TXT").write_text("vbe data", encoding="utf-8")
            (root / "j19d3d-000.txt").write_bytes(_d3d9_report("j19d3d", filename="j19d3d.txt"))
            (root / "j19d3d-1000.txt").write_bytes(_d3d9_report("j19d3d", filename="j19d3d.txt"))
            (root / secret_file).write_text("secret", encoding="utf-8")
            (root / "j19scene.txt").unlink()
            (root / "j19scene.txt").mkdir()  # directory with report name ignored

            # Put secrets inside valid driver/description fields (one suspect via wine hint).
            (root / "j19dd7.txt").write_bytes(_dd7_report(driver=f"wine_{secret_drv}.dll", suspect=1))
            (root / "j19shader.txt").write_bytes(
                _d3d9_report("j19shader", adapter_specs=[{"driver": secret_drv, "desc": secret_desc}])
            )

            summary = jr.summarize_directory(root)
            output = jr.format_summary(summary)
            self.assertEqual(summary.exit_code, 2)
            # Symlinked j19d3d.txt and directory j19scene.txt must appear as missing.
            self.assertEqual(summary.reports_by_tool["j19d3d"], [])
            self.assertEqual(summary.reports_by_tool["j19scene"], [])
            # Secrets must never be echoed.
            for secret in (secret_drv, secret_desc, secret_file):
                self.assertNotIn(secret, output)

            # Symlinked directory argument must be rejected with exit code 2.
            link_dir = root / "link_to_outside"
            os.symlink(outside, link_dir)
            rejected = jr.summarize_directory(link_dir)
            self.assertEqual(rejected.exit_code, 2)
            self.assertTrue(rejected.limit_error)

    def test_cp936_local_codepage_narrow_fields(self) -> None:
        cp936_desc = "英特尔核芯显卡".encode("cp936")
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            d3d_bytes = _d3d9_report("j19d3d").replace(b"Intel HD Graphics", cp936_desc)
            (root / "j19d3d.txt").write_bytes(d3d_bytes)
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            r = summary.reports_by_tool["j19d3d"][0]
            self.assertEqual(r.status, jr.STATUS_PASS)
            output = jr.format_summary(summary)
            self.assertIn("非 UTF-8", output)
            self.assertIn("编码受限", output)
            self.assertNotIn("英特尔核芯显卡", output)

        # CP936 description containing Wine must never become candidate pass.
        for hint in ("wine", "none"):
            with self.subTest(hint=hint), TemporaryDirectory() as tmp:
                root = Path(tmp)
                self._write_all_pass(root)
                wine_desc = b"Wine " + cp936_desc
                base = _d3d9_report(
                    "j19d3d",
                    adapter_specs=[{"desc": "Intel HD Graphics", "hint": hint}],
                    result_override=2 if hint == "wine" else 0,
                )
                tampered = base.replace(
                    b"  description=Intel HD Graphics", b"  description=" + wine_desc
                )
                if hint == "wine":
                    tampered = tampered.replace(
                        b"suspect_or_inconsistent=0", b"suspect_or_inconsistent=1"
                    )
                (root / "j19d3d.txt").write_bytes(tampered)
                summary = jr.summarize_directory(root)
                self.assertEqual(summary.exit_code, 2)
                self.assertEqual(summary.reports_by_tool["j19d3d"][0].status, jr.STATUS_SUSPECT)
                output = jr.format_summary(summary)
                self.assertNotIn("英特尔核芯显卡", output)

        # CP936 narrow bytes in j19dd7 driver= field.
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            dd7_clean = _dd7_report().replace(b"driver=igxprd32.dll", b"driver=" + cp936_desc)
            (root / "j19dd7.txt").write_bytes(dd7_clean)
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            self.assertEqual(summary.reports_by_tool["j19dd7"][0].status, jr.STATUS_PASS)
            output = jr.format_summary(summary)
            self.assertIn("非 UTF-8", output)
            self.assertNotIn("英特尔核芯显卡", output)

        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            dd7_wine = _dd7_report(suspect=1).replace(
                b"driver=igxprd32.dll", b"driver=Wine_" + cp936_desc
            )
            (root / "j19dd7.txt").write_bytes(dd7_wine)
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 2)
            self.assertEqual(summary.reports_by_tool["j19dd7"][0].status, jr.STATUS_SUSPECT)

    def test_report_identity_matches_filename_case_insensitively(self) -> None:
        # Case-only difference must pass.
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            (root / "j19d3d.txt").unlink()
            (root / "J19D3D-024.TXT").write_bytes(
                _d3d9_report("j19d3d", filename="j19d3d-024.txt")
            )
            summary = jr.summarize_directory(root)
            self.assertEqual(summary.exit_code, 0)
            r = summary.reports_by_tool["j19d3d"][0]
            self.assertEqual(r.filename, "J19D3D-024.TXT")
            self.assertEqual(r.status, jr.STATUS_PASS)

        # Mismatched numbering must be flagged as suspect, never candidate pass.
        mismatches = (
            ("j19d3d.txt", _d3d9_report("j19d3d", filename="j19d3d-024.txt"), "j19d3d"),
            ("j19d3d-001.txt", _d3d9_report("j19d3d", filename="j19d3d-024.txt"), "j19d3d"),
            ("j19dd7.txt", _dd7_report(filename="j19dd7-001.txt"), "j19dd7"),
        )
        for fname, content, tool in mismatches:
            with self.subTest(filename=fname), TemporaryDirectory() as tmp:
                root = Path(tmp)
                self._write_all_pass(root)
                (root / f"{tool}.txt").unlink(missing_ok=True)
                (root / fname).write_bytes(content)
                summary = jr.summarize_directory(root)
                self.assertEqual(summary.exit_code, 2, fname)
                self.assertEqual(summary.reports_by_tool[tool][0].status, jr.STATUS_SUSPECT, fname)
                self.assertIn("编号不一致", jr.format_summary(summary))

    def test_cli_end_to_end(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_all_pass(root)
            script = Path(__file__).resolve().parent / "j19_reports.py"
            proc = subprocess.run(
                [sys.executable, str(script), str(root)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr + proc.stdout)
            self.assertIn("候选通过 6", proc.stdout)
            self.assertIn("不构成 GPU 硬件执行结论", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)

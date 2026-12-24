#!/usr/bin/env python3
"""
Standalone verification suite for Ys X: Proud Nordics MOD Manager v1.6+.

Modes:
  --mode core       Verify thin winmm.dll proxy + core mod_manager ABI/exports/manifest only.
  --mode installed  Dynamically verify core + all currently installed MODs and runtime logs.
"""

import argparse
import re
from collections import Counter
import hashlib
import struct
import sys
from pathlib import Path

def latest_session(text, marker):
    at = text.rfind(marker)
    return text[text.rfind("\n", 0, at)+1:] if at >= 0 else ""


def core_initializations(text):
    current = latest_session(text, "[MODMGR] [CORE_INIT]")
    return Counter(re.findall(r"\[PLUGIN\] \[(?:EARLY_)?INIT_OK\] ([\w-]+_core)\\plugin\.dll initialized\b", current))


def service_records(text):
    current = latest_session(text, "[MODMGR] [CORE_INIT]")
    return re.findall(r"\[MODMGR\] \[CORE_SERVICE\] (ysx\.\w+) owner=([\w-]+) version=(\d+)\b", current)


EXPECTED_WINMM_EXPORTS = {
    "timeGetTime", "timeBeginPeriod", "timeEndPeriod", "timeGetDevCaps",
    "timeSetEvent", "timeKillEvent",
    "waveInGetNumDevs", "waveInGetDevCapsW", "waveInOpen", "waveInClose",
    "waveInPrepareHeader", "waveInUnprepareHeader", "waveInAddBuffer",
    "waveInStart", "waveInReset",
    "waveOutGetNumDevs", "waveOutGetDevCapsW", "waveOutGetErrorTextW",
    "waveOutOpen", "waveOutClose", "waveOutPrepareHeader",
    "waveOutUnprepareHeader", "waveOutWrite", "waveOutReset",
    "PlaySoundA", "PlaySoundW", "joyGetNumDevs", "joyGetPosEx", "joyGetDevCapsW",
}

FORBIDDEN_WINMM_IMPORTS = {
    "d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "gdi32.dll", "shell32.dll", "user32.dll",
}

REQUIRED_CORE_EXPORTS = {
    "YsXCore_GetABIVersion",
    "YsXCore_BootstrapV1",
    "YsXCore_Shutdown",
}


class TestRunner:
    def __init__(self):
        self.passed = 0
        self.failed = 0
        self.warnings = 0

    def check(self, cond: bool, name: str, detail: str = ""):
        if cond:
            self.passed += 1
            print(f"  [PASS] {name}" + (f" ({detail})" if detail else ""))
        else:
            self.failed += 1
            print(f"  [FAIL] {name}" + (f" -> {detail}" if detail else ""))

    def warn(self, name: str, detail: str = ""):
        self.warnings += 1
        print(f"  [WARN] {name}" + (f" -> {detail}" if detail else ""))


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_pe_imports_exports(path: Path):
    data = path.read_bytes()
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise ValueError("Not a valid MZ file")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Missing PE signature")

    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise ValueError(f"Expected PE32+ (0x20B), got 0x{magic:X}")

    dd_off = opt_off + 112
    exp_rva, exp_sz = struct.unpack_from("<II", data, dd_off + 0)
    imp_rva, imp_sz = struct.unpack_from("<II", data, dd_off + 8)

    sec_off = opt_off + opt_size
    sections = []
    for i in range(num_sections):
        off = sec_off + i * 40
        vsize, vaddr, raw_sz, raw_ptr = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vaddr, max(vsize, raw_sz), raw_ptr, raw_sz))

    def rva_to_off(rva: int):
        for vaddr, span, raw_ptr, raw_sz in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta < raw_sz:
                    return raw_ptr + delta
        return None

    def read_cstr(off: int) -> str:
        end = data.find(b"\x00", off)
        return "" if end < 0 else data[off:end].decode("ascii", errors="replace")

    exports = set()
    if exp_rva and exp_sz:
        eo = rva_to_off(exp_rva)
        if eo is not None:
            num_names = struct.unpack_from("<I", data, eo + 24)[0]
            names_rva = struct.unpack_from("<I", data, eo + 32)[0]
            no = rva_to_off(names_rva)
            if no is not None:
                for i in range(num_names):
                    nrva = struct.unpack_from("<I", data, no + i * 4)[0]
                    n_off = rva_to_off(nrva)
                    if n_off is not None:
                        exports.add(read_cstr(n_off))

    imports = set()
    if imp_rva and imp_sz:
        io = rva_to_off(imp_rva)
        if io is not None:
            while io + 20 <= len(data):
                orig_ft, _, _, name_rva, ft = struct.unpack_from("<IIIII", data, io)
                if orig_ft == 0 and name_rva == 0 and ft == 0:
                    break
                n_off = rva_to_off(name_rva)
                if n_off is not None:
                    imports.add(read_cstr(n_off).lower())
                io += 20

    return exports, imports


def parse_kv_file(path: Path) -> dict:
    out = {}
    if not path.is_file():
        return out
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        s = line.strip()
        if not s or s.startswith("#") or s.startswith(";") or s.startswith("["):
            continue
        if "=" in s:
            k, v = s.split("=", 1)
            out[k.strip().lower()] = v.strip()
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Ys X: Proud Nordics MOD Manager installation.")
    parser.add_argument("--game-dir", type=Path, required=True, help="Path to game directory containing ysx_pn.exe")
    parser.add_argument("--build-dir", type=Path, default=None, help="Optional build directory for SHA-256 check")
    parser.add_argument("--mode", choices=["core", "installed"], default="installed", help="Verification mode")
    args = parser.parse_args()

    game_root = args.game_dir
    mods_root = game_root / "YsX PN Mod" / "mods"
    cores = [mods_root.parent / "core_mod" / (name + "_core") / "plugin.dll"
             for name in ("character","content","lang","world","ui","save","system")]
    logs_root = game_root / "YsX PN Mod" / "logs"
    tr = TestRunner()

    print("=== 1. Core Binary & PE32+ Isolation Audit ===")
    d_winmm = game_root / "winmm.dll"
    d_mgr = mods_root / "mod_manager" / "plugin.dll"
    tr.check(d_winmm.is_file(), "winmm.dll present in game root")
    tr.check(d_mgr.is_file(), "mod_manager\\plugin.dll present")

    if d_winmm.is_file():
        exps, imps = parse_pe_imports_exports(d_winmm)
        missing = EXPECTED_WINMM_EXPORTS - exps
        tr.check(not missing, "winmm.dll exports all 29 WINMM forwards", f"{len(exps)} exports")
        bad_imps = FORBIDDEN_WINMM_IMPORTS & imps
        tr.check(not bad_imps, "winmm.dll has ZERO graphics/UI/shell imports", f"imports={sorted(imps)}")

    if d_mgr.is_file():
        exps, _ = parse_pe_imports_exports(d_mgr)
        missing = REQUIRED_CORE_EXPORTS - exps
        tr.check(not missing, "mod_manager\\plugin.dll Core ABI v1 exports",
                 ", ".join(sorted(REQUIRED_CORE_EXPORTS)) if not missing else f"missing={sorted(missing)}")
        tr.check("YsXCore_Bootstrap" not in exps,
                 "mod_manager\\plugin.dll omits legacy unversioned YsXCore_Bootstrap",
                 "clean v1.6 ABI v1 baseline")

    for dll in cores:
        tr.check(dll.is_file() and "YsXMod_Init" in parse_pe_imports_exports(dll)[0],
                 f"{dll.parent.name} service entry")
        if args.build_dir:
            key = dll.parent.name
            folder = key if key == "save_core" else "core_" + key[:-5]
            built = args.build_dir / "plugins" / folder / "plugin.dll"
            tr.check(built.is_file() and dll.is_file() and sha256_file(built) == sha256_file(dll),
                     f"{key} SHA-256 matches build")
    if args.build_dir:
        b_winmm = args.build_dir / "winmm.dll"
        b_mgr = args.build_dir / "plugins" / "mod_manager" / "plugin.dll"
        if b_winmm.is_file() and d_winmm.is_file():
            tr.check(sha256_file(b_winmm) == sha256_file(d_winmm), "winmm.dll SHA-256 matches build")
        if b_mgr.is_file() and d_mgr.is_file():
            tr.check(sha256_file(b_mgr) == sha256_file(d_mgr), "mod_manager\\plugin.dll SHA-256 matches build")

    print("\n=== 2. Core Manifest & Zero-Overwrite Guard ===")
    mgr_ini = parse_kv_file(mods_root / "mod_manager" / "mod.ini")
    tr.check("name" in mgr_ini and mgr_ini.get("priority") == "1000",
             "mod_manager\\mod.ini valid (host-enforced core lock)",
             f"prio={mgr_ini.get('priority')}")
    forbidden_tbl = [str(p.relative_to(mods_root)) for p in mods_root.rglob("t_status_base_define.tbl")] if mods_root.is_dir() else []
    tr.check(not forbidden_tbl, "No t_status_base_define.tbl in any MOD override",
             "clean" if not forbidden_tbl else str(forbidden_tbl))

    if args.mode == "installed":
        print("\n=== 3. Dynamic Installed MODs & Runtime Logs ===")
        installed_mods = sorted([p.name for p in mods_root.iterdir() if p.is_dir()]) if mods_root.is_dir() else []
        tr.check("mod_manager" in installed_mods, f"Discovered {len(installed_mods)} installed MOD folder(s)",
                 ", ".join(installed_mods))

        for mod_id in installed_mods:
            if mod_id.lower() == "mod_manager":
                continue
            dll = mods_root / mod_id / "plugin.dll"
            if dll.is_file():
                exps, _ = parse_pe_imports_exports(dll)
                has_entry = bool({"YsXMod_EarlyInit", "YsXMod_Init"} & exps)
                tr.check(has_entry, f"{mod_id}\\plugin.dll exports valid plugin entry")

        boot_log = logs_root / "bootstrap.log"
        if boot_log.is_file():
            btext = boot_log.read_text(encoding="utf-8", errors="replace")
            btext = latest_session(btext, "[BOOT_BEGIN]")
            bwarns = [ln for ln in btext.splitlines() if "[WARN]" in ln or "[ERROR]" in ln]
            tr.check(len(bwarns) == 0, "bootstrap.log has 0 WARN / 0 ERROR", f"issues={len(bwarns)}")
            tr.check("[BOOT_BEGIN]" in btext and "[CORE_READY] Result=SUCCESS" in btext,
                     "bootstrap.log confirms clean session [BOOT_BEGIN] -> [CORE_READY]")

        chs_log = logs_root / "chs_mod.log"
        if chs_log.is_file():
            log_mtime = chs_log.stat().st_mtime
            for rel_dll in (
                mods_root / "mod_manager" / "plugin.dll",
                *cores,
            ):
                if rel_dll.is_file():
                    tr.check(
                        log_mtime >= rel_dll.stat().st_mtime - 1.0,
                        f"chs_mod.log is newer than {rel_dll.parent.name}\\plugin.dll",
                        "launch game once after rebuild to refresh log",
                    )
            ltext = chs_log.read_text(encoding="utf-8", errors="replace")
            ltext = latest_session(ltext, "[MODMGR] [CORE_INIT]")
            counts = core_initializations(ltext)
            records = service_records(ltext)
            for core in cores:
                key = core.parent.name
                service = "ysx." + key[:-5]
                version = "2" if key == "world_core" else "1"
                matching = [(owner, ver) for name,owner,ver in records if name == service]
                tr.check(matching == [(key, version)], f"{service} v{version} provided once by {key}",
                         f"observed={matching}")
                tr.check(counts[key] == 1, f"Latest session initialized {key} once", f"count={counts[key]}")
            tr.check(bool(re.search(r"\[PLUGINS_READY\] Summary: .*Failed=0\b", ltext)),
                     "Latest plugin summary reports no initialization failure")
            warns = [ln for ln in ltext.splitlines() if "[WARN]" in ln]
            errs = [ln for ln in ltext.splitlines() if "[ERROR]" in ln]
            tr.check(len(warns) == 0 and len(errs) == 0, "chs_mod.log has 0 WARN / 0 ERROR",
                     f"WARN={len(warns)}, ERROR={len(errs)}")
            tr.check("MainThreadBootstrap=1" in ltext, "Log confirms MainThreadBootstrap=1")
            tr.check("[MODMGR] [PLUGINS_READY] Summary:" in ltext, "Log confirms PLUGINS_READY summary")
            tr.check("[MODMGR] [PRESENT_HOOK]" in ltext, "Log confirms DX11 Present hook active")
        else:
            tr.check(False, "Latest session evidence missing", "No chs_mod.log")

    print(f"\n=== Summary: {tr.passed} passed, {tr.failed} failed, {tr.warnings} warning(s) ===")
    return 0 if tr.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

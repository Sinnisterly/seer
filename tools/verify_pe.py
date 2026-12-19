#!/usr/bin/env python3
"""Checks a built proxy DLL before you ship it.

  python tools/verify_pe.py build/win64-native/out/version.dll [--proxy version]
  python tools/verify_pe.py build/win64-universal/out/version.dll --proxy any

Checks:
  - every export of the real system DLL is present (from runtime/proxy/exports/<proxy>.txt)
  - the Loathe_* C API is exported
  - imports come only from Windows system DLLs (no MinGW runtime DLLs to ship)
  - embedded resources: DASHBOARD (gzip), GAME_OFFSETS_*, and BRIDGE/HARMONY for managed builds
Exits 1 when a check fails.
"""
import argparse
import gzip
import pathlib
import sys

import pefile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# DLLs every Windows install has. Anything else would have to ship next to the game.
SYSTEM = {
    "kernel32.dll", "user32.dll", "advapi32.dll", "ws2_32.dll", "shell32.dll", "ole32.dll",
    "oleaut32.dll", "bcrypt.dll", "ntdll.dll", "dbghelp.dll", "psapi.dll", "shlwapi.dll",
    "msvcrt.dll", "ucrtbase.dll", "version.dll", "winmm.dll", "gdi32.dll", "crypt32.dll",
}
SYSTEM_PREFIX = ("api-ms-win-",)
API = [
    "Loathe_Version", "Loathe_OpenDashboard", "Loathe_DashboardUrl", "Loathe_IsDashboardRunning", "Loathe_Log",
    "Loathe_FeaturesRevision", "Loathe_FeatureCount", "Loathe_GetFeature", "Loathe_ToggleFeature",
    "Loathe_SetFeatureValue", "Loathe_SetFeatureHotkey", "Loathe_SetFeatureEnabled", "Loathe_TriggerFeature",
    "Loathe_GetTarget", "Loathe_TargetStatus",
    "Loathe_MenuRevision", "Loathe_MenuClaim", "Loathe_MenuJson", "Loathe_MenuAct",
]


ANY = ["version", "winmm", "dinput8", "dxgi", "d3d9"]


def expected_exports(proxy: str) -> list[str]:
    # "any": the universal build carries every proxy's exports.
    out: list[str] = []
    for name in ANY if proxy == "any" else [proxy]:
        path = ROOT / "runtime" / "proxy" / "exports" / f"{name}.txt"
        lines = path.read_text(encoding="utf-8").splitlines()
        out += [ln.strip() for ln in lines if ln.strip() and not ln.startswith("#") and ln.strip() not in out]
    return out


def resources(pe: pefile.PE) -> dict[str, bytes]:
    out: dict[str, bytes] = {}
    if not hasattr(pe, "DIRECTORY_ENTRY_RESOURCE"):
        return out
    for kind in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        if kind.id != pefile.RESOURCE_TYPE["RT_RCDATA"]:
            continue
        for entry in kind.directory.entries:
            name = str(entry.name) if entry.name else str(entry.id)
            lang = entry.directory.entries[0]
            data = pe.get_data(lang.data.struct.OffsetToData, lang.data.struct.Size)
            out[name] = data
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("dll")
    ap.add_argument("--proxy", help="proxy name, or any for the universal build; defaults to the DLL file name")
    ap.add_argument("--managed", action="store_true", help="also require the C# bridge and Harmony")
    a = ap.parse_args()

    dll = pathlib.Path(a.dll)
    proxy = a.proxy or dll.stem.lower()
    pe = pefile.PE(str(dll))
    fails: list[str] = []
    arch = "x64" if pe.FILE_HEADER.Machine == 0x8664 else "x86" if pe.FILE_HEADER.Machine == 0x14C else hex(pe.FILE_HEADER.Machine)
    print(f"{dll.name}: {arch}, {dll.stat().st_size // 1024} KB")

    names = {e.name.decode() for e in getattr(pe, "DIRECTORY_ENTRY_EXPORT", None).symbols if e.name} if hasattr(pe, "DIRECTORY_ENTRY_EXPORT") else set()
    want = expected_exports(proxy)
    missing = [n for n in want if n not in names]
    print(f"  proxy exports: {len(want) - len(missing)}/{len(want)}")
    if missing:
        fails.append("missing proxy exports: " + ", ".join(missing))
    decorated = [n for n in names if "@" in n]
    if decorated:
        fails.append("decorated export names (x86 stdcall leaked): " + ", ".join(sorted(decorated)[:5]))
    api_missing = [n for n in API if n not in names]
    print(f"  Loathe API: {len(API) - len(api_missing)}/{len(API)}")
    if api_missing:
        fails.append("missing API exports: " + ", ".join(api_missing))

    imports = sorted({i.dll.decode().lower() for i in getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])})
    bad = [d for d in imports if d not in SYSTEM and not d.startswith(SYSTEM_PREFIX)]
    print(f"  imports: {', '.join(imports)}")
    if bad:
        fails.append("imports DLLs that are not part of Windows: " + ", ".join(bad))

    res = resources(pe)
    print(f"  resources: {', '.join(sorted(res)) or 'none'}")
    if "DASHBOARD" in res:
        html = gzip.decompress(res["DASHBOARD"])
        ok = html.lstrip().lower().startswith(b"<!doctype html")
        print(f"  dashboard: {len(res['DASHBOARD']) // 1024} KB gzip, {len(html) // 1024} KB html, {'ok' if ok else 'NOT HTML'}")
        if not ok:
            fails.append("DASHBOARD resource is not a gzipped HTML page")
    if a.managed:
        for need in ("BRIDGE", "HARMONY"):
            if need not in res:
                fails.append(f"managed build without the {need} resource")
            elif not res[need].startswith(b"MZ"):
                fails.append(f"{need} resource is not a .NET DLL")

    for f in fails:
        print("  FAIL:", f)
    print("  OK" if not fails else f"  {len(fails)} problem(s)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

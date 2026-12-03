"""Assembles BISR-Windows-x64.zip: the launcher, the recompiler, its configuration and the
bundled build tools. Never game data or game code - the game is built on the player's PC.

Usage: python scripts/package_windows.py --launcher <BISR.exe> --tools <folder with tools/>
                                         --out <folder> [--version 0.2.0-preview]

<folder with tools/> is what scripts/fetch_windows_tools.py --dest produced.
Writes <out>/BISR-Windows-x64.zip and <out>/BISR-Windows-x64.zip.sha256.
"""
import argparse, hashlib, re, shutil, subprocess, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = ROOT / "port"

# Anything that could be ROM content, a save or code generated from a ROM.
FORBIDDEN = re.compile(r"\.(nds|srl|dsi|sav|dsv)$|(^|/)(extract|build|orig|saves|asm)/|"
                       r"(^|/)(main|itcm|dtcm|ov\d{3}|functable)\.c$|(^|/)bios[79]\.bin$|(^|/)firmware\.bin$",
                       re.IGNORECASE)

README = """BISR {version} - Mario & Luigi: Bowser's Inside Story Recompiled (Windows x64)
================================================================================

PREVIEW BUILD. The game is not complete: battles, many story scenes and other parts are
untested or do not work yet. Back up your save file regularly (Save folder button).

How to use
----------
1. Extract this whole zip into a folder you can write to (not Program Files), for example
   C:\\Games\\BISR. Keep all folders next to BISR.exe.
2. Double-click BISR.exe.
3. Click SELECT ROM and choose your own dump of the game (.nds), or drop it on the window.
   Supported: Europe, game code CLJP, revision 0, 134,217,728 bytes,
              SHA-1 5F35BFBF79A0947740795DD770D99E8EEA3AC85E.
   The USA version (CLJE) is recognised but cannot be built yet.
4. Click BUILD GAME. BISR translates the game's code from your ROM to C and compiles it with
   the bundled tools. This takes a few minutes the first time.
5. Click PLAY.

Your ROM stays where it is and is only read. Everything BISR makes (the built game, saves,
logs, settings) goes to %LOCALAPPDATA%\\BISR. To keep it next to BISR.exe instead, create an
empty file named portable.txt in this folder.

This package contains no game data and no game code. Build tools included unchanged (see
tools\\manifest.txt for versions, sources and SHA-256 of every file): dsd, Ninja, w64devkit
(GCC), SDL 3, Python. Their licenses are in the licenses folder; BISR itself is GPL-3.0-only
(licenses\\BISR-LICENSE.txt) and based on bis-recomp by DenisTRW.

Problems? Click Log, then "Open logs folder", and attach build-*.log or game.log to your
report. The logs contain file paths and hashes but no game data.

Mario & Luigi: Bowser's Inside Story is a trademark of Nintendo. BISR is not affiliated with
or endorsed by Nintendo.
"""


def tracked(prefix):
    out = subprocess.run(["git", "ls-files", prefix], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return [ROOT / f for f in out.splitlines() if f]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--tools", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--version", default="0.2.0-preview")
    a = ap.parse_args()

    files = {}   # archive path -> source
    files["BISR.exe"] = Path(a.launcher)
    for f in tracked("port/config"):
        files[f.relative_to(PORT).as_posix()] = f
    for f in tracked("port/recomp"):
        rel = f.relative_to(PORT).as_posix()
        if rel.startswith(("recomp/runtime/", "recomp/include/")) or rel in (
                "recomp/recomp.py", "recomp/gen_ninja.py", "recomp/setup_game.py", "recomp/rom_check.py",
                "recomp/hle.txt"):
            files[rel] = f
    for f in tracked("port/licenses"):
        files["licenses/" + f.name] = f
    files["licenses/BISR-LICENSE.txt"] = ROOT / "LICENSE"
    files["licenses/THIRD_PARTY_NOTICES.md"] = ROOT / "THIRD_PARTY_NOTICES.md"
    files["licenses/bis-recomp-THIRD_PARTY_NOTICES.md"] = PORT / "THIRD_PARTY_NOTICES.md"
    tools_root = Path(a.tools)
    for f in (tools_root / "tools").rglob("*"):
        if f.is_file():
            files[f.relative_to(tools_root).as_posix()] = f

    missing = [k for k, v in files.items() if not v.exists()]
    if missing:
        sys.exit("missing:\n  " + "\n  ".join(missing))
    bad = [k for k in files if FORBIDDEN.search(k) and not k.startswith("tools/")]
    bad += [k for k in files if re.search(r"\.(nds|srl|dsi|sav|dsv)$", k, re.IGNORECASE)]
    if bad:
        sys.exit("refusing to package files that look like game data or generated game code:\n  " + "\n  ".join(bad))

    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    zpath = out / "BISR-Windows-x64.zip"
    top = "BISR-Windows-x64/"
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        z.writestr(top + "README.txt", README.format(version=a.version).replace("\n", "\r\n"))
        for arc, src in sorted(files.items()):
            z.write(src, top + arc)
    h = hashlib.sha256(zpath.read_bytes()).hexdigest()
    (out / "BISR-Windows-x64.zip.sha256").write_text(f"{h}  BISR-Windows-x64.zip\n")
    print(f"{zpath} ({len(files) + 1} files, {zpath.stat().st_size / (1 << 20):.1f} MiB) sha256={h}")


if __name__ == "__main__":
    main()

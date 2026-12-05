"""Assembles BISR-Windows-x64.zip: the launcher, the recompiler, its configuration and the
bundled build tools. Never game data or game code - the game is built on the player's PC.

Usage: python scripts/package_windows.py --launcher <BISR.exe> --tools <folder with tools/>
                                         --out <folder> [--version 0.2.0-preview]

<folder with tools/> is what scripts/fetch_windows_tools.py --dest produced.
Writes <out>/BISR-Windows-x64.zip and <out>/BISR-Windows-x64.zip.sha256.
"""
import argparse, hashlib, os, re, shutil, subprocess, sys, time, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = ROOT / "port"

# Anything that could be ROM content, a save or code generated from a ROM.
FORBIDDEN = re.compile(r"\.(nds|srl|dsi|sav|dsv)$|(^|/)(extract|build|orig|saves|asm)/|"
                       r"(^|/)(main|itcm|dtcm|ov\d{3}|functable)\.c$|(^|/)bios[79]\.bin$|(^|/)firmware\.bin$",
                       re.IGNORECASE)

README = """BISR {version} - Mario & Luigi: Bowser's Inside Story Recompiled (Windows x64)
================================================================================

PREVIEW BUILD. The game is not complete and has only had short play tests: battles, many
story scenes and saving are not confirmed to work. Back up your save file regularly (Save
folder button).

How to use
----------
1. Extract this whole zip into a folder you can write to (not Program Files), for example
   C:\\Games\\BISR. Keep all folders next to BISR.exe.
2. Double-click BISR.exe.
3. Click SELECT ROM and choose your own dump of the game (.nds), or drop it on the window.
   Europe (CLJP, revision 0, 134,217,728 bytes,
           SHA-1 5F35BFBF79A0947740795DD770D99E8EEA3AC85E): supported.
   USA    (CLJE, SHA-1 099B07D55C43601C4866D475032AB9431356CC5D): supported, short play
           test only.
   Other dumps of these two releases (different SHA-1, e.g. decrypted secure area) are
   checked module by module while building. Japan and Korea are recognised but cannot be
   built (no configuration for them exists yet). Patched or translated ROMs are refused.
4. Click BUILD GAME. BISR translates the game's code from your ROM to C and compiles it.
   The first time, BISR asks to download the C compiler (w64devkit {w64ver}, about 69 MB)
   from its official GitHub release; it checks the file's SHA-256 before using it. This
   takes a few minutes once.
5. Click PLAY.

Your ROM stays where it is and is only read. Everything BISR makes (the built game, saves,
logs, settings) goes to %LOCALAPPDATA%\\BISR. To keep it next to BISR.exe instead, create an
empty file named portable.txt in this folder.

This package contains no game data and no game code. It does contain BISR's configuration
for the European and USA releases (config folder: function names, addresses, relocations,
module hashes; no code or assets), which the build needs. Their legal status has not been
reviewed by a lawyer; see licenses\\LEGAL.md. Build tools included unchanged (see
tools\\manifest.txt for versions, sources and SHA-256 of every file): dsd, Ninja, SDL 3,
Python. Their licenses are in the licenses folder; BISR itself is GPL-3.0-only
(licenses\\BISR-LICENSE.txt) and based on bis-recomp by DenisTRW. The compiler
(w64devkit: GCC, binutils, Mingw-w64) is not included; BISR.exe downloads it, see step 4.

Problems? Click Log, then "Open logs folder", and attach build-*.log or game.log to your
report. The logs contain file paths and hashes but no game data. If the game crashes it
also writes bisr-crash-*.dmp there; that file contains the game's memory, so share it only
if you want to.

BISR is an independent, unofficial software project. It is not affiliated with, endorsed
by, sponsored by or associated with Nintendo or AlphaDream. All third-party trademarks and
copyrighted works remain the property of their respective owners. Do not share the game you
build or your ROM: they contain Nintendo's copyrighted work. Details: licenses\\LEGAL.md.

Files: CHANGELOG.txt (changes), VERSION.txt, SHA256SUMS.txt (hash of every file in this
package), SOURCES.txt (where to get the source code of BISR and of the bundled tools).
"""

SOURCES = """Source code for BISR {version} and the programs bundled in this package
=========================================================================

BISR (GPL-3.0-only): https://github.com/KarimTV15/Story-Inside  (commit {commit})
  based on bis-recomp (GPL-3.0-only): https://github.com/DenisTRW/bis-recomp

Bundled programs, unchanged, as downloaded from these official locations (versions and
SHA-256 of the downloads: scripts/windows_tools.json in the BISR source):

{tools}

Not bundled: w64devkit {w64ver} (GCC, binutils, Mingw-w64, GNU make and others; GPL-3.0 and
other licences). BISR.exe downloads it from its author's release on the user's PC:
  {w64url}
Its source code and build recipe: https://github.com/skeeto/w64devkit/tree/v{w64ver}
"""


def tracked(prefix):
    out = subprocess.run(["git", "ls-files", prefix], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return [ROOT / f for f in out.splitlines() if f]


def git_commit():
    try:
        return subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True,
                              check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def generated_texts(version):
    """README.txt, VERSION.txt, CHANGELOG.txt and SOURCES.txt (CRLF line endings)."""
    import json
    tools = json.loads((ROOT / "scripts" / "windows_tools.json").read_text(encoding="utf-8"))["tools"]
    w64t = next((t for t in tools if t["name"].startswith("w64devkit")), {"version": "?", "url": "?"})
    w64 = w64t["version"]
    lines = "\n".join(f"  {t['name']} {t['version']} ({t['license']})\n    {t['url']}" for t in tools
                      if t.get("bundle", True))
    commit = git_commit()
    texts = {
        "README.txt": README.format(version=version, w64ver=w64),
        "VERSION.txt": f"BISR {version}\ncommit {commit}\n",
        "CHANGELOG.txt": (ROOT / "CHANGELOG.md").read_text(encoding="utf-8"),
        "SOURCES.txt": SOURCES.format(version=version, commit=commit, tools=lines, w64ver=w64, w64url=w64t["url"]),
    }
    return {k: v.replace("\r\n", "\n").replace("\n", "\r\n") for k, v in texts.items()}



def zip_time():
    t = os.environ.get("SOURCE_DATE_EPOCH")
    if not t:
        try:
            t = subprocess.run(["git", "log", "-1", "--format=%ct"], capture_output=True, text=True,
                               cwd=ROOT, check=True).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            t = ""
    tm = time.gmtime(int(t) if t.isdigit() else 315532800)   # 1980-01-01 if unknown
    return (max(tm.tm_year, 1980),) + tuple(tm[1:6])

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--tools", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--version", default=None, help="default: kVersion from include/bisr/launcher/core.h")
    a = ap.parse_args()
    if not a.version:
        m = re.search(r'kVersion\s*=\s*"([^"]+)"', (ROOT / "include/bisr/launcher/core.h").read_text(encoding="utf-8"))
        a.version = m.group(1) if m else "unknown"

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
    files["licenses/LEGAL.md"] = ROOT / "docs" / "LEGAL.md"
    files["licenses/CODE_PROVENANCE.md"] = ROOT / "docs" / "CODE_PROVENANCE.md"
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

    # BISR 0.2.6: the compiler (GPL) is downloaded by BISR.exe, never redistributed in the zip
    gpl = [arc for arc in files if arc.startswith("tools/w64devkit/")]
    if gpl:
        sys.exit(f"refusing to package w64devkit ({len(gpl)} files): BISR.exe downloads it on the user's PC")

    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    zpath = out / "BISR-Windows-x64.zip"
    top = "BISR-Windows-x64/"
    texts = generated_texts(a.version)
    sums = []
    for arc, src in sorted(files.items()):
        sums.append(f"{hashlib.sha256(src.read_bytes()).hexdigest()}  {arc}")
    for arc, text in sorted(texts.items()):
        sums.append(f"{hashlib.sha256(text.encode()).hexdigest()}  {arc}")
    texts["SHA256SUMS.txt"] = "\r\n".join(sorted(sums, key=lambda l: l[66:])) + "\r\n"
    # Reproducible zip: fixed order, timestamps and permissions, so the same inputs give the
    # same bytes. The time is SOURCE_DATE_EPOCH if set, else the commit time.
    stamp = zip_time()

    def entry(name):
        zi = zipfile.ZipInfo(top + name, date_time=stamp)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.create_system = 0
        zi.external_attr = 0x20   # FILE_ATTRIBUTE_ARCHIVE
        return zi

    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for arc, text in sorted(texts.items()):
            z.writestr(entry(arc), text.encode(), compresslevel=6)
        for arc, src in sorted(files.items()):
            z.writestr(entry(arc), src.read_bytes(), compresslevel=6)
    h = hashlib.sha256(zpath.read_bytes()).hexdigest()
    (out / "BISR-Windows-x64.zip.sha256").write_text(f"{h}  BISR-Windows-x64.zip\n")
    print(f"{zpath} ({len(files) + 1} files, {zpath.stat().st_size / (1 << 20):.1f} MiB) sha256={h}")


if __name__ == "__main__":
    main()

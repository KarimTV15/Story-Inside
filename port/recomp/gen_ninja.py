"""Erzeugt build/recomp/build.ninja zum Kompilieren des gesamten erzeugten Codes.

Aufruf: python -I recomp/gen_ninja.py <projektwurzel> [-O0|-O1|-O2]
Danach: tools\\ninja.exe -C build\\recomp
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve()
opt = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2].startswith("-O") else "-O1"
# BISR: --work <dir> puts the build next to the generated code in another folder
work = Path(sys.argv[sys.argv.index("--work") + 1]).resolve() if "--work" in sys.argv else root
rc = work / "build" / "recomp"
inc = root / "recomp" / "include"
gcc = root / "tools" / "w64devkit" / "bin" / "gcc.exe"
# BISR 0.2.6: --gcc <path> (BISR.exe downloads the compiler into its data folder)
if "--gcc" in sys.argv:
    gcc = Path(sys.argv[sys.argv.index("--gcc") + 1]).resolve()

def esc(p):
    return str(p).replace("$", "$$").replace(" ", "$ ").replace(":", "$:")

# BISR: quoted, so folders with spaces (C:\Users\First Last\...) work. BISR 0.2.6: $in and
# $out are NOT quoted here - Ninja quotes paths with spaces itself, and quoting twice broke
# them (found by the package smoke test in a folder with a space).
lines = [
    f'cflags = {opt} -w -fno-strict-aliasing -DRC_TRACE "-I{inc}" "-I{rc}"',
    "rule cc",
    f'  command = "{gcc}" $cflags -c $in -o $out',
    "  description = CC $in",
    "",
]
objs = []
for c in sorted(rc.glob("*.c")):
    o = rc / "obj" / (c.stem + ".o")
    objs.append(o)
    lines.append(f"build {esc(o)}: cc {esc(c)}")
lines.append("")
lines.append(f"build all: phony {' '.join(esc(o) for o in objs)}")
lines.append("default all")
(rc / "build.ninja").write_text("\n".join(lines) + "\n")
print(f"{len(objs)} Dateien, Optimierung {opt}")

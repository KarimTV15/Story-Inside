"""Downloads BISR's Windows build tools (pinned in scripts/windows_tools.json), checks every
download against its SHA-256 and unpacks it into <dest>/tools.

Usage: python scripts/fetch_windows_tools.py --dest <folder> [--cache <folder>]

Only the official download locations listed in windows_tools.json are used. A download whose
hash differs is deleted and the script stops; nothing unverified is ever unpacked.
Tools with "bundle": false (w64devkit since 0.2.6) are skipped: BISR.exe downloads them.
A tool of kind 7z needs `7z` (or 7z.exe / 7za) on PATH.
"""
import argparse, hashlib, json, shutil, subprocess, sys, tempfile, urllib.request, zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(tool, cache):
    name = tool["url"].rsplit("/", 1)[1]
    target = cache / f"{tool['sha256'][:16]}-{name}"
    if target.exists() and sha256(target) == tool["sha256"]:
        print(f"  cached   {name}")
        return target
    print(f"  download {tool['url']}")
    tmp = target.with_suffix(target.suffix + ".part")
    with urllib.request.urlopen(tool["url"], timeout=300) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    got = sha256(tmp)
    if got != tool["sha256"]:
        tmp.unlink()
        sys.exit(f"SHA-256 mismatch for {name}:\n  expected {tool['sha256']}\n  got      {got}")
    tmp.replace(target)
    print(f"  verified {name} sha256={got}")
    return target


def map_member(name, tool):
    for skip in tool.get("skip", []):
        if name.startswith(skip):
            return None
    for src, dst in tool.get("extract", {}).items():
        if src.endswith("/") and name.startswith(src):
            return dst + name[len(src):]
        if name == src:
            return dst
    return None


def unpack(tool, archive, dest):
    kind = tool["kind"]
    if kind == "file":
        out = dest / tool["dest"]
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(archive, out)
        return
    if kind == "zip":
        with zipfile.ZipFile(archive) as z:
            for info in z.infolist():
                rel = map_member(info.filename, tool)
                if rel is None or info.is_dir():
                    continue
                out = dest / rel
                out.parent.mkdir(parents=True, exist_ok=True)
                with z.open(info) as src, open(out, "wb") as dst:
                    shutil.copyfileobj(src, dst)
        return
    if kind == "7z":
        seven = shutil.which("7z") or shutil.which("7z.exe") or shutil.which("7za")
        if not seven:
            sys.exit("7-Zip (7z) is needed to unpack " + archive.name)
        with tempfile.TemporaryDirectory() as td:
            subprocess.run([seven, "x", "-y", f"-o{td}", str(archive)], check=True, stdout=subprocess.DEVNULL)
            root = Path(td)
            for f in root.rglob("*"):
                if f.is_file():
                    rel = map_member(f.relative_to(root).as_posix(), tool)
                    if rel is None:
                        continue
                    out = dest / rel
                    out.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(f, out)
        return
    sys.exit(f"unknown kind {kind}")


def write_manifest(dest, tools):
    lines = ["# BISR bundled build tools. Format: <sha256>  <path>. Checked by BISR.exe.", "#"]
    for t in tools:
        lines.append(f"# {t['name']} {t['version']} ({t['license']}) {t['url']} sha256={t['sha256']}")
    files = sorted(p for p in (dest / "tools").rglob("*") if p.is_file() and p.name != "manifest.txt")
    for p in files:
        lines.append(f"{sha256(p)}  {p.relative_to(dest).as_posix()}")
    (dest / "tools" / "manifest.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"  manifest {len(files)} files")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dest", required=True)
    ap.add_argument("--cache", default=None)
    a = ap.parse_args()
    dest = Path(a.dest).resolve()
    cache = Path(a.cache).resolve() if a.cache else dest / ".tool-cache"
    cache.mkdir(parents=True, exist_ok=True)
    spec = json.loads((HERE / "windows_tools.json").read_text(encoding="utf-8"))
    bundled = [t for t in spec["tools"] if t.get("bundle", True)]
    for tool in spec["tools"]:
        if tool not in bundled:   # BISR 0.2.6: downloaded by BISR.exe on the user's PC instead
            print(f"{tool['name']} {tool['version']}: not bundled (BISR.exe downloads it)")
            continue
        print(f"{tool['name']} {tool['version']}")
        unpack(tool, download(tool, cache), dest)
    write_manifest(dest, bundled)


if __name__ == "__main__":
    main()

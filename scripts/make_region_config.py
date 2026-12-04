#!/usr/bin/env python3
"""BISR 0.2.8: builds the recompiler configuration of another release from the European one.

Usage (developer tool, needs the reference checkout; never run during a game build):

    python -I scripts/make_region_config.py \
        --eur port/config/eur/arm9 \
        --ref references/bowsers-inside-story-decomp/config/usa/arm9 \
        --region usa --out port/config/usa/arm9

Why it is not a plain copy of the reference configuration
---------------------------------------------------------
`port/config/eur` (from bis-recomp, symbol names from mlbis-decomp) is the configuration the
owner's real EU build ran with. The reference configuration (the USA decompilation project,
CC0-1.0, checked byte for byte against the USA ROM by that project's CI) describes the USA code.
Both releases share almost all of their code: 117 of 143 modules have the same code hash, and in
22 of the other 26 only data differs. The runtime and `recomp/hle.txt` refer to functions by the
European names (`OS_IrqHandler`, `PXI_InitFifo`, ...), which the reference does not use, and the
two analyses split a few functions differently even where the bytes are identical.

So, per module:

* code hash equal (same bytes): the European symbols and section list are kept unchanged.
  Relocations too, except where the reference names a different target module list (a target in
  a module that changed between the releases);
* code hash different: a symbol is taken from the European configuration when the reference has
  a symbol of the same kind (and, for functions, the same size) at the same address; otherwise
  the reference's symbol is used, and European symbols at addresses the reference does not have
  are dropped. Relocations come from the reference (they name its symbols). The section list comes from the reference if it differs.
* config.yaml: the European file with the reference's module hashes and the region's paths.

The result is checked by port/recomp/test/test_region_config.py.
"""
import argparse
import re
import shutil
from pathlib import Path

SYM_RE = re.compile(r"^(\S+) kind:(\w+)(?:\((.*)\))? addr:0x([0-9a-fA-F]+)")
REL_RE = re.compile(r"^from:0x([0-9a-fA-F]+) kind:(\w+) to:0x([0-9a-fA-F]+)(?: add:(-?0x[0-9a-fA-F]+))? module:(\S+)")
MOD_RE = re.compile(r'name: (\w+)\n(\s+)object: [^\n]+\n\s+hash: "?(\w+)"?\n\s+delinks: (\S+)\n\s+symbols: (\S+)\n\s+relocations: (\S+)')
SEC_RE = re.compile(r"^\s+\.\w+\s+start:0x")


def modules(cfg_dir):
    """name -> {hash, delinks, symbols, relocations} (paths relative to cfg_dir)"""
    text = (cfg_dir / "config.yaml").read_text()
    return {m.group(1): {"hash": m.group(3), "delinks": m.group(4), "symbols": m.group(5), "relocations": m.group(6)}
            for m in MOD_RE.finditer(text)}


def parse_symbols(path):
    out = []
    for line in path.read_text().splitlines():
        m = SYM_RE.match(line)
        if m:
            name, kind, args, addr = m.groups()
            size = re.search(r"size=(0x[0-9a-fA-F]+)", args or "")
            out.append({"addr": int(addr, 16), "name": name, "kind": kind,
                        "size": int(size.group(1), 16) if size else None, "line": line})
    return out


def parse_relocs(path):
    out = {}
    for line in path.read_text().splitlines():
        m = REL_RE.match(line.strip())
        if m:
            frm, kind, to, add, mod = m.groups()
            target = int(to, 16) + (int(add, 16) if add else 0)
            out[int(frm, 16)] = {"kind": kind, "target": target, "module": mod, "line": line}
    return out


def section_header(path):
    """the module's own section list (first block), without per-source-file entries"""
    lines = []
    for line in path.read_text().splitlines():
        if SEC_RE.match(line):
            lines.append(line)
        elif lines:
            break
    return lines


def merge_symbols(eur, ref):
    by_addr = {}
    for s in eur:
        by_addr.setdefault(s["addr"], []).append(s)
    out = []
    for r in ref:
        pick = r
        for e in by_addr.get(r["addr"], []):
            if e["kind"] == r["kind"] and (r["kind"] != "function" or e["size"] == r["size"]):
                pick = e
                break
        out.append(pick)
    return out


def merge_relocs(eur, ref, same_code, symbol_addrs):
    out = []
    for frm in sorted(set(eur) | set(ref)):
        e, r = eur.get(frm), ref.get(frm)
        if e and r and e["kind"] == r["kind"] and e["target"] == r["target"]:
            e_to = int(re.search(r"to:0x([0-9a-fA-F]+)", e["line"]).group(1), 16)
            if not same_code or e_to not in symbol_addrs:
                # same meaning; the reference's wording names a symbol that exists in its symbol
                # list (e.g. "to:A add:8" where the European list had a symbol at A+8)
                out.append(r["line"])
            elif e["module"] == r["module"]:
                out.append(e["line"])
            else:   # same instruction and target; the target's module set changed between releases
                out.append(re.sub(r"module:\S+", "module:" + r["module"], e["line"]))
        elif r and not same_code:
            out.append(r["line"])
        elif e and same_code:
            out.append(e["line"])
        elif r:
            raise SystemExit(f"relocation at 0x{frm:08x} differs in a module whose code is unchanged")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--eur", required=True, type=Path)
    ap.add_argument("--ref", required=True, type=Path)
    ap.add_argument("--region", required=True)
    ap.add_argument("--out", required=True, type=Path)
    a = ap.parse_args()

    em, rm = modules(a.eur), modules(a.ref)
    if set(em) != set(rm):
        raise SystemExit(f"module lists differ: {sorted(set(em) ^ set(rm))}")
    if a.out.exists():
        shutil.rmtree(a.out)
    changed = []
    symbol_addrs = set()   # every symbol address of the new configuration (relocations must name one)
    for name, e in em.items():
        r = rm[name]
        same_code = e["hash"] == r["hash"]
        if not same_code:
            changed.append(name)
        for key in ("delinks", "symbols", "relocations"):
            if e[key] != r[key]:
                raise SystemExit(f"{name}: file layout differs ({e[key]} / {r[key]})")
        dst = a.out / e["symbols"]
        dst.parent.mkdir(parents=True, exist_ok=True)
        # symbols
        if same_code:
            shutil.copyfile(a.eur / e["symbols"], dst)
        else:
            merged = merge_symbols(parse_symbols(a.eur / e["symbols"]), parse_symbols(a.ref / r["symbols"]))
            dst.write_text("".join(s["line"] + "\n" for s in merged))
        symbol_addrs.update(s["addr"] for s in parse_symbols(dst))
    for name, e in em.items():   # second pass: relocations, now that all symbols are known
        r = rm[name]
        same_code = e["hash"] == r["hash"]
        rel = merge_relocs(parse_relocs(a.eur / e["relocations"]), parse_relocs(a.ref / r["relocations"]), same_code,
                           symbol_addrs)
        (a.out / e["relocations"]).write_text("".join(line + "\n" for line in rel))
        # sections
        eh, rh = section_header(a.eur / e["delinks"]), section_header(a.ref / r["delinks"])
        if same_code or eh == rh:
            shutil.copyfile(a.eur / e["delinks"], a.out / e["delinks"])
        else:
            (a.out / e["delinks"]).write_text("".join(line + "\n" for line in rh) + "\n")
    # config.yaml: European file, the release's hashes and paths
    text = (a.eur / "config.yaml").read_text().replace("/eur/", f"/{a.region}/").replace("/eur\n", f"/{a.region}\n")

    def fix_hash(m):
        return m.group(0).replace(m.group(3), rm[m.group(1)]["hash"])
    text = MOD_RE.sub(fix_hash, text)
    (a.out / "config.yaml").write_text(text)
    print(f"{a.region}: {len(em)} modules, {len(changed)} with different code: {', '.join(changed)}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""BISR 0.2.8: writes BISR's original branding (assets/branding/*.svg and the launcher's
vector header src/launcher/brand_geometry.h).

Everything is drawn from the small monoline alphabet below (strokes with round ends, defined
on a 100-unit cap height). No font file is used or embedded, so there is no font licence to
follow, and the result is identical on every machine. No game artwork, logo or character is
used or imitated: the mark is a letter "B" whose two bowls are red and green, on navy.

    python3 scripts/branding/make_branding.py          # SVGs + header
    node scripts/branding/render_png.mjs               # PNG exports (Chromium via Playwright)
    python3 scripts/branding/make_branding.py --ico    # src/launcher/bisr.ico from the PNG renders
    python3 scripts/branding/make_branding.py --check  # are the committed files up to date?

tests/test_branding.py checks the results (sizes, colours, no text/fonts/external links).
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets" / "branding"

# palette (README-BRANDING.md)
RED = "#D9383A"
GREEN = "#2E9E57"
GOLD = "#E8B23A"
CREAM = "#F7EEDC"
NAVY = "#172238"
NAVY_2 = "#1F2D48"      # pattern / raised surfaces on navy
CHARCOAL = "#232833"

# Monoline glyphs: (advance width, [path, ...]) on a 0..100 cap height, y down. Only M, L, H,
# V, C, Z are used (the launcher draws the same data with GDI+).
GLYPHS = {
    "A": (60, ["M0,100 L30,0 L60,100", "M12,62 H48"]),
    "B": (58, ["M0,0 V100", "M0,0 H30 C46,0 54,11 54,25 C54,40 46,50 30,50 H0",
               "M0,50 H34 C52,50 58,61 58,75 C58,89 52,100 34,100 H0"]),
    "C": (58, ["M58,18 C50,5 41,0 32,0 C12,0 0,22 0,50 C0,78 12,100 32,100 C41,100 50,95 58,82"]),
    "D": (60, ["M0,0 V100 H24 C48,100 60,80 60,50 C60,20 48,0 24,0 Z"]),
    "E": (52, ["M52,0 H0 V100 H52", "M0,50 H42"]),
    "F": (52, ["M52,0 H0 V100", "M0,50 H42"]),
    "I": (0, ["M0,0 V100"]),
    "J": (48, ["M48,0 V68 C48,88 38,100 24,100 C12,100 3,93 0,82"]),
    "L": (50, ["M0,0 V100 H50"]),
    "M": (72, ["M0,100 V0 L36,58 L72,0 V100"]),
    "N": (60, ["M0,100 V0 L60,100 V0"]),
    "O": (62, ["M31,0 C11,0 0,22 0,50 C0,78 11,100 31,100 C51,100 62,78 62,50 C62,22 51,0 31,0 Z"]),
    "P": (56, ["M0,100 V0 H32 C49,0 56,12 56,27 C56,42 49,54 32,54 H0"]),
    "R": (58, ["M0,100 V0 H32 C49,0 56,12 56,27 C56,42 49,54 32,54 H0", "M30,54 L58,100"]),
    "S": (58, ["M56,15 C49,5 40,0 29,0 C13,0 3,10 3,25 C3,42 18,46 30,49 C45,53 58,58 58,75 "
               "C58,90 46,100 29,100 C17,100 7,95 0,85"]),
    "T": (60, ["M0,0 H60", "M30,0 V100"]),
    "U": (60, ["M0,0 V64 C0,88 12,100 30,100 C48,100 60,88 60,64 V0"]),
    "-": (30, ["M0,56 H30"]),
    ".": (0, ["M0,100 L0,100"]),
    " ": (30, []),
}


def text_group(text, x, y, cap, weight, tracking, color, extra=""):
    """<g> drawing `text` with its top-left at (x, y); returns (svg, width in px)."""
    s = cap / 100.0
    sw = weight / s            # stroke width in glyph units
    pen = 0.0
    parts = []
    for i, ch in enumerate(text):
        adv, paths = GLYPHS[ch]
        for d in paths:
            parts.append(f'<path transform="translate({pen:g} 0)" d="{d}"/>')
        pen += adv
        if i < len(text) - 1:
            pen += sw + tracking / s     # stroke width plus tracking between glyphs
    width = pen * s + weight
    svg = (f'<g transform="translate({x + weight / 2:g} {y + weight / 2:g}) scale({s:g})" fill="none" '
           f'stroke="{color}" stroke-width="{sw:g}" stroke-linecap="round" stroke-linejoin="round"{extra}>'
           + "".join(parts) + "</g>")
    return svg, width


def monogram(x, y, size, stem=CREAM, top=RED, bottom=GREEN, weight_ratio=0.19):
    """The BISR mark: a B whose upper bowl is red and lower bowl green. (x, y) top-left of a
    size x size box; the letter is centred in it."""
    cap = size * 0.62
    w = cap * weight_ratio
    s = cap / 100.0
    sw = w / s
    gw = GLYPHS["B"][0] * s + w
    ox = x + (size - gw) / 2 + w / 2
    oy = y + (size - cap - w) / 2 + w / 2
    _, (stem_d, top_d, bot_d) = GLYPHS["B"]
    g = (f'<g transform="translate({ox:g} {oy:g}) scale({s:g})" fill="none" stroke-width="{sw:g}" '
         f'stroke-linecap="round" stroke-linejoin="round">'
         f'<path stroke="{bottom}" d="{bot_d}"/><path stroke="{top}" d="{top_d}"/>'
         f'<path stroke="{stem}" stroke-linecap="square" d="{stem_d}"/></g>')
    return g


def svg_doc(w, h, body, title):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f"<title>{title}</title>" + body + "</svg>\n")


def icon(size=1024, small=False):
    """Rounded navy square with the mark. `small`: no inner ring and a heavier letter, for
    16-48 px."""
    r = size * 0.22
    body = f'<rect x="0" y="0" width="{size}" height="{size}" rx="{r:g}" fill="{NAVY}"/>'
    if not small:
        inset = size * 0.055
        body += (f'<rect x="{inset:g}" y="{inset:g}" width="{size - 2 * inset:g}" height="{size - 2 * inset:g}" '
                 f'rx="{r - inset:g}" fill="none" stroke="{GOLD}" stroke-width="{size * 0.018:g}"/>')
    body += monogram(0, 0, size, weight_ratio=0.25 if small else 0.19)
    return svg_doc(size, size, body, "BISR icon")


WORD = "BISR"


def wordmark(ink, plate=None):
    """Mark + BISR letters + a tricolour rule. ink: letter colour; plate: background or None."""
    h = 220
    mark = 180
    pad = 20
    body = ""
    letters, lw = text_group(WORD, pad + mark + 36, (h - 120) / 2 - 6, 120, 26, 22, ink)
    w = round(pad + mark + 36 + lw + pad + 6)
    if plate:
        body += f'<rect width="{w}" height="{h}" rx="28" fill="{plate}"/>'
    body += (f'<rect x="{pad}" y="{pad}" width="{mark}" height="{mark}" rx="{mark * 0.22:g}" fill="{NAVY}"/>'
             + monogram(pad, pad, mark))
    body += letters
    x0 = pad + mark + 36
    y_rule = (h - 120) / 2 - 6 + 120 + 26 + 14
    seg = lw / 3
    for i, c in enumerate((RED, GREEN, GOLD)):
        body += f'<rect x="{x0 + i * seg:g}" y="{y_rule:g}" width="{seg - 6:g}" height="8" rx="4" fill="{c}"/>'
    return svg_doc(w, h, body, "BISR wordmark")


def avatar(size=1024):
    """Square navy avatar; everything important inside the central circle (Discord crops it)."""
    c = size / 2
    body = f'<rect width="{size}" height="{size}" fill="{NAVY}"/>'
    body += f'<circle cx="{c:g}" cy="{c:g}" r="{size * 0.43:g}" fill="none" stroke="{GOLD}" stroke-width="{size * 0.022:g}"/>'
    body += f'<circle cx="{c:g}" cy="{c:g}" r="{size * 0.38:g}" fill="{NAVY_2}"/>'
    body += monogram(size * 0.24, size * 0.13, size * 0.52, weight_ratio=0.21)
    t, tw = text_group(WORD, 0, 0, size * 0.085, size * 0.02, size * 0.025, CREAM)
    body += f'<g transform="translate({c - tw / 2:g} {size * 0.66:g})">{t}</g>'
    return svg_doc(size, size, body, "BISR avatar")


def banner(w=1600, h=600):
    body = f'<rect width="{w}" height="{h}" fill="{NAVY}"/>'
    # diagonal bands, flat colour (no gradients)
    for i in range(-2, 14):
        x = i * 150
        body += f'<path d="M{x},{h} L{x + 220},0 L{x + 280},0 L{x + 60},{h} Z" fill="{NAVY_2}" opacity="0.55"/>'
    body += f'<rect x="96" y="120" width="360" height="360" rx="{360 * 0.22:g}" fill="{NAVY}"/>'
    body += (f'<rect x="114" y="138" width="324" height="324" rx="{360 * 0.22 - 18:g}" fill="none" '
             f'stroke="{GOLD}" stroke-width="7"/>')
    body += monogram(96, 120, 360)
    t, tw = text_group(WORD, 540, 128, 190, 40, 34, CREAM)
    body += t
    sub, sw = text_group("UNOFFICIAL PC RECOMPILATION PROJECT", 543, 388, 25, 5.5, 7, GOLD)
    body += sub
    foot, fw = text_group("FAN-MADE . NOT AN OFFICIAL PRODUCT", 543, 440, 18, 4, 7, CREAM, ' opacity="0.75"')
    body += foot
    assert max(540 + tw, 543 + sw, 543 + fw) < w - 60, "banner text too wide"
    for i, c in enumerate((RED, GREEN, GOLD)):
        body += f'<rect x="{i * w / 3:g}" y="{h - 14}" width="{w / 3:g}" height="14" fill="{c}"/>'
    return svg_doc(w, h, body, "BISR banner")


def flt(v):
    """C++ float literal (30 -> 30.0f)"""
    s = f"{v:g}"
    return (s if "." in s else s + ".0") + "f"


def header():
    """src/launcher/brand_geometry.h: the glyph strokes as absolute point lists for GDI+."""
    out = ["// Generated by scripts/branding/make_branding.py - do not edit.",
           "// BISR's monoline alphabet (100-unit cap height) for drawing the logo with GDI+.",
           "#pragma once", "", "namespace bisr::brand {", "",
           "// op: 'M' move, 'L' line, 'C' cubic (3 points), 'Z' close",
           "struct Seg { char op; float x[3], y[3]; };",
           "struct Glyph { char ch; float advance; const Seg* segs; int count; };", ""]
    names = []
    for ch, (adv, paths) in GLYPHS.items():
        segs = []
        for d in paths:
            toks = re.findall(r"[MLHVCZ]|-?[\d.]+", d)
            i, cx, cy = 0, 0.0, 0.0
            while i < len(toks):
                op = toks[i]
                i += 1
                if op in "ML":
                    cx, cy = float(toks[i]), float(toks[i + 1])
                    i += 2
                    segs.append((op, [cx], [cy]))
                elif op == "H":
                    cx = float(toks[i]); i += 1
                    segs.append(("L", [cx], [cy]))
                elif op == "V":
                    cy = float(toks[i]); i += 1
                    segs.append(("L", [cx], [cy]))
                elif op == "C":
                    p = [float(v) for v in toks[i:i + 6]]
                    i += 6
                    segs.append(("C", p[0::2], p[1::2]))
                    cx, cy = p[4], p[5]
                elif op == "Z":
                    segs.append(("Z", [], []))
                else:   # a number continuing the previous command is not used by the glyphs
                    raise SystemExit(f"glyph {ch!r}: unexpected token {op}")
        name = {" ": "space", "-": "dash", ".": "dot"}.get(ch, ch)
        names.append((ch, adv, name, len(segs)))
        if segs:
            out.append(f"inline constexpr Seg kGlyph_{name}[] = {{")
            for op, xs, ys in segs:
                xs = (xs + [0, 0, 0])[:3]
                ys = (ys + [0, 0, 0])[:3]
                out.append(f"    {{'{op}', {{{', '.join(flt(v) for v in xs)}}}, "
                           f"{{{', '.join(flt(v) for v in ys)}}}}},")
            out.append("};")
    out.append("")
    out.append("inline constexpr Glyph kGlyphs[] = {")
    for ch, adv, name, n in names:
        segs = f"kGlyph_{name}" if n else "nullptr"
        c = "\\'" if ch == "'" else ch
        out.append(f"    {{'{c}', {adv}.0f, {segs}, {n}}},")
    out.append("};")
    out.append("")
    for k, v in (("Red", RED), ("Green", GREEN), ("Gold", GOLD), ("Cream", CREAM), ("Navy", NAVY),
                 ("Navy2", NAVY_2), ("Charcoal", CHARCOAL)):
        out.append(f"inline constexpr unsigned k{k} = 0x{v[1:]}u;   // RGB")
    out.append("")
    out.append("} // namespace bisr::brand")
    return "\n".join(out) + "\n"


def make_ico():
    from PIL import Image
    renders = OUT / "png"
    imgs = []
    for s in (16, 24, 32, 48, 64, 128, 256):
        src = renders / (f"bisr-icon-small-{s}.png" if s <= 48 else f"bisr-icon-{s}.png")
        imgs.append(Image.open(src).convert("RGBA"))
    big = imgs[-1]
    big.save(ROOT / "src" / "launcher" / "bisr.ico", sizes=[i.size for i in imgs], append_images=imgs[:-1])
    print("wrote src/launcher/bisr.ico")


def main():
    if "--ico" in sys.argv:
        make_ico()
        return
    OUT.mkdir(parents=True, exist_ok=True)
    files = {
        "bisr-icon.svg": icon(),
        "bisr-icon-small.svg": icon(small=True),
        "bisr-wordmark.svg": wordmark(CREAM, plate=NAVY),
        "bisr-wordmark-light.svg": wordmark(NAVY),    # for light backgrounds
        "bisr-wordmark-dark.svg": wordmark(CREAM),    # for dark backgrounds
        "bisr-discord-avatar.svg": avatar(),
        "bisr-github-banner.svg": banner(),
    }
    files = {OUT / k: v for k, v in files.items()}
    files[ROOT / "src" / "launcher" / "brand_geometry.h"] = header()
    if "--check" in sys.argv:   # used by tests/test_branding.py: committed files are up to date
        stale = [str(p.relative_to(ROOT)) for p, text in files.items()
                 if not p.exists() or p.read_text() != text]
        if stale:
            raise SystemExit("out of date (run scripts/branding/make_branding.py): " + ", ".join(stale))
        print("branding files up to date")
        return
    for path, text in files.items():
        path.write_text(text, newline="\n")
    print("wrote", ", ".join(p.name for p in files))


if __name__ == "__main__":
    main()

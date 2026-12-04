"""BISR 0.2.8: checks the branding assets (assets/branding, src/launcher/bisr.ico).

Standard library only (CI has no Pillow): PNG files are decoded with zlib here.
* required files exist; PNG sizes as published (avatar 1024x1024, banner 1600x600, ...)
* SVGs are self-contained vectors: no text elements, fonts, embedded or linked images,
  external references or gradients; only the documented palette
* the avatar survives a circular crop (everything outside the inscribed circle is background)
* the icon has every Windows size from 16 to 256 px
* the committed SVGs and src/launcher/brand_geometry.h match the generator
"""
import re
import struct
import subprocess
import sys
import unittest
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
B = ROOT / "assets" / "branding"
sys.path.insert(0, str(ROOT / "scripts" / "branding"))
import make_branding  # noqa: E402

PALETTE = {c.upper() for c in (make_branding.RED, make_branding.GREEN, make_branding.GOLD, make_branding.CREAM,
                               make_branding.NAVY, make_branding.NAVY_2, make_branding.CHARCOAL)}
SVGS = ["bisr-wordmark.svg", "bisr-wordmark-light.svg", "bisr-wordmark-dark.svg", "bisr-discord-avatar.svg",
        "bisr-github-banner.svg", "bisr-icon.svg", "bisr-icon-small.svg"]
PNGS = {"bisr-discord-avatar.png": (1024, 1024), "bisr-github-banner.png": (1600, 600),
        "bisr-icon.png": (1024, 1024), "png/bisr-icon-256.png": (256, 256), "png/bisr-icon-128.png": (128, 128),
        "png/bisr-icon-64.png": (64, 64), "png/bisr-icon-small-48.png": (48, 48),
        "png/bisr-icon-small-32.png": (32, 32), "png/bisr-icon-small-24.png": (24, 24),
        "png/bisr-icon-small-16.png": (16, 16)}


def read_png(path):
    """(width, height, rows of RGBA tuples) for 8-bit RGBA/RGB PNGs."""
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    pos, idat, w = 8, b"", None
    while pos < len(data):
        n, typ = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if typ == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
            assert depth == 8 and ctype in (2, 6), (path, depth, ctype)
            bpp = 4 if ctype == 6 else 3
        elif typ == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append([tuple(line[x:x + bpp]) + ((255,) if bpp == 3 else ()) for x in range(0, stride, bpp)])
        prev = line
    return w, h, rows


def luminance(hex_color):
    v = [int(hex_color[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    v = [c / 12.92 if c <= 0.03928 else ((c + 0.055) / 1.055) ** 2.4 for c in v]
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]


def contrast(a, b):
    la, lb = sorted((luminance(a), luminance(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


class BrandingTest(unittest.TestCase):
    def test_files_present(self):
        for f in SVGS + list(PNGS) + ["README-BRANDING.md"]:
            self.assertTrue((B / f).is_file(), f)
        for f in ("bisr-wordmark.png", "bisr-wordmark-light.png", "bisr-wordmark-dark.png"):
            self.assertTrue((B / f).is_file(), f)

    def test_svgs_are_self_contained_vectors(self):
        for name in SVGS:
            text = (B / name).read_text()
            root = ET.fromstring(text)
            self.assertTrue(root.tag.endswith("svg"), name)
            self.assertRegex(root.get("viewBox", ""), r"^0 0 \d+ \d+$", name)
            tags = {el.tag.split("}")[-1] for el in root.iter()}
            self.assertFalse(tags & {"text", "image", "use", "foreignObject", "style", "script", "font",
                                     "linearGradient", "radialGradient", "pattern"}, name)
            self.assertNotRegex(text, r"href|url\(|font-family|@import|base64", name)
            colours = {c.upper() for c in re.findall(r"#[0-9A-Fa-f]{6}\b", text)}
            self.assertTrue(colours <= PALETTE, f"{name}: {colours - PALETTE}")

    def test_png_sizes(self):
        for name, size in PNGS.items():
            w, h = struct.unpack(">II", (B / name).read_bytes()[16:24])
            self.assertEqual((w, h), size, name)
        # wordmarks: 440 px high, as wide as the SVG's aspect ratio says
        for name in ("bisr-wordmark", "bisr-wordmark-light", "bisr-wordmark-dark"):
            vw, vh = map(float, ET.fromstring((B / f"{name}.svg").read_text()).get("viewBox").split()[2:])
            w, h = struct.unpack(">II", (B / f"{name}.png").read_bytes()[16:24])
            self.assertEqual(h, 440, name)
            self.assertAlmostEqual(w, h * vw / vh, delta=1, msg=name)

    def test_avatar_circular_crop(self):
        """Discord shows the avatar as a circle: outside it there must be only background."""
        w, h, rows = read_png(B / "bisr-discord-avatar.png")
        navy = tuple(int(make_branding.NAVY[i:i + 2], 16) for i in (1, 3, 5))
        c, r = w / 2, w / 2
        for y in range(0, h, 4):
            for x in range(0, w, 4):
                if (x + 0.5 - c) ** 2 + (y + 0.5 - c) ** 2 > r * r:
                    self.assertEqual(rows[y][x][:3], navy, (x, y))
        # and the content stays well inside the circle (safe margin of 5 %)
        for y in range(0, h, 4):
            for x in range(0, w, 4):
                if (x + 0.5 - c) ** 2 + (y + 0.5 - c) ** 2 > (0.45 * w) ** 2:
                    self.assertEqual(rows[y][x][:3], navy, (x, y))

    def test_icon_has_every_size(self):
        data = (ROOT / "src" / "launcher" / "bisr.ico").read_bytes()
        reserved, typ, count = struct.unpack("<HHH", data[:6])
        self.assertEqual((reserved, typ), (0, 1))
        sizes = {(data[6 + 16 * i] or 256) for i in range(count)}
        self.assertEqual(sizes, {16, 24, 32, 48, 64, 128, 256})

    def test_icon_corners_transparent_and_centre_opaque(self):
        for name in ("png/bisr-icon-small-16.png", "png/bisr-icon-256.png"):
            w, h, rows = read_png(B / name)
            self.assertLess(rows[0][0][3], 16, name)   # rounded corner (antialiased edge)
            self.assertEqual(rows[h // 2][w // 2][3], 255, name)

    def test_colour_contrast(self):
        # text colours on the navy background: WCAG AA (4.5) at least, cream AAA (7)
        self.assertGreaterEqual(contrast(make_branding.CREAM, make_branding.NAVY), 7)
        self.assertGreaterEqual(contrast(make_branding.GOLD, make_branding.NAVY), 4.5)
        self.assertGreaterEqual(contrast(make_branding.NAVY, make_branding.CREAM), 7)

    def test_generated_files_up_to_date(self):
        r = subprocess.run([sys.executable, "-I", str(ROOT / "scripts" / "branding" / "make_branding.py"), "--check"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)

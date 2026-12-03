"""Draws BISR's application icon (original artwork, no game assets) into src/launcher/bisr.ico.

A red rounded square with a white "B" and a small green "R" tile, drawn with Pillow and the
DejaVu Sans Bold font. Run: python3 scripts/make_icon.py
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"


def draw(size):
    s = 1024
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for y in range(s):   # vertical gradient, clipped to a rounded square below
        t = y / s
        d.line([(0, y), (s, y)], fill=(int(226 - 70 * t), int(52 - 22 * t), int(60 - 20 * t), 255))
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).rounded_rectangle([40, 40, s - 40, s - 40], radius=200, fill=255)
    img.putalpha(mask)
    d = ImageDraw.Draw(img)
    f = ImageFont.truetype(FONT, 700)
    d.text((s // 2 - 30, s // 2 + 10), "B", font=f, fill=(255, 255, 255, 255), anchor="mm")
    d.rounded_rectangle([620, 610, 930, 920], radius=70, fill=(40, 170, 90, 255), outline=(255, 255, 255, 255), width=30)
    d.text((775, 770), "R", font=ImageFont.truetype(FONT, 230), fill=(255, 255, 255, 255), anchor="mm")
    return img.resize((size, size), Image.LANCZOS)


big = draw(256)
out = ROOT / "src" / "launcher" / "bisr.ico"
big.save(out, sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
big.save(ROOT / "docs" / "bisr-icon.png")
print(out)

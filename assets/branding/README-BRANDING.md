# BISR branding

Original artwork made for BISR (0.2.8). It contains **no** Nintendo logo, no Mario or
Luigi artwork, no sprite, texture, background or font from any game, and does not imitate
the official logo of *Mario & Luigi: Bowser's Inside Story*. BISR is a fan project: the
artwork must never be used in a way that suggests it is an official or endorsed product.

## The mark

A letter **B** whose upper bowl is red and lower bowl green, with a cream stem, on a navy
rounded square with a thin gold ring. Red and green are a nod to the two brothers without
showing them; the letter shape is drawn from straight lines and curves defined in
`scripts/branding/make_branding.py`, not taken from a font.

## Files

| File | Size | Use |
|---|---|---|
| `bisr-wordmark.svg` / `.png` | vector / 440 px high | Primary logo: mark + BISR + tricolour rule on a navy plate; works on any background |
| `bisr-wordmark-light.svg` / `.png` | vector / 440 px high | For **light** backgrounds (navy letters, transparent) |
| `bisr-wordmark-dark.svg` / `.png` | vector / 440 px high | For **dark** backgrounds (cream letters, transparent) |
| `bisr-icon.svg`, `bisr-icon.png` | vector / 1024×1024 | App icon, 64 px and larger |
| `bisr-icon-small.svg` | vector | App icon for 16–48 px (no ring, heavier letter) |
| `png/bisr-icon-*.png` | 16–256 px | Renders for `src/launcher/bisr.ico` |
| `bisr-discord-avatar.svg` / `.png` | vector / 1024×1024 | Server/profile avatar; everything important is inside a circle of 90 % diameter, so Discord's circular crop cuts nothing (tested) |
| `bisr-github-banner.svg` / `.png` | vector / 1600×600 | README header and social preview |

The Windows program's icon (`src/launcher/bisr.ico`, sizes 16–256) and the logo drawn in
the launcher (`src/launcher/brand_geometry.h`, the same strokes drawn with GDI+) come from
the same source.

## Colours

| Name | Hex | Use |
|---|---|---|
| Red | `#D9383A` | Upper bowl, accents, "danger" states |
| Green | `#2E9E57` | Lower bowl, accents, "ready" states |
| Gold | `#E8B23A` | Ring, rules, highlights, secondary text on navy |
| Cream | `#F7EEDC` | Letters and text on navy |
| Navy | `#172238` | Background |
| Navy 2 | `#1F2D48` | Raised surfaces and patterns on navy |
| Charcoal | `#232833` | Alternative dark surface |

Contrast on navy: cream ≈ 14:1, gold ≈ 8:1 (both above WCAG AA; checked by
`tests/test_branding.py`). No gradients are used.

## Lettering and fonts

All lettering (BISR, the banner's tagline) is drawn with BISR's own monoline alphabet:
round-ended strokes on a 100-unit cap height, defined in `make_branding.py`. **No font is
used, embedded or required**, so no font licence applies and every renderer shows the same
shapes. The alphabet only has the letters the artwork needs (A–F, I, J, L–P, R–U, `-`, `.`).

## Making and checking the files

```bash
python3 scripts/branding/make_branding.py
```

```bash
node scripts/branding/render_png.mjs
```

```bash
python3 scripts/branding/make_branding.py --ico
```

`node scripts/branding/render_png.mjs --preview` also writes 256/128/64 px previews of the
avatar, banner and wordmark into `png/` (git-ignored) for checking small sizes. The PNGs are
renders of the SVGs by Chromium (Playwright); nothing is painted by hand.

`tests/test_branding.py` (CTest `bisr_branding`) checks sizes, that the SVGs contain no text
elements, fonts, images, links or gradients and only the palette above, the avatar's circular
crop, the icon sizes, and that the committed files match the generator.

## Rules for using the artwork

* Do not combine it with Nintendo logos, characters, screenshots of the game's artwork or
  the official game logo.
* Do not change the colours of the mark or redraw the letters with a font.
* Keep "unofficial" / "fan-made" wording near the logo where people might otherwise assume
  an official product.

## Licence

The artwork and the scripts are part of BISR and licensed under GPL-3.0-only, like the rest
of BISR's own work (see [`docs/CODE_PROVENANCE.md`](../../docs/CODE_PROVENANCE.md)).

// BISR 0.2.8: exports assets/branding/*.svg to PNG with Chromium (Playwright).
// Usage: node scripts/branding/render_png.mjs            (writes the committed PNGs)
//        node scripts/branding/render_png.mjs --preview  (also previews at 256/128/64 px into png/)
// The PNGs are pure renders of the SVGs: nothing is drawn here.
import { createRequire } from 'node:module';
import { readFileSync, mkdirSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const { chromium } = require('playwright');
const here = dirname(fileURLToPath(import.meta.url));
const dir = join(here, '..', '..', 'assets', 'branding');
const pngDir = join(dir, 'png');
mkdirSync(pngDir, { recursive: true });

// [svg, png, width, height]
const jobs = [
  ['bisr-discord-avatar.svg', 'bisr-discord-avatar.png', 1024, 1024],
  ['bisr-github-banner.svg', 'bisr-github-banner.png', 1600, 600],
  ['bisr-icon.svg', 'bisr-icon.png', 1024, 1024],
  ['bisr-wordmark.svg', 'bisr-wordmark.png', null, 440],
  ['bisr-wordmark-light.svg', 'bisr-wordmark-light.png', null, 440],
  ['bisr-wordmark-dark.svg', 'bisr-wordmark-dark.png', null, 440],
];
for (const s of [64, 128, 256]) jobs.push(['bisr-icon.svg', `png/bisr-icon-${s}.png`, s, s]);
for (const s of [16, 24, 32, 48]) jobs.push(['bisr-icon-small.svg', `png/bisr-icon-small-${s}.png`, s, s]);
if (process.argv.includes('--preview')) {
  for (const s of [256, 128, 64]) {
    jobs.push(['bisr-discord-avatar.svg', `png/preview-avatar-${s}.png`, s, s]);
    jobs.push(['bisr-github-banner.svg', `png/preview-banner-${s}.png`, Math.round(s * 8 / 3), s]);
    jobs.push(['bisr-wordmark.svg', `png/preview-wordmark-${s}.png`, null, s]);
  }
}

const browser = await chromium.launch();
const page = await browser.newPage({ deviceScaleFactor: 1 });
for (const [svg, png, w0, h] of jobs) {
  const text = readFileSync(join(dir, svg), 'utf8');
  const m = text.match(/viewBox="0 0 ([\d.]+) ([\d.]+)"/);
  const w = w0 ?? Math.round(h * Number(m[1]) / Number(m[2]));
  await page.setViewportSize({ width: w, height: h });
  const url = 'data:image/svg+xml;base64,' + Buffer.from(text).toString('base64');
  await page.setContent(`<html><body style="margin:0;background:transparent">` +
    `<img src="${url}" style="display:block;width:${w}px;height:${h}px"></body></html>`);
  await page.waitForFunction(() => document.images[0].complete);
  await page.screenshot({ path: join(dir, png), omitBackground: true, clip: { x: 0, y: 0, width: w, height: h } });
  console.log(`${png} ${w}x${h}`);
}
await browser.close();

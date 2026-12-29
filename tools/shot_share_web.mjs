/* Capture presentation screenshots of the wireless-share page.
 *
 *   node tools/shot_share_web.mjs [outDir] [lang]
 *
 * Uses the same mock camera and fixtures as tests/web/ui.test.mjs, so what you see
 * is the page the plugin really serves for that -DZVP_LANG_* build. */
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createRequire } from 'node:module';
import { startMock } from '../tests/web/mock_camera.mjs';

const { chromium, devices } = createRequire(import.meta.url)('playwright');
const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const OUT = path.resolve(process.argv[2] || path.join(ROOT, 'build-shots'));
const LANG = process.argv[3] || 'vi';
const CC = process.env.CC || 'gcc';

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'zvp-shot-'));
fs.mkdirSync(OUT, { recursive: true });

execFileSync('python3', [path.join(ROOT, 'tests/web/make_fixtures.py'), path.join(tmp, 'fx')], { stdio: 'inherit' });
const bin = path.join(tmp, 'dump');
execFileSync(CC, ['-std=c11', '-I', path.join(ROOT, 'include'),
  ...(LANG === 'zh' ? [] : ['-DZVP_LANG_' + LANG.toUpperCase() + '=1']),
  path.join(ROOT, 'tests/web/dump_share_page.c'), '-o', bin], { stdio: 'inherit' });
const html = execFileSync(bin, { maxBuffer: 8 << 20 }).toString('utf8');

const mock = await startMock({ pageHtml: html, fixturesDir: path.join(tmp, 'fx') });
const base = 'http://127.0.0.1:' + mock.port;
const browser = await chromium.launch();

async function phone(name, scheme, steps) {
  const ctx = await browser.newContext(Object.assign({}, devices['iPhone 13'], { colorScheme: scheme }));
  const page = await ctx.newPage();
  await page.goto(base);
  await page.waitForSelector('.item');
  await page.waitForTimeout(500);
  if (steps) await steps(page);
  await page.screenshot({ path: path.join(OUT, name + '.png') });
  await ctx.close();
  console.log('  ' + name + '.png');
}

await phone('01-gallery-dark', 'dark');
await phone('02-gallery-light', 'light');
await phone('03-selection', 'dark', async (p) => {
  await p.click('.dgrp-hd .dgrp-sel');
  await p.waitForTimeout(250);
});
await phone('04-lightbox', 'dark', async (p) => {
  await p.click('.item[data-kind="jpg"] .twrap');
  await p.waitForSelector('#mod.on');
  await p.waitForTimeout(600);
});
await phone('05-settings', 'dark', async (p) => {
  await p.click('#t-cfg');
  await p.waitForTimeout(400);
});
await phone('06-sdcard', 'dark', async (p) => {
  await p.click('#c-sd');
  await p.waitForSelector('.fsrow');
  await p.click('.fsrow:has-text("DCIM")');
  await p.waitForTimeout(200);
  await p.click('.fsrow:has-text("100MSDCF")');
  await p.waitForTimeout(500);
});
{
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 860 }, deviceScaleFactor: 2, colorScheme: 'dark' });
  const page = await ctx.newPage();
  await page.goto(base);
  await page.waitForSelector('.item');
  await page.waitForTimeout(600);
  await page.screenshot({ path: path.join(OUT, '07-desktop-dark.png') });
  await ctx.close();
  console.log('  07-desktop-dark.png');
}

await browser.close();
await new Promise((r) => mock.server.close(r));
fs.rmSync(tmp, { recursive: true, force: true });
console.log('screenshots in ' + OUT);

// Scripted tour of the built demo in headless Chrome: Home, Map, Training and Oars. It fails when a screen does
// not draw, when the tablet stops running or when the page reports an error, and it saves a screenshot of each
// screen.
//
//   node tour.mjs [--dist build/dist] [--out build/tour] [--url http://host/demo/] [--expect-version 1.2.3]
//
// --dist serves a build folder on a local port; --url tours a page that is already served instead (a Pages
// folder on a local server, say). --expect-version checks the firmware version the player shows (the release
// tag). CHROME_PATH picks a Chrome binary; otherwise the installed "chrome" channel is used.
// Writes out/NN-name.png, out/result.json and out/summary.md (a table for the job summary and PR comment).

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';

const here = path.dirname(fileURLToPath(import.meta.url));
const args = Object.fromEntries(process.argv.slice(2).reduce((pairs, arg, i, all) => {
  if (arg.startsWith('--')) pairs.push([arg.slice(2), all[i + 1]]);
  return pairs;
}, []));
const dist = path.resolve(args.dist || path.join(here, 'build/dist'));
const out = path.resolve(args.out || path.join(here, 'build/tour'));
fs.rmSync(out, { recursive: true, force: true });
fs.mkdirSync(out, { recursive: true });

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
let server = null;
let url = args.url;
if (!url) {
  server = http.createServer((req, res) => {
    const name = decodeURIComponent(req.url.split('?')[0]);
    const file = path.join(dist, name.endsWith('/') ? `${name}index.html` : name);
    if (!file.startsWith(dist)) { res.statusCode = 403; res.end(); return; }
    fs.readFile(file, (error, data) => {
      if (error) { res.statusCode = 404; res.end('not found'); return; }
      res.setHeader('content-type', TYPES[path.extname(file)] || 'application/octet-stream');
      res.end(data);
    });
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  url = `http://127.0.0.1:${server.address().port}/`;
}

const problems = [];   // anything the page or the browser reported
const results = [];    // one entry per checked screen
const note = (message) => { problems.push(message); console.log(`PAGE  ${message}`); };

const browser = await chromium.launch({
  headless: true,
  ...(process.env.CHROME_PATH ? { executablePath: process.env.CHROME_PATH } : { channel: 'chrome' }),
});
const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
page.on('console', (message) => { if (message.type() === 'error') note(`console error: ${message.text()}`); });
page.on('pageerror', (error) => note(`uncaught error: ${error.message}`));
page.on('requestfailed', (request) => note(`request failed: ${request.url()}`));
page.on('response', (response) => { if (response.status() >= 400) note(`HTTP ${response.status()}: ${response.url()}`); });

// The tablet is 1280 x 720; the canvas on the page is scaled, so a tap goes through the canvas box.
// The tablet runs on its own clock, one animation frame at a time, so a press lasts a number of tablet
// milliseconds and not a number of real ones: on a busy machine the frames are few and a real 120 ms press could
// be shorter than one of them.
const waitTablet = (ms) => page.evaluate(async (wait) => {
  const m = OpenRowCoachDemo.module;
  const until = m._demo_millis() + wait;
  while (m._demo_millis() < until) await new Promise((resolve) => setTimeout(resolve, 20));
}, ms);
const press = async (x, y) => {
  const box = await page.locator('#screen').boundingBox();
  await page.mouse.move(box.x + (x * box.width) / 1280, box.y + (y * box.height) / 720);
  await page.mouse.down();
  await waitTablet(200);
  await page.mouse.up();
  await waitTablet(600);
};
// How much of the screen differs from the picture taken by the last mark().
const moved = () => page.evaluate(() => {
  const canvas = document.getElementById('screen');
  const { data } = canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height);
  const old = window.__mark;
  let changed = 0;
  if (!old) return 1;
  for (let i = 0; i < data.length; i += 4) {
    if (Math.abs(data[i] - old[i]) + Math.abs(data[i + 1] - old[i + 1]) + Math.abs(data[i + 2] - old[i + 2]) > 24) changed++;
  }
  return changed / (data.length / 4);
});
const mark = () => page.evaluate(() => {
  const canvas = document.getElementById('screen');
  window.__mark = new Uint8ClampedArray(canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height).data);
});
// A tap that must change the screen (a button on the tablet is a tap away from the next screen). A tap that
// lands while the tablet is redrawing can be lost, so it is repeated; a button that never works fails the tour.
const settle = async () => {
  for (let quiet = 0, tries = 0; quiet < 2 && tries < 40; tries++) {
    await mark();
    await page.waitForTimeout(250);
    quiet = (await moved()) < 0.005 ? quiet + 1 : 0;
  }
};
const tap = async (x, y, what, minChange = 0.05) => {
  await settle();  // the screen before the tap has finished changing (a Back button takes a moment to redraw Home)
  await mark();
  for (let attempt = 1; attempt <= 3; attempt++) {
    await press(x, y);
    await page.waitForTimeout(300);
    if ((await moved()) >= minChange) return;
    console.log(`     the tap on ${what} changed nothing (try ${attempt})`);
  }
  throw new Error(`a tap on ${what} never changed the screen`);
};
const tablet = (expression) => page.evaluate(`(() => { const m = OpenRowCoachDemo.module; return ${expression}; })()`);

// What a screen looks like in numbers: how many colours it uses, how much of it is one colour, how much of it
// is water blue (the map) and how much differs from the screen before.
const look = () => page.evaluate(() => {
  const canvas = document.getElementById('screen');
  const { data } = canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height);
  const seen = new Map();
  let blue = 0;
  for (let i = 0; i < data.length; i += 4) {
    const r = data[i], g = data[i + 1], b = data[i + 2];
    const key = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    seen.set(key, (seen.get(key) || 0) + 1);
    if (b > 100 && b > r + 40 && b > g + 20) blue++;
  }
  const pixels = data.length / 4;
  let changed = pixels;
  if (window.__previous) {
    changed = 0;
    for (let i = 0; i < data.length; i += 4) {
      if (Math.abs(data[i] - window.__previous[i]) + Math.abs(data[i + 1] - window.__previous[i + 1]) + Math.abs(data[i + 2] - window.__previous[i + 2]) > 24) changed++;
    }
  }
  window.__previous = new Uint8ClampedArray(data);
  return {
    colours: seen.size,
    dominant: Math.max(...seen.values()) / pixels,
    blue: blue / pixels,
    changed: changed / pixels,
  };
});

let shot = 0;
const screen = async (name, label, expect) => {
  await page.waitForTimeout(500);
  const stats = await look();
  const checks = [
    [stats.colours >= 8, `draws (${stats.colours} colours)`],
    [stats.dominant < 0.97, `is not blank (${(stats.dominant * 100).toFixed(0)}% one colour)`],
    [stats.changed >= 0.03, `differs from the screen before (${(stats.changed * 100).toFixed(0)}% of pixels)`],
    ...(expect ? await expect(stats) : []),
  ];
  const file = `${String(++shot).padStart(2, '0')}-${name}.png`;
  await page.screenshot({ path: path.join(out, file) });
  const failed = checks.filter(([ok]) => !ok).map(([, what]) => what);
  console.log(`${failed.length ? 'FAIL' : 'ok  '} ${label}: ${checks.map(([ok, what]) => `${ok ? '' : 'NOT '}${what}`).join('; ')}`);
  results.push({ name, label, file, ok: failed.length === 0, checks: checks.map(([ok, what]) => ({ ok, what })) });
};
const must = (ok, what) => [[ok, what]];

let crashed = null;
try {
  await page.goto(url);
  await page.waitForSelector('#screen[data-ready="true"]', { timeout: 60000 });
  // The splash gives way to Home after a few seconds of the tablet's own clock.
  await page.waitForFunction('OpenRowCoachDemo.module && OpenRowCoachDemo.module._demo_millis() > 6000', null, { timeout: 60000 });
  const version = (await page.locator('#firmware').textContent()).trim();
  console.log(`player shows: ${version}`);
  if (args['expect-version']) {
    const wanted = `Firmware v${args['expect-version']} (`;
    results.push({ name: 'version', label: 'Firmware version', ok: version.startsWith(wanted), checks: [{ ok: version.startsWith(wanted), what: `shows "${version}", expected it to start with "${wanted}"` }] });
    if (!version.startsWith(wanted)) console.log(`FAIL firmware version: "${version}" does not start with "${wanted}"`);
  }

  await screen('home', 'Home', async () => {
    const length = await tablet('m._demo_metric(7)');
    return must(Math.abs(length - 58) < 1.5, `the S0063 recording is loaded (${length.toFixed(1)} s)`);
  });

  await tap(1215, 668, 'the right arrow');
  await screen('map', 'Map', async (s) => must(s.blue >= 0.01, `shows the Tromp water from the bundled map (${(s.blue * 100).toFixed(1)}% water blue)`));

  await tap(1088, 668, 'the left arrow', 0.25);
  await tap(384, 668, 'TRAINING');
  await screen('training', 'Training', async () => []);

  await tap(400, 400, 'the "3 x 500 m" example');
  await screen('training-program', 'Training, a program chosen', async () => []);

  await tap(128, 668, 'ARM');   // the recording starts and the lead-in counts catches
  await page.evaluate('OpenRowCoachDemo.setSpeed(4)');
  await page.waitForFunction('OpenRowCoachDemo.module._demo_metric(13) === 1 && OpenRowCoachDemo.module._demo_metric(14) > 0 && OpenRowCoachDemo.module._demo_metric(14) < 470', null, { timeout: 90000, polling: 500 });
  await page.evaluate('OpenRowCoachDemo.setSpeed(1)');
  await screen('training-running', 'Training, running', async () => must(
    (await tablet('m._demo_metric(13)')) === 1, `the first effort of the training is running (${Math.round(await tablet('m._demo_metric(14)'))} m to go)`));

  await tap(1230, 668, 'BACK');
  await tap(639, 668, 'OARS');
  await screen('oars', 'Oars', async () => {
    const online = [];
    for (let seat = 0; seat < 4; seat++) online.push(await tablet(`m._demo_oar_metric(${seat}, 0)`));
    const strokes = await tablet('m._demo_oar_metric(1, 1)');
    return [
      [online.every((v) => v === 1), `all four sticks are online (${online.join(',')})`],
      [strokes > 0, `the sticks have counted strokes (seat 2: ${strokes})`],
    ];
  });

  // The tablet is still running: its clock moves and the page has not reported an error.
  const before = await tablet('m._demo_millis()');
  await page.waitForTimeout(1500);
  const after = await tablet('m._demo_millis()');
  results.push({ name: 'running', label: 'The tablet is still running', ok: after > before, checks: [{ ok: after > before, what: `its clock moved ${after - before} ms in 1.5 s` }] });
  console.log(`${after > before ? 'ok  ' : 'FAIL'} the tablet's clock still moves (${after - before} ms in 1.5 s)`);
} catch (error) {
  crashed = error;
  console.log(`FAIL the tour stopped: ${error.message}`);
  await page.screenshot({ path: path.join(out, `${String(++shot).padStart(2, '0')}-stopped.png`) }).catch(() => {});
}

const status = (await page.locator('#status').textContent().catch(() => '')) || '';
if (/could not/i.test(status)) note(`the page says: ${status}`);

await browser.close();
if (server) server.close();

const ok = !crashed && problems.length === 0 && results.length > 0 && results.every((r) => r.ok);
const lines = [`### Demo tour: ${ok ? 'passed' : 'FAILED'}`, '', '| Screen | Result | What was checked |', '| --- | --- | --- |'];
for (const r of results) lines.push(`| ${r.label} | ${r.ok ? 'ok' : 'FAILED'} | ${r.checks.map((c) => `${c.ok ? '' : '**NOT** '}${c.what}`).join('; ')} |`);
if (crashed) lines.push('', `The tour stopped: ${crashed.message}`);
if (problems.length) lines.push('', 'The page reported:', ...problems.map((p) => `- ${p}`));
fs.writeFileSync(path.join(out, 'summary.md'), `${lines.join('\n')}\n`);
fs.writeFileSync(path.join(out, 'result.json'), JSON.stringify({ ok, url, problems, results }, null, 2));
console.log(`\n${ok ? 'The tour passed' : 'The tour FAILED'}: ${results.filter((r) => r.ok).length}/${results.length} checks, screenshots in ${out}`);
process.exit(ok ? 0 : 1);

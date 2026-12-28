// Checks the recording replay of the built demo against the card files it was made from (demo/data):
// the stroke count, the stroke rate and the distance the firmware's own code computes from the recording
// must be those the tablet logged, and a row must go on across the recording starting over.
//   node replay_check.mjs [path/to/openrowcoach_demo.js]
import { createRequire } from 'node:module';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const modulePath = process.argv[2] || path.join(here, 'build/dist/openrowcoach_demo.js');
const create = createRequire(import.meta.url)(modulePath);

const csv = (name) => {
  const [head, ...rows] = fs.readFileSync(path.join(here, 'data', `S0063_60s_${name}.csv`), 'utf8').trim().split('\n');
  const cols = head.split(',');
  return rows.map((r) => Object.fromEntries(r.split(',').map((v, i) => [cols[i], v])));
};
const strokes = csv('strokes'), seconds = csv('seconds'), oarRows = csv('oars');
const LENGTH = csv('imu').length / 100, PASS = Math.round(LENGTH * 100);  // s, and loop passes of 10 ms

const O = { online: 0, strokes: 1, angle: 2, fan: 3, catch: 4, finish: 5, arc: 6, offset: 7, sculling: 8, port: 9, starboard: 10, portFan: 11, starboardFan: 12 };
let failed = false;
const check = (ok, what) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) failed = true;
};
const near = (a, b, tol) => Math.abs(a - b) <= tol;

const START = [128, 668], STOP = [128, 668];
const METRIC = { strokes: 0, avgRate: 1, distance: 2, elapsed: 3, hr: 4, pos: 5, loops: 6, length: 7, lat: 8, lon: 9, rate: 10, travelled: 11, state: 12, training: 13 };

async function boot(settle) {
  const demo = await create();
  demo._demo_set_settle(settle);
  demo._demo_init();
  const M = (k) => demo._demo_metric(METRIC[k]);
  M.oar = (seat, k) => demo._demo_oar_metric(seat, O[k]);
  const step = (ms) => { for (let t = 0; t < ms; t += 10) demo._demo_step(10); };
  const tap = ([x, y]) => {
    demo._demo_pointer(1, x, y); step(60);
    demo._demo_pointer(0, x, y); step(10);
  };
  return { demo, M, step, tap };
}

const distanceAt = (t) => {
  const i = Math.min(Math.floor(t), seconds.length - 2);
  const a = +seconds[i].distance_m, b = +seconds[i + 1].distance_m;
  return a + (b - a) * (t - i);
};

const only = process.env.ONLY ? process.env.ONLY.split(',') : null;
const want = (n) => !only || only.includes(String(n));
// 1. One pass from a cold start, as the tablet recorded it: the same strokes, rate and distance.
if (want(1)) {
  const { M, step, tap } = await boot(0);
  while (M('pos') === 0) step(10);  // the recording starts when the splash gives way to Home
  check(M('loops') === 0 && M('pos') < 0.1, `cold start, ${M('pos').toFixed(2)} s into the recording`);
  tap(START);
  check(M('state') === 1, 'a tap on START starts a row');
  const t0 = M('pos') - M('elapsed');
  while (M('pos') < 8.0) step(10);
  // Every seat sculls with two sticks. A seat's stroke is the mean of its two oars, compared with the stroke
  // seat's (seat 4). Its last stroke here is one of the file's.
  const mean = (a, b, k) => (+a[k] + +b[k]) / 2;
  const seatStrokes = (seat) => {
    const of = (side) => oarRows.filter((r) => +r.seat === seat + 1 && r.side === side);
    return of('port').map((a) => [a, of('starboard').find((b) => Math.abs(b.catch_t_s - a.catch_t_s) < 0.6)]).filter(([, b]) => b)
      .map(([a, b]) => ({ t: mean(a, b, 'catch_t_s'), catch: mean(a, b, 'catch_deg'), finish: mean(a, b, 'finish_deg') }));
  };
  const stroke = seatStrokes(3);
  for (let seat = 0; seat < 4; seat++) {
    const label = `seat ${seat + 1}`;
    check(M.oar(seat, 'sculling') === 1 && M.oar(seat, 'port') === 1 && M.oar(seat, 'starboard') === 1, `${label} sculls, port and starboard online`);
    const got = { catch: M.oar(seat, 'catch'), finish: M.oar(seat, 'finish'), offset: M.oar(seat, 'offset') };
    const match = seatStrokes(seat).find((s) => near(s.catch, got.catch, 0.15) && near(s.finish, got.finish, 0.15));
    check(match, `${label} catch ${got.catch.toFixed(1)} and finish ${got.finish.toFixed(1)} deg are a stroke of the oars file`);
    if (!match) continue;
    const ref = stroke.reduce((a, b) => (Math.abs(b.t - match.t) < Math.abs(a.t - match.t) ? b : a));
    check(near(got.offset, (match.t - ref.t) * 1000, 4), `${label} catch ${got.offset.toFixed(0)} ms from the stroke seat = ${((match.t - ref.t) * 1000).toFixed(0)} ms in the oars file`);
  }
  for (let seat = 4; seat < 8; seat++) check(M.oar(seat, 'online') === 0, `seat ${seat + 1} is empty`);
  while (M('loops') === 0 && M('pos') < LENGTH - 0.01) step(10);
  const end = M('pos');
  const counted = strokes.filter((s) => +s.elapsed_s > t0);
  const wantRate = counted.reduce((a, s) => a + +s.rate_spm, 0) / counted.length;
  const wantDist = distanceAt(end) - distanceAt(t0);
  console.log(`window ${t0.toFixed(2)}..${end.toFixed(2)} s: strokes ${M('strokes')} (csv ${counted.length}), ` +
    `avg rate ${M('avgRate').toFixed(2)} (csv ${wantRate.toFixed(2)}), distance ${M('distance').toFixed(1)} m (csv ${wantDist.toFixed(1)})`);
  // The recording is cut out of a race: the detector needs a stroke or two to find its feet. Check 2 counts them all.
  check(M('strokes') <= counted.length && M('strokes') >= counted.length - 2, `stroke count ${M('strokes')} from a cold start, ${counted.length} in the strokes file`);
  check(near(M('distance'), wantDist, 0.4), `distance ${M('distance').toFixed(1)} m = ${wantDist.toFixed(1)} m in the seconds file`);
  check(near(M('travelled'), distanceAt(end), 0.4), `distance since start ${M('travelled').toFixed(1)} m = ${distanceAt(end).toFixed(1)} m in the seconds file`);
  const hr = +seconds[Math.floor(end)].hr_bpm;
  check(near(M('hr'), hr, 1.5), `heart rate ${M('hr')} bpm at the end = ${hr} in the seconds file`);
}

// 2. Settled, as the page shows it: a row across several passes. The boat goes back to the start, the
// time and the distance go on.
if (want(2)) {
  const { M, step, tap } = await boot(1);
  step(3000);
  check(M('pos') > 1 && near(M('rate'), +strokes[0].rate_spm, 1.5), `settled at the first frame: ${M('rate').toFixed(1)} spm, heart rate ${M('hr')}`);
  tap(START);
  const startElapsed = M('elapsed');
  let lastD = M('distance'), lastE = M('elapsed'), lastLat = M('lat'), lastLon = M('lon');
  let jumps = 0, biggestStep = 0, wentBack = true;
  const perPass = [];
  let passStartD = M('distance'), passStartS = M('strokes');
  let loops = M('loops');
  for (let i = 0; i < 3 * PASS + 200; i++) {
    step(10);
    const d = M('distance'), e = M('elapsed');
    biggestStep = Math.max(biggestStep, d - lastD);
    if (e < lastE || d < lastD - 1e-6) wentBack = false;
    const moved = Math.hypot((M('lat') - lastLat) * 111320, (M('lon') - lastLon) * 111320 * Math.cos(52.22 * Math.PI / 180));
    if (moved > 100) {
      jumps++;
      check(d - lastD < 1, `at the jump back (${moved.toFixed(0)} m) the row's distance goes ${(d - lastD).toFixed(2)} m, time ${(e - lastE).toFixed(2)} s`);
    }
    if (M('loops') !== loops) {
      perPass.push({ loop: loops, distance: d - passStartD, strokes: M('strokes') - passStartS });
      passStartD = d; passStartS = M('strokes'); loops = M('loops');
    }
    lastD = d; lastE = e; lastLat = M('lat'); lastLon = M('lon');
  }
  console.log('passes', JSON.stringify(perPass.map((p) => ({ distance: +p.distance.toFixed(1), strokes: p.strokes }))));
  check(jumps === 3, `the boat jumped back ${jumps} times in 3 passes`);
  check(wentBack, 'time and distance never went down');
  check(biggestStep < 1.5, `no step of more than ${biggestStep.toFixed(2)} m in the distance`);
  check(perPass.length >= 3 && perPass.slice(1).every((p) => near(p.distance, distanceAt(LENGTH), 1.5)), `each whole pass adds the recording's ${distanceAt(LENGTH).toFixed(0)} m once`);
  check(perPass.slice(1).every((p) => p.strokes === strokes.length), `and its ${strokes.length} strokes, as in the strokes file`);
  const rate = strokes.reduce((a, s) => a + +s.rate_spm, 0) / strokes.length;
  check(near(M('avgRate'), rate, 0.3), `average rate ${M('avgRate').toFixed(2)} spm = ${rate.toFixed(2)} in the strokes file`);
  check(M('elapsed') - startElapsed > 3 * LENGTH, `the row is at ${M('elapsed').toFixed(0)} s and ${M('distance').toFixed(0)} m after 3 passes`);
}

// 3. A Training, started on the touch screen, goes on across several passes of the recording.
if (want(3)) {
  const { demo, M, step } = await boot(1);
  const press = ([x, y]) => {
    demo._demo_pointer(1, x, y); step(120);
    demo._demo_pointer(0, x, y); step(1200);
  };
  step(3000);
  press([384, 668]);  // TRAINING
  press([480, 138]);  // EXERCISES
  press([300, 508]);  // 5 min steady
  press([128, 668]);  // ARM: the lead-in starts
  check(M('state') === 1 && M('training') === 1, 'a Training is armed and recording');
  const rows = [];
  let lastE = M('elapsed'), lastD = M('distance'), lastLat = M('lat'), lastLon = M('lon'), jumps = 0, ok = true;
  const t0 = M('elapsed'), d0 = M('distance');
  for (let i = 0; i < 4 * PASS; i++) {
    step(10);
    const e = M('elapsed'), d = M('distance');
    if (e < lastE || d < lastD - 1e-6) ok = false;
    const moved = Math.hypot((M('lat') - lastLat) * 111320, (M('lon') - lastLon) * 111320 * Math.cos(52.22 * Math.PI / 180));
    if (moved > 100) {
      jumps++;
      rows.push(`jump back ${moved.toFixed(0)} m: time ${e.toFixed(1)} s (+${(e - lastE).toFixed(2)}), distance ${d.toFixed(1)} m (+${(d - lastD).toFixed(2)})`);
      check(d - lastD < 1 && e - lastE < 0.05, `at the jump back the Training's distance goes ${(d - lastD).toFixed(2)} m`);
    } else if (i % 1500 === 0) {
      rows.push(`time ${e.toFixed(1)} s, distance ${d.toFixed(1)} m, strokes ${M('strokes')}, ${M('rate').toFixed(1)} spm, position in the recording ${M('pos').toFixed(1)} s`);
    }
    lastE = e; lastD = d; lastLat = M('lat'); lastLon = M('lon');
  }
  rows.forEach((r) => console.log('   ' + r));
  check(ok, 'the Training\'s time and distance never went down');
  check(jumps === 4, `the boat jumped back ${jumps} times in 4 passes`);
  check(M('training') === 1, 'the Training is still running');
  check(near(M('distance') - d0, 4 * distanceAt(LENGTH), 3), `4 passes gave ${(M('distance') - d0).toFixed(1)} m, not ${(5 * distanceAt(LENGTH)).toFixed(0)}`);
  check(near(M('elapsed') - t0, 4 * LENGTH, 0.1), `and ${(M('elapsed') - t0).toFixed(1)} s`);
}

// 4. The page's way in: a recording handed over as text.
if (want(4)) {
  const { demo, M, step } = await boot(1);
  step(2000);
  const text = (name) => fs.readFileSync(path.join(here, 'data', `S0063_60s_${name}.csv`), 'utf8');
  const load = (format, imu, seconds, oarsText, live, info) =>
    demo.ccall('demo_load_session', 'number', ['number', 'string', 'string', 'string', 'string', 'string'], [format, imu, seconds, oarsText, live, info]);
  check(demo._demo_format() === 1, 'the player reads data format 1');
  check(load(2, text('imu'), text('seconds'), text('oars'), text('oarlive'), text('info')) === -1 &&
    demo.ccall('demo_error', 'string', [], []).includes('format 1'), 'a newer format is refused with a message');
  check(load(1, 'not,a,recording\n1,2,3\n', text('seconds'), '', '', null) === -2, 'a file that is not a recording is refused');
  check(load(1, text('imu'), text('seconds'), text('oars'), text('oarlive'), text('info')) === 0, 'the S0063 card files load');
  check(M('pos') === 0 && M('rate') > 15, `and start settled: ${M('rate').toFixed(1)} spm`);
  check(load(1, text('imu'), text('seconds'), '', '', null) === 0 && M('rate') > 15, 'a recording without sticks loads and settles');
  step(2000);
  check(M.oar(0, 'online') === 0, 'and its oar screens show no sticks');
}

// 5. The oars move evenly, also where the recording starts over: no picture is far from the one before it.
if (want(5)) {
  const { M, step } = await boot(1);
  step(3000);
  let worst = 0, before = null;
  for (let i = 0; i < PASS + 500; i += 2) {
    step(20);
    const now = [0, 1, 2, 3].flatMap((s) => [M.oar(s, 'portFan'), M.oar(s, 'starboardFan')]);
    if (before) now.forEach((v, k) => { worst = Math.max(worst, Math.abs(v - before[k])); });
    before = now;
  }
  check(M('loops') === 1 && worst < 8, `the largest step of an oar in 20 ms, over the seam too, is ${worst.toFixed(1)} deg`);
}

process.exitCode = failed ? 1 : 0;

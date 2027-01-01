// Runs the built demo in Node: the Home screen must draw, and a tap on the TRAINING button must change it.
//   node smoke.mjs [path/to/openrowcoach_demo.js]
import { createRequire } from 'node:module';
import { createHash } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import fs from 'node:fs';
import path from 'node:path';

const here = path.dirname(fileURLToPath(import.meta.url));
const modulePath = process.argv[2] || path.join(here, 'build/dist/openrowcoach_demo.js');
const create = createRequire(import.meta.url)(modulePath);
const demo = await create({ locateFile: (name) => path.join(path.dirname(modulePath), name) });

const check = (ok, what) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) process.exitCode = 1;
};
const frameHash = (top = 0, bottom = demo._demo_height()) => {
  const ptr = demo._demo_frame() + top * demo._demo_width() * 4;
  const size = demo._demo_width() * (bottom - top) * 4;
  return createHash('sha1').update(demo.HEAPU8.subarray(ptr, ptr + size)).digest('hex');
};
const run = (ms) => { for (let t = 0; t < ms; t += 50) demo._demo_step(50); };
const tap = (x, y) => {
  demo._demo_pointer(1, x, y); run(100);
  demo._demo_pointer(0, x, y); run(100);
};

demo._demo_init();
run(500);
const splash = frameHash();
run(4000);
const home = frameHash();
check(splash !== home, 'the splash gives way to Home');
run(1000);
tap(384, 668);  // the TRAINING button
run(1000);
const training = frameHash();
check(training !== home, 'a tap on TRAINING changes the screen');

// Player controls: language and theme redraw the screen, the firmware version is reported, and the
// recording hand-over accepts a folder of CSV files.

tap(1230, 668);  // BACK to Home
run(500);
demo._demo_prefs(1, 1);
run(500);
check(demo._demo_theme() === 1 && demo._demo_lang() === 1, 'the page can switch to Dutch and the day theme');
const dutchDay = frameHash();
demo._demo_prefs(0, 0);
run(500);
check(frameHash() !== dutchDay && demo._demo_theme() === 0, 'and back to English and night');
const version = demo.UTF8ToString(demo._demo_firmware());
check(/^v\S+ \(\S+\)$/.test(version), `the firmware version is reported: ${version}`);
const card = (name) => fs.readFileSync(path.join(here, 'data', `S0063_60s_${name}.csv`), 'utf8');
const text = [card('imu'), card('seconds'), card('oars'), card('oarlive'), card('info')].map((value) => demo.stringToNewUTF8(value));
check(demo._demo_load_session(demo._demo_format(), ...text) === 0, 'the recording hand-over accepts card files');
check(demo._demo_load_session(99, ...text) === -1, 'and refuses a data format it does not read');
text.forEach((ptr) => ptr && demo._free(ptr));
check(demo._demo_restart_requested() === 0, 'no restart is pending');

// Compare only the content header so live telemetry and the clock cannot mask a missed tap.
tap(640, 668);  // Home -> Oars
tap(896, 668);  // Sensors
const sensors = frameHash(56, 136);
tap(896, 668);  // Update, without opening a seat
check(frameHash(56, 136) !== sensors, 'Update opens firmware from the sensor overview');
tap(1152, 668);
check(frameHash(56, 136) === sensors, 'Back from firmware returns directly to the sensor overview');

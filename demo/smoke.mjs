// Runs the built demo in Node: the Home screen must draw, and a tap on the TRAINING button must change it.
//   node smoke.mjs [path/to/openrowcoach_demo.js]
import { createRequire } from 'node:module';
import { createHash } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const here = path.dirname(fileURLToPath(import.meta.url));
const modulePath = process.argv[2] || path.join(here, 'build/dist/openrowcoach_demo.js');
const create = createRequire(import.meta.url)(modulePath);
const demo = await create();

const check = (ok, what) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) process.exitCode = 1;
};
const frameHash = () => {
  const ptr = demo._demo_frame();
  const size = demo._demo_width() * demo._demo_height() * 4;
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
check(frameHash() === home, 'Home is stable while nothing happens');
tap(384, 668);  // the TRAINING button
run(1000);
const training = frameHash();
check(training !== home, 'a tap on TRAINING changes the screen');

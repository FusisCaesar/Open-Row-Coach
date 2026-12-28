// Checks the player's half of the postMessage protocol (web/embed.js) without a browser: who is trusted,
// which messages are understood, and that nothing goes to or comes from anybody else.
//   node embed_test.mjs
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const embed = createRequire(import.meta.url)(path.join(here, 'web/embed.js'));

let failed = false;
const check = (ok, what) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) failed = true;
};

check(embed.allowedHost('https://openrowcoach.com'), 'the site is an allowed host');
check(embed.allowedHost('http://localhost:8080') && embed.allowedHost('http://127.0.0.1:5173'), 'local servers are allowed');
check(!embed.allowedHost('https://openrowcoach.com.evil.example'), 'a look-alike host is refused');
check(!embed.allowedHost('http://openrowcoach.com'), 'the site over http is refused');
check(!embed.allowedHost('https://localhost:8080'), 'localhost over https is refused');
check(!embed.allowedHost('http://localhost.evil.example') && !embed.allowedHost('null') && !embed.allowedHost(''), 'null and odd origins are refused');
check(embed.hostOrigin({ ancestorOrigins: ['https://openrowcoach.com'] }, { referrer: '' }) === 'https://openrowcoach.com', 'ancestorOrigins gives the host');
check(embed.hostOrigin({}, { referrer: 'http://localhost:9/page?x=1' }) === 'http://localhost:9', 'the referrer gives the host where there is no ancestorOrigins');
check(embed.hostOrigin({}, { referrer: '' }) === '', 'no referrer, no host');

const good = {
  app: embed.APP, type: 'session', format: 1, lang: 'nl', theme: 'light',
  session: { id: 'S0047_60s', name: 'S0047', start_utc: '2026-12-12T08:15:52Z', files: { 'S0047_60s_imu.csv': 't_s\n0' } },
};
const parsed = embed.parse(good);
check(parsed && parsed.type === 'session' && parsed.id === 'S0047_60s' && parsed.format === 1 && parsed.lang === 1 && parsed.day === 1, 'a session message is understood');
check(embed.parse({ ...good, app: 'other' }) === null && embed.parse(null) === null && embed.parse('x') === null, 'other messages are ignored');
check(embed.parse({ ...good, format: 2 }).type === 'bad', 'an unknown data format is reported');
check(embed.parse({ ...good, session: { ...good.session, files: { '../x.csv': 'a' } } }).type === 'bad', 'a file name with a path is refused');
check(embed.parse({ ...good, session: { ...good.session, files: { 'a.csv': 5 } } }).type === 'bad', 'a file that is not text is refused');
const prefs = embed.parse({ app: embed.APP, type: 'prefs', format: 1, lang: 'en', theme: 'dark' });
check(prefs.type === 'prefs' && prefs.lang === 0 && prefs.day === 0, 'a prefs message is understood');
check(embed.parse({ app: embed.APP, type: 'prefs', lang: 'fr', theme: 'blue' }).lang === null, 'an unknown language or theme changes nothing');

// connect(): a fake window that records what it is sent.
const fakeWindow = (ancestor) => {
  const sent = [];
  const parent = { postMessage: (message, target) => sent.push({ message, target }) };
  const listeners = [];
  const win = {
    parent, location: { ancestorOrigins: ancestor ? [ancestor] : [] }, document: { referrer: '' },
    addEventListener: (type, fn) => listeners.push(fn),
  };
  win.deliver = (event) => listeners.forEach((fn) => fn(event));
  return { win, sent, parent };
};

{
  const { win } = fakeWindow('https://openrowcoach.com');
  win.parent = win;
  check(embed.connect(win, {}) === null, 'a page that is not in a frame has no host');
}
{
  const { win, sent } = fakeWindow('https://evil.example');
  const link = embed.connect(win, {});
  check(link === null && sent.length === 0, 'a frame inside an unknown site sends nothing and listens to nothing');
}
{
  const { win, sent, parent } = fakeWindow('https://openrowcoach.com');
  const seen = [];
  const link = embed.connect(win, { session: (m) => { seen.push(m.id); }, prefs: (m) => seen.push('prefs:' + m.lang) });
  link.ready('v1.4.0 (abc1234)');
  check(sent.length === 1 && sent[0].target === 'https://openrowcoach.com' && sent[0].message.type === 'ready' &&
    sent[0].message.formats[0] === 1 && sent[0].message.app === embed.APP && sent[0].message.firmware === 'v1.4.0 (abc1234)',
    'ready goes to the host origin, never to *');
  win.deliver({ source: {}, origin: 'https://openrowcoach.com', data: good });
  win.deliver({ source: parent, origin: 'https://evil.example', data: good });
  win.deliver({ source: parent, origin: 'https://openrowcoach.com', data: { app: embed.APP, type: 'prefs', lang: 'nl', theme: 'dark' } });
  await new Promise((resolve) => setTimeout(resolve, 5));
  check(seen.length === 1 && seen[0] === 'prefs:1', 'messages from another source or origin are dropped');
  win.deliver({ source: parent, origin: 'https://openrowcoach.com', data: good });
  await new Promise((resolve) => setTimeout(resolve, 5));
  const loaded = sent.find((s) => s.message.type === 'loaded');
  check(loaded && loaded.message.session === 'S0047_60s' && loaded.target === 'https://openrowcoach.com', 'a good session is loaded and answered');
  win.deliver({ source: parent, origin: 'https://openrowcoach.com', data: { ...good, format: 9 } });
  check(sent.some((s) => s.message.type === 'error' && s.target === 'https://openrowcoach.com'), 'a bad session is answered with an error');
  const failing = embed.connect(fakeWindow('http://localhost:3000').win, { session: () => { throw new Error('x'.repeat(300)); } });
  check(failing !== null, 'a local host is trusted');
}
{
  const { win, sent, parent } = fakeWindow('https://openrowcoach.com');
  embed.connect(win, { session: () => { throw new Error('x'.repeat(300)); } });
  win.deliver({ source: parent, origin: 'https://openrowcoach.com', data: good });
  await new Promise((resolve) => setTimeout(resolve, 5));
  const error = sent.find((s) => s.message.type === 'error');
  check(error && error.message.message.length === 160, 'an error message is cut to 160 characters');
}

if (failed) process.exitCode = 1;

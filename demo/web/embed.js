// The player's side of the page <-> player protocol (the analysis site embeds this player in an iframe and
// hands it a recording). It is the Analysis repository's docs/tablet-demo-protocol.md, player half:
//
//   player -> host  ready   { formats, firmware }
//   host -> player  session { format, lang, theme, session: { id, name, start_utc, files } }
//   player -> host  loaded  { session }            or  error { message }
//   host -> player  prefs   { format, lang, theme }
//
// Nothing is accepted from, or sent to, anybody but the page that embeds the player, and only when that
// page's origin is on the allow list.
(function (root) {
  'use strict';

  const APP = 'openrowcoach-tablet-demo';
  const FORMATS = [1];
  const FIRMWARE_MAX = 40;
  const ERROR_MAX = 160;
  const FILE_NAME = /^[A-Za-z0-9][A-Za-z0-9_.-]{0,79}$/;

  // The site, and for development a local server on any port.
  function allowedHost(origin) {
    if (typeof origin !== 'string') return false;
    if (origin === 'https://openrowcoach.com') return true;
    let url;
    try { url = new URL(origin); } catch (e) { return false; }
    if (url.origin !== origin) return false;
    return url.protocol === 'http:' && (url.hostname === 'localhost' || url.hostname === '127.0.0.1');
  }

  // The embedding page's origin: ancestorOrigins where the browser has it, the referrer in Firefox.
  function hostOrigin(loc, doc) {
    const ancestors = loc && loc.ancestorOrigins;
    if (ancestors && ancestors.length > 0) return ancestors[0];
    if (doc && doc.referrer) {
      try { return new URL(doc.referrer).origin; } catch (e) { return ''; }
    }
    return '';
  }

  // Turns a host message into what the player should do, or null when it is not for it. `session` and `prefs`
  // are the only two the host sends.
  function parse(data) {
    if (!data || typeof data !== 'object' || data.app !== APP) return null;
    const lang = data.lang === 'nl' ? 1 : data.lang === 'en' ? 0 : null;
    const day = data.theme === 'light' ? 1 : data.theme === 'dark' ? 0 : null;
    if (data.type === 'prefs') return { type: 'prefs', lang, day };
    if (data.type !== 'session') return null;
    if (!FORMATS.includes(data.format)) {
      return { type: 'bad', message: 'OpenRowCoach cannot read data format ' + String(data.format).slice(0, 12) + '.' };
    }
    const s = data.session;
    if (!s || typeof s !== 'object' || typeof s.id !== 'string' || !s.files || typeof s.files !== 'object') {
      return { type: 'bad', message: 'The recording the page sent is incomplete.' };
    }
    const files = {};
    for (const name of Object.keys(s.files)) {
      if (!FILE_NAME.test(name) || typeof s.files[name] !== 'string') {
        return { type: 'bad', message: 'The recording has a file OpenRowCoach does not accept.' };
      }
      files[name] = s.files[name];
    }
    return { type: 'session', format: data.format, id: s.id, name: String(s.name || ''), startUtc: String(s.start_utc || ''), files, lang, day };
  }

  // Connects the player to its host page. `handlers.session(parsed)` returns true or throws; `handlers.prefs`
  // applies language and theme. Returns { ready(firmware), error(message) } or null when there is no
  // trusted host (not embedded, or embedded by a page that is not on the list).
  function connect(win, handlers) {
    if (win.parent === win) return null;
    const origin = hostOrigin(win.location, win.document);
    if (!allowedHost(origin)) return null;

    const post = (message) => win.parent.postMessage(Object.assign({ app: APP }, message), origin);

    win.addEventListener('message', (event) => {
      if (event.source !== win.parent || event.origin !== origin) return;
      const message = parse(event.data);
      if (!message) return;
      if (message.type === 'bad') {
        post({ type: 'error', message: message.message.slice(0, ERROR_MAX) });
      } else if (message.type === 'prefs') {
        handlers.prefs(message);
      } else {
        Promise.resolve()
          .then(() => handlers.session(message))
          .then(() => post({ type: 'loaded', session: message.id }))
          .catch((error) => post({ type: 'error', message: String((error && error.message) || error).slice(0, ERROR_MAX) }));
      }
    });

    return {
      origin,
      ready(firmware) {
        const message = { type: 'ready', formats: FORMATS.slice() };
        if (firmware) message.firmware = String(firmware).slice(0, FIRMWARE_MAX);
        post(message);
      },
      error(text) { post({ type: 'error', message: String(text).slice(0, ERROR_MAX) }); },
    };
  }

  const api = { APP, FORMATS, allowedHost, hostOrigin, parse, connect };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.OpenRowCoachEmbed = api;
})(typeof window !== 'undefined' ? window : globalThis);

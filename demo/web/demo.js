// Page side of the demo: runs the WebAssembly tablet, draws its screen on a canvas, sends mouse and touch
// input to it and offers the controls around it (play/pause, restart, speed, language, theme). The tablet
// has its own clock; this only says how much of it to run each frame.
(function () {
  'use strict';

  const MAX_STEP_MS = 100;  // after a hidden tab the clock does not jump; the demo just carries on
  const RESTART_DELAY_MS = 700;  // lets "Restarting..." show before the menu's restart starts a new tablet

  const demo = {
    speed: 1,
    paused: false,
    lang: 0,   // 0 English, 1 Dutch
    day: 0,    // 0 night, 1 day
    module: null,
    firmware: '',
    session: null,   // the last recording the host sent, loaded again after a restart
    generation: 0,
    onTablet: null,  // called with the tablet's theme and language when the tablet itself changes them
  };

  let ctx = null, image = null, canvas = null, setStatus = () => {};
  let pressed = false;

  // The recording is the files the tablet writes to its card; the tablet reads the five it replays.
  const FILES = { imu: '_imu.csv', seconds: '_seconds.csv', oars: '_oars.csv', oarlive: '_oarlive.csv', info: '_info.csv' };

  // Hands the recording to the tablet as text: demo_load_session(format, imu, seconds, oars, oarlive, info).
  // It returns 0, or a negative number with demo_error() saying why. The sticks' files may be empty.
  function loadSession(mod, session) {
    const text = (suffix) => {
      const name = Object.keys(session.files).find((n) => n.endsWith(suffix));
      return name ? session.files[name] : '';
    };
    const imu = text(FILES.imu), seconds = text(FILES.seconds);
    if (!imu || !seconds) throw new Error('The recording has no IMU or seconds file.');
    const info = text(FILES.info);
    // The files are large, so they go through the heap and not the call stack.
    const pointers = [imu, seconds, text(FILES.oars), text(FILES.oarlive)].map((value) => mod.stringToNewUTF8(value));
    pointers.push(info ? mod.stringToNewUTF8(info) : 0);
    let result;
    try {
      result = mod._demo_load_session(session.format, ...pointers);
    } finally {
      pointers.forEach((ptr) => { if (ptr) mod._free(ptr); });
    }
    if (result !== 0) {
      throw new Error(mod.UTF8ToString(mod._demo_error()) || 'OpenRowCoach could not read this recording.');
    }
  }

  function draw(mod) {
    const w = mod._demo_width(), h = mod._demo_height();
    const ptr = mod._demo_frame();
    // The heap can move when it grows, so the view is taken again for every frame.
    const bytes = new Uint8ClampedArray(mod.HEAPU8.buffer, ptr, w * h * 4);
    if (!image) image = new ImageData(w, h);
    image.data.set(bytes);
    ctx.putImageData(image, 0, 0);
  }

  function position(event, mod) {
    const box = canvas.getBoundingClientRect();
    const w = mod._demo_width(), h = mod._demo_height();
    return [Math.round((event.clientX - box.left) * w / box.width), Math.round((event.clientY - box.top) * h / box.height)];
  }

  function bindPointer() {
    const send = (down, event) => {
      if (!demo.module) return;
      const [x, y] = position(event, demo.module);
      demo.module._demo_pointer(down, x, y);
    };
    canvas.addEventListener('pointerdown', (event) => {
      if (!demo.module) return;
      pressed = true;
      canvas.setPointerCapture(event.pointerId);
      send(1, event);
      event.preventDefault();
    });
    canvas.addEventListener('pointermove', (event) => { if (pressed) send(1, event); });
    const release = (event) => {
      if (!pressed) return;
      pressed = false;
      send(0, event);
    };
    canvas.addEventListener('pointerup', release);
    canvas.addEventListener('pointercancel', release);
  }

  // Starts a fresh tablet (also the restart button) and keeps going with the same language and theme.
  async function boot() {
    const generation = ++demo.generation;
    demo.module = null;  // the old tablet is dropped; its last picture stays up until the new one draws
    pressed = false;
    const mod = await createDemo();
    if (generation !== demo.generation) return;
    mod._demo_prefs(demo.lang, demo.day);
    mod._demo_set_speed(demo.speed);
    mod._demo_init();
    demo.firmware = mod.UTF8ToString(mod._demo_firmware());
    demo.module = mod;
    demo.sessionError = null;
    if (demo.session) {
      try {
        loadSession(mod, demo.session);
      } catch (error) {
        demo.session = null;  // a recording the tablet cannot read is not tried again
        demo.sessionError = error;
      }
    }
    canvas.dataset.ready = 'true';
    run(mod, generation);
    return mod;
  }

  function run(mod, generation) {
    let last = performance.now();
    let restartAt = 0;
    let owed = 0;  // tablet time not run yet: the tablet takes whole milliseconds
    const frame = (now) => {
      if (generation !== demo.generation) return;
      const dt = Math.min(now - last, MAX_STEP_MS);
      last = now;
      if (!demo.paused) owed += Math.max(0, dt) * demo.speed;
      const ms = Math.floor(owed);
      owed -= ms;
      mod._demo_step(ms);
      draw(mod);
      if (mod._demo_restart_requested()) {
        if (!restartAt) restartAt = now + RESTART_DELAY_MS;
        else if (now >= restartAt) { demo.restart(); return; }
      }
      const theme = mod._demo_theme(), lang = mod._demo_lang();
      if (theme !== demo.day || lang !== demo.lang) {
        demo.day = theme;
        demo.lang = lang;
        if (demo.onTablet) demo.onTablet(theme, lang);
      }
      requestAnimationFrame(frame);
    };
    requestAnimationFrame(frame);
  }

  demo.restart = function () {
    demo.booting = boot().catch(fail);
    return demo.booting;
  };

  demo.setSpeed = function (times) {
    demo.speed = times;
    if (demo.module) demo.module._demo_set_speed(times);
  };

  demo.setPrefs = function (lang, day) {
    if (lang !== null && lang !== undefined) demo.lang = lang;
    if (day !== null && day !== undefined) demo.day = day;
    if (demo.module) demo.module._demo_prefs(demo.lang, demo.day);
  };

  // Hands the recording to the tablet. Called by the embed protocol; throws when the tablet cannot read it.
  demo.load = async function (session) {
    if (demo.module) {
      loadSession(demo.module, session);
      demo.session = session;
      return;
    }
    demo.session = session;
    await demo.booting;  // a tablet that is starting loads demo.session itself
    if (!demo.module) throw new Error('OpenRowCoach is not running.');
    if (demo.sessionError) throw demo.sessionError;
  };

  let failure = () => {};
  function fail(error) {
    console.error(error);
    setStatus('The OpenRowCoach demo could not start in this browser.');
    failure(error);
  }

  demo.mount = function (canvasEl, statusEl, options) {
    canvas = canvasEl;
    ctx = canvas.getContext('2d');
    setStatus = (text) => { if (statusEl) statusEl.textContent = text; };
    failure = (options && options.onError) || failure;
    bindPointer();
    demo.booting = boot();
    demo.ready = demo.booting.then((mod) => {
      setStatus('OpenRowCoach demo, built from the device firmware');
      return mod;
    }, (error) => { fail(error); throw error; });
    return demo.ready;
  };

  window.OpenRowCoachDemo = demo;
})();

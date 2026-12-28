// Page side of the demo: runs the WebAssembly tablet, draws its screen on a canvas and sends mouse and
// touch input to it. The tablet has its own clock; this only says how much of it to run each frame.
(function () {
  'use strict';

  const MAX_STEP_MS = 100;  // after a hidden tab the clock does not jump; the demo just carries on

  const demo = {
    speed: 1,  // 0 pauses, 2 and 4 run the tablet's clock faster
    module: null,
    mount: async function (canvas, status) {
      const setStatus = (text) => { if (status) status.textContent = text; };
      try {
        const mod = await createDemo();
        mod._demo_init();
        demo.module = mod;
        const w = mod._demo_width(), h = mod._demo_height();
        const ctx = canvas.getContext('2d');
        let image = null;

        const draw = () => {
          const ptr = mod._demo_frame();
          // The heap can move when it grows, so the view is taken again for every frame.
          const bytes = new Uint8ClampedArray(mod.HEAPU8.buffer, ptr, w * h * 4);
          if (!image) image = new ImageData(w, h);
          image.data.set(bytes);
          ctx.putImageData(image, 0, 0);
        };

        const position = (event) => {
          const box = canvas.getBoundingClientRect();
          return [Math.round((event.clientX - box.left) * w / box.width), Math.round((event.clientY - box.top) * h / box.height)];
        };
        let pressed = false;
        canvas.addEventListener('pointerdown', (event) => {
          pressed = true;
          canvas.setPointerCapture(event.pointerId);
          const [x, y] = position(event);
          mod._demo_pointer(1, x, y);
          event.preventDefault();
        });
        canvas.addEventListener('pointermove', (event) => {
          if (!pressed) return;
          const [x, y] = position(event);
          mod._demo_pointer(1, x, y);
        });
        const release = (event) => {
          if (!pressed) return;
          pressed = false;
          const [x, y] = position(event);
          mod._demo_pointer(0, x, y);
        };
        canvas.addEventListener('pointerup', release);
        canvas.addEventListener('pointercancel', release);

        let last = performance.now();
        const frame = (now) => {
          const dt = Math.min(now - last, MAX_STEP_MS);
          last = now;
          const ms = Math.round(dt * demo.speed);
          mod._demo_step(ms > 0 ? ms : 0);
          draw();
          requestAnimationFrame(frame);
        };
        requestAnimationFrame(frame);
        canvas.dataset.ready = 'true';
        setStatus('OpenRowCoach tablet demo, built from the device firmware');
      } catch (error) {
        console.error(error);
        setStatus('The tablet demo could not start in this browser.');
      }
    },
  };

  window.OpenRowCoachDemo = demo;
})();

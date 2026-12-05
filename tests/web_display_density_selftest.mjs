import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
const loader = fs.readFileSync(new URL('../web/static/perlin-loader.js', import.meta.url), 'utf8');
const source = loader.slice(loader.indexOf('  function watchDisplayDensity()'), loader.indexOf('  async function start()'));
const resizeListeners = [];
let pending = [], media, dispatched = 0;
const window = {
  devicePixelRatio: 1,
  addEventListener(type, fn) { assert.equal(type, 'resize'); resizeListeners.push(fn); },
  dispatchEvent(event) { assert.equal(event.type, 'resize'); dispatched++; for (const fn of resizeListeners) fn(); },
  requestAnimationFrame(fn) { pending.push(fn); },
  matchMedia(query) {
    assert.equal(query, `(resolution: ${this.devicePixelRatio}dppx)`);
    const target = { listener: null, addEventListener(type, fn) { assert.equal(type, 'change'); this.listener = fn; },
      removeEventListener(type, fn) { assert.equal(type, 'change'); assert.equal(fn, this.listener); this.listener = null; } };
    media = target;
    return target;
  }
};
vm.runInNewContext(source+'\nwatchDisplayDensity()', {window, Event});
function flush() { const jobs = pending; pending = []; for (const fn of jobs) fn(); }
function change(dpr, nativeResize) {
  const old = media;
  window.devicePixelRatio = dpr;
  old.listener();
  assert.equal(old.listener, null);
  if (nativeResize) window.dispatchEvent(new Event('resize'));
  flush();
}
change(1.25, false); assert.equal(dispatched, 1);
change(2, true); assert.equal(dispatched, 2);
change(3, false); assert.equal(dispatched, 3);
change(1, true); assert.equal(dispatched, 4);
vm.runInNewContext(source+'\nwatchDisplayDensity()', {window: {}, Event});
console.log('Web DPR changes, native resize coalescing and fallback passed');

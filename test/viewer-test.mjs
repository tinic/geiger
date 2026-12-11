// viewer-test.mjs: drive geiger-report's --html page in headless Chrome and
// check that it works, the way a person uses it.  No dependencies: Chrome's
// DevTools protocol over --remote-debugging-pipe (file descriptors 3 and 4).
//
//   node test/viewer-test.mjs CHROME page.html [expected-hot-function]
//
// Prints one "ok"/"FAIL" line per check and "viewer: PASS"; exits 1 on a
// failure.  Any uncaught exception or console error in the page fails.
//
// SPDX-License-Identifier: MIT

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const [chrome, page, hot] = process.argv.slice(2);
if (!chrome || !page) {
  console.error('usage: node viewer-test.mjs CHROME page.html [hot-function]');
  process.exit(2);
}

const profile = mkdtempSync(join(tmpdir(), 'geiger-viewer-'));
const proc = spawn(chrome, ['--headless=new', '--remote-debugging-pipe', '--no-first-run',
  '--no-default-browser-check', '--disable-gpu', '--no-sandbox',
  `--user-data-dir=${profile}`, '--window-size=1400,1000', 'about:blank'],
  { stdio: ['ignore', 'ignore', 'ignore', 'pipe', 'pipe'] });
const toChrome = proc.stdio[3], fromChrome = proc.stdio[4];

let nextId = 1, buf = '';
const waiting = new Map(), errors = [], listeners = [];
fromChrome.on('data', (chunk) => {
  buf += chunk.toString('utf8');
  let at;
  while ((at = buf.indexOf('\0')) >= 0) {
    const msg = JSON.parse(buf.slice(0, at));
    buf = buf.slice(at + 1);
    if (msg.id && waiting.has(msg.id)) {
      const { ok, fail } = waiting.get(msg.id);
      waiting.delete(msg.id);
      msg.error ? fail(new Error(JSON.stringify(msg.error))) : ok(msg.result);
    } else if (msg.method) {
      if (msg.method === 'Runtime.exceptionThrown')
        errors.push(msg.params.exceptionDetails.exception?.description ||
                    msg.params.exceptionDetails.text);
      if (msg.method === 'Runtime.consoleAPICalled' && msg.params.type === 'error')
        errors.push(msg.params.args.map((a) => a.value ?? a.description).join(' '));
      for (const l of listeners) l(msg);
    }
  }
});

function send(method, params = {}, sessionId) {
  const id = nextId++;
  toChrome.write(JSON.stringify({ id, method, params, sessionId }) + '\0');
  return new Promise((ok, fail) => waiting.set(id, { ok, fail }));
}
const event = (name) => new Promise((ok) => {
  const l = (m) => { if (m.method === name) { listeners.splice(listeners.indexOf(l), 1); ok(m); } };
  listeners.push(l);
});

let fail = 0;
const check = (label, cond, detail = '') => {
  console.log(`${cond ? 'ok  ' : 'FAIL'} ${label}${cond || !detail ? '' : ': ' + detail}`);
  if (!cond) fail = 1;
};

const deadline = setTimeout(() => { console.log('FAIL timed out'); proc.kill(); process.exit(1); }, 120000);

try {
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId: S } = await send('Target.attachToTarget', { targetId, flatten: true });
  const js = async (expr) => {
    const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true }, S);
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    return r.result.value;
  };
  const mouse = async (type, x, y, clickCount = 1) =>
    send('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount }, S);
  const click = async (x, y, n = 1) => { await mouse('mousePressed', x, y, n); await mouse('mouseReleased', x, y, n); };
  const key = async (k) => {
    await send('Input.dispatchKeyEvent', { type: 'keyDown', key: k, text: k.length === 1 ? k : undefined }, S);
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k }, S);
  };
  await send('Runtime.enable', {}, S);
  await send('Page.enable', {}, S);

  // ---- load
  const url = pathToFileURL(resolve(page)).href;
  const t0 = Date.now();
  const loaded = event('Page.loadEventFired');
  await send('Page.navigate', { url }, S);
  await loaded;
  const loadMs = Date.now() - t0;
  const state = await js('({frames: F.length, rects: rects.length, samples: D.samp.length, sel: S.sel >= 0 ? fname(S.sel) : null})');
  check(`page loads and draws (${state.samples} samples, ${state.rects} boxes, ${loadMs} ms)`,
        state.rects > 0 && state.samples > 0, JSON.stringify(state));
  if (hot) check(`opens on the hottest function, ${hot}`, state.sel === hot, `selected ${state.sel}`);

  // ---- click a box: it is selected and the panel names it
  const box = await js(`(() => { const r = fg.getBoundingClientRect();
    const q = rects.filter(q => q[2] > 30 && fname(q[3].f) !== (S.sel >= 0 ? fname(S.sel) : ''))
                   .sort((a, b) => b[2] - a[2])[0];
    return q && {x: r.left + q[0] + q[2] / 2, y: r.top + q[1] + ROW / 2, name: fname(q[3].f)}; })()`);
  check('there is a second box to click', !!box);
  if (box) {
    await click(box.x, box.y);
    const sel = await js('S.sel >= 0 ? fname(S.sel) : null');
    check(`a click selects ${box.name}`, sel === box.name, `selected ${sel}`);
    const panel = await js(`document.getElementById('detail').textContent`);
    check('the panel shows the selected function', panel.includes(box.name), panel.slice(0, 120));

    // ---- double-click zooms, Escape zooms back out
    await click(box.x, box.y, 2);
    check('a double-click zooms in', (await js('S.zoom.length')) === 1);
    await key('Escape');
    check('Escape zooms back out', (await js('S.zoom.length')) === 0);
  }

  // ---- search
  const target = hot || state.sel;
  if (target) {
    await key('/');
    check('/ focuses the search box', await js(`document.activeElement === document.getElementById('q')`));
    await send('Input.insertText', { text: target }, S);
    const found = await js(`document.getElementById('found').textContent`);
    check(`searching for ${target} finds it`, /\d/.test(found) && !/no match/i.test(found), found);
    await key('Escape');
    check('Escape in the search box clears it', (await js('S.q')) === '');
  }

  // ---- views and switches
  await key('i');
  check('i switches to the inverted view', (await js('S.mode')) === 'inverted');
  await key('i');
  check('i switches back', (await js('S.mode')) === 'flame');
  await js(`document.getElementById('vice').click()`);
  check('the icicle view draws', (await js('S.mode')) === 'icicle' && (await js('rects.length')) > 0);
  await js(`document.getElementById('vflame').click()`);
  await key('m');
  check('m folds functions into modules', (await js('S.mod')) === true && (await js('rects.length')) > 0);
  await key('m');
  await key('?');
  check('? opens the help', await js(`document.getElementById('help').classList.contains('on')`));
  await key('?');

  // ---- timeline brush
  const tl = await js(`(() => { const r = document.getElementById('tl').getBoundingClientRect();
    return {x0: r.left + r.width * 0.25, x1: r.left + r.width * 0.5, y: r.top + r.height / 2}; })()`);
  const before = await js('selected().tot');
  await mouse('mousePressed', tl.x0, tl.y);
  for (let k = 1; k <= 5; k++) await mouse('mouseMoved', tl.x0 + (tl.x1 - tl.x0) * k / 5, tl.y);
  await mouse('mouseReleased', tl.x1, tl.y);
  const after = await js('({range: S.range, tot: selected().tot})');
  check('dragging the timeline narrows the samples', !!after.range && after.tot < before && after.tot > 0,
        JSON.stringify({ before, after }));
  await js(`document.getElementById('reset').click()`);
  check('reset clears the range', (await js('S.range')) === null);

  // ---- code view of the hottest function
  if (hot) {
    await js(`select(F.findIndex(f => f[0] === ${JSON.stringify(hot)}))`);
    const code = await js(`document.getElementById('detail').innerHTML`);
    check(`${hot} shows its code`, /<table|<pre/.test(code) && /\d+(\.\d+)?%/.test(code));
  }

  // ---- Emu68 profiles: the ASM view groups samples into JIT blocks
  if (hot && await js('!!D.emu68')) {
    await js(`select(F.findIndex(f => f[0] === ${JSON.stringify(hot)}))`);
    await js(`(() => { const b = [...document.querySelectorAll('#cview button')].find(b => b.dataset.v === 'ins'); if (b) b.click(); })()`);
    const asm = await js(`document.getElementById('detail').textContent`);
    check('Emu68: the ASM view labels whole blocks', /block of \d+/.test(asm) && /Emu68/.test(asm), asm.slice(0, 160));
  }

  // ---- state in the address survives a reload
  const name = await js('S.sel >= 0 ? fname(S.sel) : null');
  await js(`document.getElementById('vinv').click()`);
  const hash = await js('location.hash');
  check('the view is kept in the address', hash.length > 2 && decodeURIComponent(hash).includes('inverted'), hash);
  const reloaded = event('Page.loadEventFired');
  await send('Page.reload', {}, S);
  await reloaded;
  const back = await js('({sel: S.sel >= 0 ? fname(S.sel) : null, mode: S.mode})');
  check('a reload restores the selection and the view', back.sel === name && back.mode === 'inverted',
        JSON.stringify(back));

  // ---- dark mode
  await send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: 'dark' }] }, S);
  await js('draw()');
  const bg = await js(`getComputedStyle(document.querySelector('.viz-root')).backgroundColor`);
  check('dark mode redraws with a dark background', /rgb\((\d+), (\d+), (\d+)\)/.test(bg) &&
        bg.match(/\d+/g).slice(0, 3).every((v) => +v < 80), bg);

  check('no script errors', errors.length === 0, errors.slice(0, 3).join(' | '));
} catch (e) {
  check('the test ran to the end', false, e.message);
} finally {
  clearTimeout(deadline);
  const gone = new Promise((ok) => proc.once('exit', ok));
  proc.kill();
  await gone;
  // Chrome's helpers can still be writing the profile for a moment after
  // the browser exits.  Cleanup is not what is tested: retry, then leave it.
  for (let k = 0; k < 10; k++) {
    try { rmSync(profile, { recursive: true, force: true }); break; }
    catch (e) { await new Promise((ok) => setTimeout(ok, 300)); }
  }
}
console.log(`viewer: ${fail ? 'FAIL' : 'PASS'}`);
process.exit(fail);

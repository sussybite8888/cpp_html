// Framework-independent self-test driver. Identical copy in react/src, vue/src and next/app (see ../README.md).
// It drives the page purely through the DOM contract (ids below) the way a user or test script would.
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const $ = (s) => document.querySelector(s);
const txt = (s) => { const e = $(s); return e ? e.textContent.trim() : null; };

async function waitFor(fn, what, ms = 2500) {
  const t0 = Date.now();
  for (;;) {
    let v = null;
    try { v = fn(); } catch (e) { /* retry */ }
    if (v) return v;
    if (Date.now() - t0 > ms) throw new Error('timed out waiting for ' + what);
    await sleep(25);
  }
}
function need(s) { const e = $(s); if (!e) throw new Error('missing element ' + s); return e; }
function typeInto(el, value) {
  const set = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set;
  set.call(el, value);
  el.dispatchEvent(new Event('input', { bubbles: true }));
}
const path = () => location.pathname.replace(/\/$/, '') || '/';
const todoTexts = () => [...document.querySelectorAll('#todo-list li')].map((li) => li.getAttribute('data-text'));

const STEPS = [
  ['first-render', async () => {
    await waitFor(() => $('header nav a') && $('#counter') && $('#home-page'), 'header, nav and home page');
    return document.querySelectorAll('header nav a').length + ' nav links';
  }],
  ['counter', async () => {
    const before = Number(txt('#count-val'));
    need('#counter').click(); need('#counter').click();
    await waitFor(() => txt('#count-val') === String(before + 2), 'count ' + (before + 2));
    return 'count ' + txt('#count-val');
  }],
  ['controlled-input', async () => {
    const el = need('#text');
    typeInto(el, 'abc');
    await waitFor(() => txt('#echo') === 'abc' && txt('#echo-len') === '3', 'echo abc');
    typeInto(el, 'hello world');
    await waitFor(() => txt('#echo') === 'hello world', 'echo hello world');
    if (el.value !== 'hello world') throw new Error('input value is ' + el.value);
    return 'echo ' + txt('#echo');
  }],
  ['effects', async () => {
    const log = await waitFor(() => { const t = txt('#effects-log'); return t && t.split(',').length >= 4 && t; }, 'effects log of 4');
    const a = log.split(',');
    if (a[0] !== 'mounted') throw new Error('first entry is ' + a[0]);
    if (a.indexOf('micro') > a.indexOf('timeout')) throw new Error('microtask after timeout: ' + log);
    if (!a.includes('raf')) throw new Error('no raf: ' + log);
    return log;
  }],
  ['layout-measure', async () => {
    const out = await waitFor(() => txt('#measure-out'), 'measure output');
    const r = need('#measure-box').getBoundingClientRect();
    if (out !== 'w=300 h=60') throw new Error('layout effect saw ' + out + ', live rect ' + r.width + 'x' + r.height);
    return out;
  }],
  ['portal', async () => {
    const el = await waitFor(() => $('#portal-content'), 'portal content');
    const root = el.parentElement;
    if (!root || root.id !== 'portal-root') throw new Error('parent is ' + (root && (root.id || root.tagName)));
    if ($('#app') && $('#app').contains(el)) throw new Error('portal content is inside #app');
    return 'rendered in #portal-root';
  }],
  ['routing', async () => {
    need('a[data-nav=todos]').click();
    await waitFor(() => path() === '/todos' && $('#todos-page'), 'route /todos');
    history.back();
    await waitFor(() => path() === '/' && $('#home-page'), 'back to /');
    need('a[data-nav=todos]').click();
    await waitFor(() => path() === '/todos' && $('#todos-page'), 'route /todos again');
    return 'pushState, back, pushState ok, path ' + location.pathname;
  }],
  ['todos', async () => {
    const add = async (t) => { typeInto(need('#todo-input'), t); need('#todo-add').click(); await waitFor(() => todoTexts().includes(t), 'added ' + t); };
    const eq = (a, b, m) => { if (a.join() !== b.join()) throw new Error(m + ': got [' + a + '] want [' + b + ']'); };
    await add('alpha'); await add('beta'); await add('gamma');
    eq(todoTexts(), ['alpha', 'beta', 'gamma'], 'after add');
    const alpha = $('#todo-list li[data-text=alpha]');
    need('#todo-list li[data-text=beta] .rm').click();
    await waitFor(() => todoTexts().length === 2, 'remove');
    eq(todoTexts(), ['alpha', 'gamma'], 'after remove');
    need('#todo-list li[data-text=gamma] .up').click();
    await waitFor(() => todoTexts()[0] === 'gamma', 'reorder');
    eq(todoTexts(), ['gamma', 'alpha'], 'after reorder');
    if ($('#todo-list li[data-text=alpha]') !== alpha) throw new Error('keyed node was recreated on reorder');
    typeInto(need('#todo-filter'), 'alp');
    await waitFor(() => todoTexts().length === 1, 'filter');
    eq(todoTexts(), ['alpha'], 'filter alp');
    typeInto(need('#todo-filter'), '');
    await waitFor(() => todoTexts().length === 2, 'clear filter');
    return 'add, remove, reorder (nodes kept), filter';
  }],
  ['fetch', async () => {
    need('a[data-nav=data]').click();
    await waitFor(() => path() === '/data' && $('#data-page'), 'route /data');
    const t = await waitFor(() => { const x = txt('#fetch-out'); return x && x.startsWith('hello from json') && x; }, 'fetch result');
    return t;
  }],
  ['code-split', async () => {
    need('#lazy-btn').click();
    await waitFor(() => txt('#lazy-content') === 'Lazy chunk loaded', 'lazy content');
    return 'lazy component rendered';
  }],
  ['intersection-observer', async () => {
    if (typeof IntersectionObserver === 'undefined') throw new Error('IntersectionObserver is not defined');
    const el = need('#reveal');
    if (el.getAttribute('data-state') !== 'waiting') throw new Error('initial state ' + el.getAttribute('data-state'));
    window.scrollTo(0, el.getBoundingClientRect().top + window.scrollY - 100);
    await waitFor(() => el.getAttribute('data-state') === 'visible', 'reveal');
    const y = Math.round(window.scrollY);
    window.scrollTo(0, 0);
    return 'revealed at scrollY ' + y;
  }],
  ['resize-observer', async () => {
    if (typeof ResizeObserver === 'undefined') throw new Error('ResizeObserver is not defined');
    await waitFor(() => txt('#ro-out') === 'size=300x80', 'initial size');
    need('#ro-grow').click();
    await waitFor(() => txt('#ro-out') === 'size=400x80', 'grown size');
    return txt('#ro-out');
  }],
];

export async function runSelfTest() {
  const T = window.__appTest = { done: false, passed: 0, failed: 0, results: [], errors: [] };
  window.addEventListener('error', (e) => T.errors.push('error: ' + e.message));
  window.addEventListener('unhandledrejection', (e) => T.errors.push('rejection: ' + (e.reason && e.reason.message || e.reason)));
  const pre = document.createElement('pre');
  pre.id = 'selftest-results';
  pre.style.cssText = 'font:11px monospace;margin:0;padding:6px;background:#111;color:#ddd;white-space:pre-wrap';
  document.body.appendChild(pre);
  const render = () => {
    pre.textContent = T.results.map((r) => (r.pass ? 'PASS ' : 'FAIL ') + r.name + ' - ' + r.detail).join('\n');
  };
  const deadline = Date.now() + 14000;
  for (const [name, fn] of STEPS) {
    let pass = false, detail = '';
    if (Date.now() > deadline) detail = 'skipped: global 14 s deadline';
    else {
      let timer;
      try {
        detail = String(await Promise.race([fn(), new Promise((_, rej) => { timer = setTimeout(() => rej(new Error('step timed out after 3 s')), 3000); })]));
        pass = true;
      } catch (e) { detail = String(e && e.message || e); }
      clearTimeout(timer);
    }
    T.results.push({ name, pass, detail });
    if (pass) T.passed++; else T.failed++;
    render();
  }
  T.done = true;
  document.title = T.failed ? 'FAIL ' + T.failed + '/' + T.results.length : 'PASS ' + T.passed + '/' + T.results.length;
}

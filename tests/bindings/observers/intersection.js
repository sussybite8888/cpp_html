// IntersectionObserver (https://w3c.github.io/IntersectionObserver/): the constructor's validation, the entries of the first
// update, thresholds, scroll containers, root margins and explicit roots, display: none, takeRecords/unobserve/disconnect.
// Geometry expectations were checked against Chrome with tests/probes/webapi-observers-perf/io.js.
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); };
function stage(t, html) {
  const host = document.createElement('div');
  host.style.cssText = 'position:absolute;left:0;top:0;width:600px;height:400px;background:#fff';
  host.innerHTML = html;
  t.add_cleanup(() => host.remove());
  document.body.appendChild(host);
  return host;
}
const observe = (t, init, ...targets) => {
  const entries = [];
  const o = new IntersectionObserver((list, observer) => { entries.push(...list); o.lastObserver = observer; }, init);
  t.add_cleanup(() => o.disconnect());
  targets.forEach((x) => o.observe(x));
  return {o, entries};
};
const rect = (r) => [r.x, r.y, r.width, r.height].map((v) => Math.round(v * 100) / 100);

test(() => {
  const o = new IntersectionObserver(() => {}, {threshold: [1, 0.5, 0], rootMargin: '1px 2% 3px'});
  assert_array_equals(o.thresholds, [0, 0.5, 1]);
  assert_true(Object.isFrozen(o.thresholds));
  assert_equals(o.rootMargin, '1px 2% 3px 2%');
  assert_equals(o.scrollMargin, '0px 0px 0px 0px');
  assert_equals(o.root, null);
  assert_equals(o.delay, 0);
  assert_equals(o.trackVisibility, false);
  assert_array_equals(new IntersectionObserver(() => {}).thresholds, [0]);
  assert_equals(new IntersectionObserver(() => {}, {root: document}).root, document);
  assert_equals(Object.prototype.toString.call(o), '[object IntersectionObserver]');
}, 'attributes and normalization');

test(() => {
  assert_throws_dom('SyntaxError', () => new IntersectionObserver(() => {}, {rootMargin: 'bad'}));
  assert_throws_dom('SyntaxError', () => new IntersectionObserver(() => {}, {rootMargin: '10'}));
  assert_throws_dom('SyntaxError', () => new IntersectionObserver(() => {}, {rootMargin: '1px 2px 3px 4px 5px'}));
  assert_throws_js(RangeError, () => new IntersectionObserver(() => {}, {threshold: 2}));
  assert_throws_js(RangeError, () => new IntersectionObserver(() => {}, {threshold: [-0.1]}));
  assert_throws_js(TypeError, () => new IntersectionObserver(() => {}, {threshold: NaN}));
  assert_throws_dom('NotSupportedError', () => new IntersectionObserver(() => {}, {trackVisibility: true}));
  assert_equals(new IntersectionObserver(() => {}, {trackVisibility: true, delay: 100}).delay, 100);
  assert_throws_js(TypeError, () => new IntersectionObserver());
  assert_throws_js(TypeError, () => new IntersectionObserver(5));
  assert_throws_js(TypeError, () => new IntersectionObserver(() => {}, {root: {}}));
  assert_throws_js(TypeError, () => new IntersectionObserver(() => {}).observe({}));
}, 'constructor and observe() errors');

promise_test(async (t) => {
  const host = stage(t, '<div id=a style="height:100px;width:50px;margin-top:300px"></div><div id=b style="height:50px;margin-top:5000px"></div>');
  const a = host.querySelector('#a');
  const {o, entries} = observe(t, {threshold: [0, 0.5, 1]}, a, host.querySelector('#b'));
  assert_equals(entries.length, 0, 'delivery is asynchronous');
  await frames();
  assert_equals(entries.length, 2);
  const ea = entries.find((e) => e.target === a);
  assert_true(ea.isIntersecting);
  assert_equals(ea.intersectionRatio, 1);
  assert_array_equals(rect(ea.boundingClientRect), [0, 300, 50, 100]);
  assert_array_equals(rect(ea.intersectionRect), [0, 300, 50, 100]);
  assert_array_equals(rect(ea.rootBounds), [0, 0, 1280, 720]);
  assert_equals(ea.isVisible, false);
  assert_true(ea.time >= 0 && ea.time <= performance.now());
  assert_equals(ea.boundingClientRect, ea.boundingClientRect, 'the rects are cached');
  assert_true(ea instanceof IntersectionObserverEntry);
  const eb = entries.find((e) => e.target !== a);
  assert_false(eb.isIntersecting);
  assert_equals(eb.intersectionRatio, 0);
  assert_array_equals(rect(eb.intersectionRect), [0, 0, 0, 0]);
  assert_equals(o.lastObserver, o, 'the second callback argument is the observer');
  entries.length = 0;
  await frames();
  assert_equals(entries.length, 0, 'no change: no entry');
  a.style.marginTop = '690px';  // 30px of the box stay in the 720px viewport: ratio 0.3 is below threshold 0.5
  await frames();
  assert_equals(entries.length, 1);
  assert_equals(entries[0].intersectionRatio, 0.3);
  assert_true(entries[0].isIntersecting);
}, 'viewport intersection, ratio and thresholds');

promise_test(async (t) => {
  const host = stage(t, '<div style="height:720px"></div><div id=edge style="height:30px"></div><div id=line style="height:0"></div>');
  const {entries} = observe(t, {}, host.querySelector('#edge'), host.querySelector('#line'));
  await frames();
  const edge = entries.find((e) => e.target.id === 'edge');
  assert_true(edge.isIntersecting, 'a target touching the edge of the root intersects');
  assert_equals(edge.intersectionRatio, 0);
  assert_false(entries.find((e) => e.target.id === 'line').isIntersecting);
}, 'edge-adjacent targets');

promise_test(async (t) => {
  const host = stage(t, `<div id=s style="overflow:auto;height:100px;width:200px;border:3px solid;padding:7px;margin:10px 0 0 15px">
    <div id=inside style="height:60px"></div><div id=outside style="height:60px;margin-top:100px"></div></div>`);
  const s = host.querySelector('#s');
  const inside = host.querySelector('#inside'), outside = host.querySelector('#outside');
  const implicit = observe(t, {}, inside, outside);
  const explicit = observe(t, {root: s, rootMargin: '10px'}, inside, outside);
  await frames();
  const byId = (r, id) => r.entries.find((e) => e.target.id === id);
  assert_true(byId(implicit, 'inside').isIntersecting);
  assert_false(byId(implicit, 'outside').isIntersecting, 'what the scroller clips is not intersecting the viewport');
  assert_array_equals(rect(byId(explicit, 'inside').rootBounds), [8, 3, 234, 134], 'the padding box grown by the margin');
  s.scrollTop = 160;
  implicit.entries.length = explicit.entries.length = 0;
  await frames();
  assert_true(byId(implicit, 'outside').isIntersecting);
  assert_true(byId(explicit, 'outside').isIntersecting);
  assert_false(byId(explicit, 'inside').isIntersecting);
}, 'scroll containers clip and explicit roots');

promise_test(async (t) => {
  const host = stage(t, '<div id=a style="height:40px"></div><div id=gone style="display:none"></div>');
  const a = host.querySelector('#a'), gone = host.querySelector('#gone');
  const {o, entries} = observe(t, {}, a, gone, a);
  await frames();
  assert_equals(entries.length, 2, 'observing a target twice observes it once');
  const g = entries.find((e) => e.target === gone);
  assert_false(g.isIntersecting);
  assert_array_equals(rect(g.boundingClientRect), [0, 0, 0, 0]);
  gone.style.display = 'block';
  gone.style.height = '10px';
  entries.length = 0;
  await frames();
  assert_equals(entries.length, 1);
  assert_true(entries[0].isIntersecting);
  o.unobserve(gone);
  gone.style.display = 'none';
  entries.length = 0;
  await frames();
  assert_equals(entries.length, 0, 'unobserved');
  a.style.marginTop = '5000px';
  const taken = (() => { return o.takeRecords(); })();
  assert_equals(taken.length, 0);
  await frames();
  assert_equals(entries.length, 1);
  a.style.marginTop = '0';
  o.disconnect();
  entries.length = 0;
  await frames();
  assert_equals(entries.length, 0, 'disconnected');
  assert_array_equals(o.takeRecords(), []);
}, 'display: none, unobserve, takeRecords and disconnect');

promise_test(async (t) => {
  const host = stage(t, '<div id=a style="height:40px"></div>');
  let seen = 0;
  const o = new IntersectionObserver(() => { seen++; });
  t.add_cleanup(() => o.disconnect());
  o.observe(host.querySelector('#a'));
  assert_array_equals(o.takeRecords(), [], 'nothing is queued before the first update');
  await frames();
  assert_equals(seen, 1, 'the first update delivers');
  assert_array_equals(o.takeRecords(), []);
}, 'takeRecords before delivery');

promise_test(async (t) => {
  // An observer nobody references still delivers (it is alive while it observes), and callbacks that throw do not stop others.
  const host = stage(t, '<div id=a style="height:40px"></div>');
  const got = [];
  const errors = [];
  const onerror = (e) => { errors.push(e.message); e.preventDefault(); };
  window.addEventListener('error', onerror);
  t.add_cleanup(() => window.removeEventListener('error', onerror));
  (() => {
    const throwing = new IntersectionObserver(() => { throw new Error('from callback'); });
    throwing.observe(host.querySelector('#a'));
    const fine = new IntersectionObserver((l) => got.push(l.length));
    fine.observe(host.querySelector('#a'));
  })();
  if (typeof gc === 'function') gc();
  await frames();
  assert_array_equals(got, [1]);
  assert_equals(errors.length, 1);
  assert_true(errors[0].includes('from callback'));
}, 'unreferenced observers and throwing callbacks');

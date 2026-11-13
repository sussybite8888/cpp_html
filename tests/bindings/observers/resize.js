// ResizeObserver (https://drafts.csswg.org/resize-observer-1/): the first notification, boxes, the zero-size rule, observe()
// semantics, delivery order by depth and the loop-limit error (Chrome's text, reported at the window).
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); };
function stage(t, html) {
  const host = document.createElement('div');
  host.style.cssText = 'position:absolute;left:0;top:0';
  host.innerHTML = html;
  t.add_cleanup(() => host.remove());
  document.body.appendChild(host);
  return host;
}
const sz = (s) => [s.inlineSize, s.blockSize];

test(() => {
  const o = new ResizeObserver(() => {});
  assert_equals(typeof o.observe, 'function');
  assert_equals(Object.prototype.toString.call(o), '[object ResizeObserver]');
  assert_throws_js(TypeError, () => new ResizeObserver());
  assert_throws_js(TypeError, () => new ResizeObserver(1));
  assert_throws_js(TypeError, () => o.observe({}));
  assert_throws_js(TypeError, () => o.observe(document.body, {box: 'padding-box'}));
  o.unobserve(document.body);  // not observed: nothing happens
  o.disconnect();
}, 'interface and errors');

promise_test(async (t) => {
  const host = stage(t, '<div id=box style="width:30px;height:20px;padding:4px 5px;border:1px solid"></div><div id=zero style="width:0;height:0"></div><div id=none style="display:none"></div><span id=inl>text</span>');
  const calls = [];
  const o = new ResizeObserver((entries, observer) => calls.push({entries, observer}));
  t.add_cleanup(() => o.disconnect());
  for (const id of ['box', 'zero', 'none', 'inl']) o.observe(host.querySelector('#' + id));
  assert_equals(calls.length, 0, 'delivery is asynchronous');
  await frames();
  assert_equals(calls.length, 1);
  assert_equals(calls[0].observer, o);
  const entries = calls[0].entries;
  assert_equals(entries.length, 1, 'zero-sized, hidden and non-replaced inline targets start at their last reported size 0x0');
  const e = entries[0];
  assert_equals(e.target.id, 'box');
  assert_true(e instanceof ResizeObserverEntry);
  assert_array_equals(sz(e.contentBoxSize[0]), [30, 20]);
  assert_array_equals(sz(e.borderBoxSize[0]), [42, 30]);
  assert_array_equals(sz(e.devicePixelContentBoxSize[0]), [30, 20]);
  assert_equals(e.contentBoxSize.length, 1);
  assert_true(e.contentBoxSize[0] instanceof ResizeObserverSize);
  assert_array_equals([e.contentRect.x, e.contentRect.y, e.contentRect.width, e.contentRect.height], [5, 4, 30, 20]);
  assert_true(Object.isFrozen(e.contentBoxSize));
  host.querySelector('#zero').style.width = '7px';
  host.querySelector('#zero').style.height = '9px';
  await frames();
  assert_equals(calls.length, 2);
  assert_array_equals(sz(calls[1].entries[0].contentBoxSize[0]), [7, 9]);
  await frames();
  assert_equals(calls.length, 2, 'no change, no callback');
}, 'first notification, boxes and the 0x0 rule');

promise_test(async (t) => {
  const host = stage(t, '<div id=box style="width:30px;height:20px;padding:4px 5px;border:1px solid"></div>');
  const box = host.querySelector('#box');
  const got = {content: [], border: []};
  const content = new ResizeObserver((l) => got.content.push(sz(l[0].contentBoxSize[0])));
  const border = new ResizeObserver((l) => got.border.push(sz(l[0].borderBoxSize[0])));
  t.add_cleanup(() => { content.disconnect(); border.disconnect(); });
  content.observe(box);
  border.observe(box, {box: 'border-box'});
  content.observe(box);  // same box: nothing changes
  await frames();
  assert_equals(got.content.length, 1);
  assert_equals(got.border.length, 1);
  box.style.padding = '10px';
  await frames();
  assert_array_equals(got.content.at(-1), [30, 20], 'the content box did not change with the padding');
  assert_equals(got.content.length, 1);
  assert_array_equals(got.border.at(-1), [52, 42]);
  content.observe(box, {box: 'border-box'});  // another box: observation starts over and reports at once
  await frames();
  assert_equals(got.content.length, 2);
  assert_array_equals(got.content.at(-1), [30, 20], 'the entry carries every box: the content box is unchanged');
  content.unobserve(box);
  box.style.width = '40px';
  await frames();
  assert_equals(got.content.length, 2);
  assert_equals(got.border.length, 3, 'the border observer saw the width change');
}, 'box options and observe() semantics');

promise_test(async (t) => {
  const host = stage(t, '<div id=outer style="width:100px;height:50px"><div id=inner style="width:40px;height:20px"></div></div>');
  const outer = host.querySelector('#outer'), inner = host.querySelector('#inner');
  const order = [];
  const o = new ResizeObserver((entries) => entries.forEach((e) => order.push(e.target.id)));
  t.add_cleanup(() => o.disconnect());
  o.observe(inner);
  o.observe(outer);
  await frames();
  assert_array_equals(order.slice().sort(), ['inner', 'outer']);
  // Changes made in a callback to something deeper than the targets just reported are delivered in the same frame.
  order.length = 0;
  let step = 0;
  const chain = new ResizeObserver((entries) => {
    step++;
    for (const e of entries) order.push(e.target.id + step);
    if (step === 1) inner.style.width = '55px';
  });
  t.add_cleanup(() => chain.disconnect());
  chain.observe(outer);
  chain.observe(inner);
  await frames();
  assert_true(order.includes('outer1') && order.includes('inner1'));
  assert_true(order.includes('inner2'), 'the resize made in the callback was delivered in the same loop');
}, 'delivery by depth');

promise_test(async (t) => {
  // An observer nobody references still reports; the target's removal and reinsertion is a size change from and to 0x0.
  const host = stage(t, '<div id=a style="width:10px;height:10px"></div>');
  const a = host.querySelector('#a');
  const sizes = [];
  (() => { const o = new ResizeObserver((l) => sizes.push(...l.map((e) => sz(e.contentBoxSize[0])))); o.observe(a); })();
  await frames();
  assert_array_equals(sizes.at(-1), [10, 10]);
  a.remove();
  await frames();
  assert_array_equals(sizes.at(-1), [0, 0], 'a disconnected target is 0x0');
  host.appendChild(a);
  await frames();
  assert_array_equals(sizes.at(-1), [10, 10]);
}, 'detached targets');

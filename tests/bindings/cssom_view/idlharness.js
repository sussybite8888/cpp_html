// Port of the essentials of WPT css/cssom-view/idlharness.html for the members layout implements: Element, HTMLElement,
// Range and Document (CSSOM View §6, §7).
function attr(proto, name, writable) {
  const d = Object.getOwnPropertyDescriptor(proto, name);
  assert_true(d !== undefined, name + ' exists on the prototype');
  assert_equals(typeof d.get, 'function', name + ' getter');
  assert_equals(typeof d.set, writable ? 'function' : 'undefined', name + ' setter');
  assert_true(d.enumerable, name + ' enumerable');
  assert_true(d.configurable, name + ' configurable');
}
function op(proto, name, length) {
  const d = Object.getOwnPropertyDescriptor(proto, name);
  assert_true(d !== undefined, name + ' exists on the prototype');
  assert_equals(typeof d.value, 'function', name);
  assert_true(d.writable && d.configurable && d.enumerable, name + ' attributes');
  assert_equals(d.value.length, length, name + '.length');
}

test(() => {
  for (const n of ['scrollTop', 'scrollLeft']) attr(Element.prototype, n, true);
  for (const n of ['scrollWidth', 'scrollHeight', 'clientTop', 'clientLeft', 'clientWidth', 'clientHeight', 'currentCSSZoom'])
    attr(Element.prototype, n, false);
  op(Element.prototype, 'getClientRects', 0);
  op(Element.prototype, 'getBoundingClientRect', 0);
  op(Element.prototype, 'checkVisibility', 0);
  op(Element.prototype, 'scrollIntoView', 0);
  op(Element.prototype, 'scroll', 0);
  op(Element.prototype, 'scrollTo', 0);
  op(Element.prototype, 'scrollBy', 0);
}, 'Element members');

test(() => {
  for (const n of ['offsetParent', 'offsetTop', 'offsetLeft', 'offsetWidth', 'offsetHeight']) attr(HTMLElement.prototype, n, false);
}, 'HTMLElement members');

test(() => {
  op(Range.prototype, 'getClientRects', 0);
  op(Range.prototype, 'getBoundingClientRect', 0);
}, 'Range members');

test(() => {
  attr(Document.prototype, 'scrollingElement', false);
}, 'Document members');

test(() => {
  const e = document.createElement('div');
  assert_throws_js(TypeError, () => Element.prototype.getBoundingClientRect.call({}));
  assert_throws_js(TypeError, () => Object.getOwnPropertyDescriptor(Element.prototype, 'scrollTop').get.call({}));
  assert_throws_js(TypeError, () => Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'offsetWidth').get.call(e.style));
  assert_equals(typeof e.getBoundingClientRect().toJSON, 'function');
}, 'brand checks');

// Operations that return a promise report argument conversion errors by rejecting it (WebIDL §3.2.2).
promise_test(async (t) => {
  const e = document.createElement('div');
  await promise_rejects_js(t, TypeError, e.scrollIntoView({block: 'middle'}));
  await promise_rejects_js(t, TypeError, e.scrollTo({behavior: 'fast'}));
  await promise_rejects_js(t, TypeError, e.scroll({left: {valueOf() { throw new TypeError('x'); }}}));
}, 'conversion errors reject the promise');

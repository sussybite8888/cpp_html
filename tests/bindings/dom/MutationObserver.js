// Hand-ported from web-platform-tests/wpt dom/nodes/MutationObserver-childList.html, MutationObserver-attributes.html, MutationObserver-characterData.html, MutationObserver-takeRecords.html, MutationObserver-disconnect.html, MutationObserver-inner-outer.html, MutationObserver-document.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function records(target, init, mutate) {
  var seen = [];
  var mo = new MutationObserver(function() {});
  mo.observe(target, init);
  mutate();
  var taken = mo.takeRecords();
  mo.disconnect();
  return taken;
}

test(function() {
  assert_throws_js(TypeError, function() { new MutationObserver(); });
  assert_throws_js(TypeError, function() { new MutationObserver(5); });
  var mo = new MutationObserver(function() {});
  assert_throws_js(TypeError, function() { mo.observe(el(), {}); }, 'one of childList, attributes or characterData is required');
  assert_throws_js(TypeError, function() { mo.observe(el(), {attributes: false}); });
  assert_throws_js(TypeError, function() { mo.observe(el(), {attributeOldValue: true, attributes: false}); });
  assert_throws_js(TypeError, function() { mo.observe(el(), {characterDataOldValue: true, characterData: false}); });
  assert_throws_js(TypeError, function() { mo.observe(el(), {attributeFilter: ['a'], attributes: false}); });
  assert_throws_js(TypeError, function() { mo.observe(null, {childList: true}); });
  mo.observe(el(), {attributeFilter: ['a']});
  mo.observe(el(), {attributeOldValue: true});
  assert_array_equals(mo.takeRecords(), []);
}, 'MutationObserver constructor and observe argument checks');

test(function() {
  var p = el(), a = el('a'), b = el('b');
  var r = records(p, {childList: true}, function() { p.appendChild(a); p.insertBefore(b, a); p.removeChild(a); });
  assert_equals(r.length, 3);
  assert_true(r[0] instanceof MutationRecord);
  assert_equals(r[0].type, 'childList'); assert_equals(r[0].target, p);
  assert_equals(r[0].addedNodes.length, 1); assert_equals(r[0].addedNodes[0], a); assert_equals(r[0].removedNodes.length, 0);
  assert_equals(r[0].previousSibling, null); assert_equals(r[0].nextSibling, null);
  assert_equals(r[1].addedNodes[0], b); assert_equals(r[1].nextSibling, a);
  assert_equals(r[2].removedNodes[0], a); assert_equals(r[2].previousSibling, b);
  assert_equals(r[0].attributeName, null); assert_equals(r[0].attributeNamespace, null); assert_equals(r[0].oldValue, null);
  assert_true(r[0].addedNodes instanceof NodeList);
}, 'childList records');

test(function() {
  var p = el(), c = el('c'); p.appendChild(c);
  var r = records(p, {childList: true}, function() { c.appendChild(el('deep')); });
  assert_equals(r.length, 0, 'subtree is not observed by default');
  r = records(p, {childList: true, subtree: true}, function() { c.appendChild(el('deep')); });
  assert_equals(r.length, 1); assert_equals(r[0].target, c);
  var f = document.createDocumentFragment(); f.append(el('x'), el('y'));
  r = records(p, {childList: true}, function() { p.appendChild(f); });
  assert_equals(r.length, 1); assert_equals(r[0].addedNodes.length, 2, 'a fragment insertion is one record');
  r = records(p, {childList: true}, function() { p.textContent = 'replaced'; });
  assert_equals(r.length, 1); assert_equals(r[0].removedNodes.length, 3); assert_equals(r[0].addedNodes.length, 1);
}, 'subtree, fragments and replace-all');

test(function() {
  var e = el(); e.setAttribute('a', '1');
  var r = records(e, {attributes: true}, function() { e.setAttribute('a', '2'); e.setAttribute('b', 'x'); e.removeAttribute('a'); });
  assert_equals(r.length, 3);
  assert_equals(r[0].type, 'attributes'); assert_equals(r[0].attributeName, 'a'); assert_equals(r[0].oldValue, null);
  assert_equals(r[0].attributeNamespace, null);
  r = records(e, {attributes: true, attributeOldValue: true}, function() { e.setAttribute('b', 'y'); e.removeAttribute('b'); });
  assert_equals(r[0].oldValue, 'x'); assert_equals(r[1].oldValue, 'y');
  r = records(e, {attributeFilter: ['keep']}, function() { e.setAttribute('keep', '1'); e.setAttribute('skip', '1'); });
  assert_equals(r.length, 1); assert_equals(r[0].attributeName, 'keep');
  r = records(e, {attributes: true}, function() { e.setAttributeNS('urn:q', 'q:z', '1'); });
  assert_equals(r[0].attributeNamespace, 'urn:q'); assert_equals(r[0].attributeName, 'z');
  r = records(e, {attributes: true}, function() { e.setAttribute('same', 'v'); e.setAttribute('same', 'v'); });
  assert_equals(r.length, 2, 'setting an equal value still queues a record');
  r = records(e, {attributes: true}, function() { e.classList.add('c1'); });
  assert_equals(r[0].attributeName, 'class');
  r = records(e, {attributes: true}, function() { e.toggleAttribute('t'); });
  assert_equals(r.length, 1);
}, 'attribute records');

test(function() {
  var t = document.createTextNode('abc');
  var r = records(t, {characterData: true, characterDataOldValue: true}, function() { t.data = 'xyz'; t.appendData('!'); t.deleteData(0, 1); });
  assert_equals(r.length, 3);
  assert_equals(r[0].type, 'characterData'); assert_equals(r[0].oldValue, 'abc'); assert_equals(r[0].target, t);
  assert_equals(r[1].oldValue, 'xyz'); assert_equals(r[2].oldValue, 'xyz!');
  r = records(t, {characterData: true}, function() { t.data = 'q'; });
  assert_equals(r[0].oldValue, null);
  var p = el(); p.appendChild(t);
  r = records(p, {characterData: true, subtree: true}, function() { t.data = 'sub'; });
  assert_equals(r.length, 1);
}, 'characterData records');

async_test(function(t) {
  var p = el(), calls = 0;
  var mo = new MutationObserver(function(recs, obs) {
    var self = this;
    t.step(function() {
      calls++;
      assert_equals(obs, mo);
      assert_equals(self, mo, 'this is the observer');
      assert_equals(recs.length, 2);
      assert_equals(mo.takeRecords().length, 0, 'the queue was emptied before the callback');
    });
    t.done();
  });
  mo.observe(p, {childList: true});
  p.appendChild(el('a')); p.appendChild(el('b'));
  assert_equals(calls, 0, 'delivery is a microtask');
}, 'Callback delivery is asynchronous, once per microtask checkpoint');

async_test(function(t) {
  var a = el(), b = el(), order = [];
  var mo1 = new MutationObserver(t.step_func(function() { order.push('mo1'); }));
  var mo2 = new MutationObserver(t.step_func(function() { order.push('mo2'); assert_array_equals(order, ['mo1', 'mo2']); t.done(); }));
  mo2.observe(a, {attributes: true}); mo1.observe(a, {attributes: true});
  a.setAttribute('x', '1');
}, 'Observers are notified in creation order');

test(function() {
  var p = el(); var mo = new MutationObserver(function() { throw new Error('should not be delivered'); });
  mo.observe(p, {childList: true});
  p.appendChild(el());
  mo.disconnect();
  assert_array_equals(mo.takeRecords(), [], 'disconnect discards the queue');
  p.appendChild(el());
  assert_equals(mo.takeRecords().length, 0, 'and stops observing');
  mo.observe(p, {childList: true});
  mo.observe(p, {attributes: true});
  p.setAttribute('a', 'b'); p.appendChild(el());
  assert_equals(mo.takeRecords().length, 1, 'observing the same node again replaces the options (only attributes now)');
  mo.disconnect();
}, 'disconnect and takeRecords');

test(function() {
  var p = el(), c = el('c'); p.appendChild(c);
  var mo = new MutationObserver(function() {});
  mo.observe(c, {attributes: true});
  p.removeChild(c);
  c.setAttribute('x', '1');
  var r = mo.takeRecords();
  assert_equals(r.length, 1, 'observation continues for the removed node itself');
  mo.disconnect();
  var sub = new MutationObserver(function() {});
  sub.observe(p, {attributes: true, subtree: true});
  var c2 = el('c2'); p.appendChild(c2);
  p.removeChild(c2);
  c2.setAttribute('x', '1');
  assert_equals(sub.takeRecords().length, 1, 'a transient registered observer follows the removed subtree until the next delivery');
  sub.disconnect();
}, 'Removed nodes and transient registered observers');

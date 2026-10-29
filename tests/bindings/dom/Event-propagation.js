// Hand-ported from web-platform-tests/wpt dom/events/Event-dispatch-bubbles-true.html, Event-dispatch-bubbles-false.html, Event-dispatch-order.html, Event-propagation.html, Event-stopPropagation-cancel-bubbling.html, Event-dispatch-handlers-changed.html, Event-dispatch-detached-input-and-change.html, EventListener-handleEvent.html, Event-dispatch-target-moved.html, Event-dispatch-omitted-capture.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function tree() {
  var root = el('root'), mid = el('mid'), leaf = el('leaf');
  root.appendChild(mid); mid.appendChild(leaf);
  return {root: root, mid: mid, leaf: leaf};
}

test(function() {
  var t = tree(), log = [];
  ['root', 'mid', 'leaf'].forEach(function(n) {
    var node = t[n];
    node.addEventListener('x', function(e) { log.push(n + ':capture:' + e.eventPhase); }, true);
    node.addEventListener('x', function(e) { log.push(n + ':bubble:' + e.eventPhase); }, false);
  });
  t.leaf.dispatchEvent(new Event('x', {bubbles: true}));
  assert_array_equals(log, ['root:capture:1', 'mid:capture:1', 'leaf:capture:2', 'leaf:bubble:2', 'mid:bubble:3', 'root:bubble:3']);
}, 'Capture runs root to target, bubbling target to root');

test(function() {
  var t = tree(), log = [];
  ['root', 'mid', 'leaf'].forEach(function(n) {
    t[n].addEventListener('x', function() { log.push(n + ':capture'); }, true);
    t[n].addEventListener('x', function() { log.push(n + ':bubble'); }, false);
  });
  t.leaf.dispatchEvent(new Event('x'));
  assert_array_equals(log, ['root:capture', 'mid:capture', 'leaf:capture', 'leaf:bubble'], 'a non-bubbling event skips the bubble phase except at the target');
}, 'Non-bubbling event');

test(function() {
  var t = tree(), log = [];
  t.leaf.addEventListener('x', function() { log.push('leaf-bubble'); });
  t.leaf.addEventListener('x', function() { log.push('leaf-capture'); }, true);
  t.leaf.dispatchEvent(new Event('x'));
  assert_array_equals(log, ['leaf-capture', 'leaf-bubble'], 'at the target capture listeners run first (Chrome 89+ / DOM spec)');
}, 'Listener order at the target');

test(function() {
  var t = tree(), log = [];
  t.root.addEventListener('x', function(e) { log.push('root'); }, false);
  t.mid.addEventListener('x', function(e) { log.push('mid'); e.stopPropagation(); }, false);
  t.mid.addEventListener('x', function(e) { log.push('mid2'); }, false);
  t.leaf.dispatchEvent(new Event('x', {bubbles: true}));
  assert_array_equals(log, ['mid', 'mid2'], 'stopPropagation lets the current target finish');
  log = [];
  t.root.addEventListener('y', function(e) { log.push('rootcap'); e.stopPropagation(); }, true);
  t.leaf.addEventListener('y', function() { log.push('leaf'); });
  t.leaf.dispatchEvent(new Event('y', {bubbles: true}));
  assert_array_equals(log, ['rootcap']);
  var e = new Event('z', {bubbles: true});
  e.cancelBubble = true;
  var hit = false;
  t.leaf.addEventListener('z', function() { hit = true; });
  t.leaf.dispatchEvent(e);
  assert_false(hit, 'the stop propagation flag is cleared when dispatch starts? no: it stays set, so nothing runs');
}, 'stopPropagation and cancelBubble');

test(function() {
  var t = tree();
  var seen = {};
  t.root.addEventListener('x', function(e) { seen.root = [e.target === t.leaf, e.currentTarget === t.root, this === t.root]; }, true);
  t.leaf.dispatchEvent(new Event('x'));
  assert_array_equals(seen.root, [true, true, true]);
}, 'target and currentTarget in capture');

test(function() {
  var t = tree(), log = [];
  var ev = new Event('x', {bubbles: true});
  t.leaf.addEventListener('x', function() { t.mid.removeChild(t.leaf); log.push('leaf'); });
  t.mid.addEventListener('x', function() { log.push('mid'); });
  t.leaf.dispatchEvent(ev);
  assert_array_equals(log, ['leaf', 'mid'], 'the event path is computed before dispatch');
  assert_equals(t.leaf.parentNode, null);
}, 'The event path is fixed when dispatch starts');

test(function() {
  var t = tree(), log = [];
  ['root', 'mid', 'leaf'].forEach(function(n) {
    t[n].addEventListener('x', function(e) { log.push(n + e.composedPath().map(function(p) { return p.localName; }).join('>')); });
  });
  t.leaf.dispatchEvent(new Event('x', {bubbles: true}));
  assert_array_equals(log, ['leafleaf>mid>root', 'midleaf>mid>root', 'rootleaf>mid>root']);
  var ev = new Event('x'); t.leaf.dispatchEvent(ev);
  assert_equals(ev.composedPath().length, 0, 'composedPath is empty after dispatch');
}, 'composedPath during dispatch');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'r');
  var e = doc.createElementNS('urn:x', 'c');
  doc.documentElement.appendChild(e);
  var path;
  doc.addEventListener('x', function(ev) { path = ev.composedPath(); });
  e.dispatchEvent(new Event('x', {bubbles: true}));
  assert_equals(path.length, 3);
  assert_equals(path[2], doc);
}, 'Documents are part of the event path of connected nodes');

test(function() {
  var t = tree(), n = 0;
  t.leaf.addEventListener('x', function() { n++; t.leaf.dispatchEvent(new Event('y')); });
  t.leaf.addEventListener('y', function() { n += 10; });
  t.leaf.dispatchEvent(new Event('x'));
  assert_equals(n, 11, 'nested dispatch of another event');
}, 'Re-entrant dispatch');

test(function() {
  var t = tree(), log = [];
  var ev = new Event('x', {bubbles: true});
  t.mid.addEventListener('x', function(e) { log.push([e.eventPhase, e.target === t.leaf]); });
  t.leaf.dispatchEvent(ev);
  t.leaf.dispatchEvent(ev);
  assert_equals(log.length, 2, 'an event can be dispatched again after dispatch finished');
  assert_equals(log[1][0], Event.BUBBLING_PHASE);
}, 'Redispatching an event');

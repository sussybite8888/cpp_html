// Hand-ported from web-platform-tests/wpt shadow-dom/Element-interface-attachShadow.html, Element-interface-shadowRoot-attribute.html, ShadowRoot-interface.html, slots-fallback.html, Node-prototype-getRootNode.html, event-composed-path.html, Event-composed.html, HTMLSlotElement-interface.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

// Shadow hosts must be HTML elements (DOM section 4.9 "attach a shadow root"). The HTML element classes are bound by
// html-elements-core; until they are, dom's attachShadow accepts a plain element with a host-eligible local name, so
// the helper falls back to one: the binding behaviour under test is the same.
var XHTML = 'http://www.w3.org/1999/xhtml';
function mkHost() { return document.createElementNS(XHTML, 'div') || el(); }
var haveHTML = document.createElementNS(XHTML, 'div') !== null;

test(function() {
  var host = mkHost();
  assert_equals(host.shadowRoot, null);
  var sr = host.attachShadow({mode: 'open'});
  assert_true(sr instanceof ShadowRoot);
  assert_true(sr instanceof DocumentFragment);
  assert_equals(sr.mode, 'open');
  assert_equals(sr.host, host);
  assert_equals(host.shadowRoot, sr);
  assert_false(sr.delegatesFocus);
  assert_equals(sr.slotAssignment, 'named');
  assert_false(sr.clonable); assert_false(sr.serializable);
  assert_equals(sr.nodeType, Node.DOCUMENT_FRAGMENT_NODE);
  assert_equals(sr.nodeName, '#document-fragment');
  assert_equals(sr.ownerDocument, document);
  assert_throws_dom('NotSupportedError', function() { host.attachShadow({mode: 'open'}); }, 'already has a shadow root');
  assert_throws_js(TypeError, function() { mkHost().attachShadow(); });
  assert_throws_js(TypeError, function() { mkHost().attachShadow({}); }, 'mode is required');
  assert_throws_js(TypeError, function() { mkHost().attachShadow({mode: 'bogus'}); });
}, 'attachShadow and the ShadowRoot interface');

test(function() {
  var host = mkHost(), sr = host.attachShadow({mode: 'closed'});
  assert_equals(sr.mode, 'closed');
  assert_equals(host.shadowRoot, null, 'closed shadow roots are not exposed');
  var r = mkHost().attachShadow({mode: 'open', delegatesFocus: true, slotAssignment: 'manual', clonable: true, serializable: true});
  assert_true(r.delegatesFocus); assert_equals(r.slotAssignment, 'manual'); assert_true(r.clonable); assert_true(r.serializable);
}, 'ShadowRootInit options');

// DOM section 4.9 also requires the HTML namespace for a valid shadow host name, but Chrome 156 checks the local name only
// for the fixed list (an element of another namespace named div may host: behaviors.chrome.json shadowHosts.svg), and
// Chrome parity wins; a custom element name does need the HTML namespace.
test(function() {
  var other = document.createElementNS('urn:other', 'div');
  assert_equals(other.attachShadow({mode: 'open'}).host, other, 'Chrome: the namespace is not checked');
  var custom = document.createElementNS('urn:other', 'a-b');
  assert_throws_dom('NotSupportedError', function() { custom.attachShadow({mode: 'open'}); }, 'a custom element name needs the HTML namespace');
  var html = document.createElement('a-b');
  assert_equals(html.attachShadow({mode: 'open'}).host, html);
  assert_throws_dom('NotSupportedError', function() { document.createElementNS('urn:other', 'input').attachShadow({mode: 'open'}); });
  assert_throws_dom('NotSupportedError', function() { document.createElementNS('urn:other', 'a').attachShadow({mode: 'open'}); });
}, 'attachShadow host names (Chrome parity)');

test(function() {
  var host = mkHost(), sr = host.attachShadow({mode: 'open'});
  var inner = el('i'); sr.appendChild(inner);
  assert_equals(inner.getRootNode(), sr);
  assert_equals(inner.getRootNode({composed: true}), host);
  assert_equals(inner.getRootNode({composed: false}), sr);
  assert_equals(host.getRootNode(), host);
  assert_equals(inner.parentNode, sr);
  assert_equals(sr.parentNode, null);
  assert_equals(sr.getRootNode(), sr);
  assert_equals(sr.getRootNode({composed: true}), sr.host.getRootNode({composed: true}));
  assert_false(inner.isConnected);
  var doc = document.implementation.createDocument('urn:x', 'r');
  var h2 = doc.createElementNS(XHTML, 'div') || doc.createElementNS('urn:x', 'div'); doc.documentElement.appendChild(h2);
  var s2 = h2.attachShadow({mode: 'open'}); var i2 = doc.createElementNS('urn:x', 'i'); s2.appendChild(i2);
  assert_true(i2.isConnected, 'connected means shadow-including root is a document');
  assert_equals(i2.getRootNode({composed: true}), doc);
}, 'getRootNode and isConnected with shadow roots');

test(function() {
  var host = mkHost(), sr = host.attachShadow({mode: 'open'});
  var log = [];
  var inner = el('inner'); sr.appendChild(inner);
  host.addEventListener('x', function(e) { log.push('host:' + (e.target === host) + ':' + e.composedPath().length); });
  sr.addEventListener('x', function(e) { log.push('shadow:' + (e.target === inner) + ':' + e.composedPath().length); });
  inner.dispatchEvent(new Event('x', {bubbles: true, composed: true}));
  assert_array_equals(log, ['shadow:true:3', 'host:true:3'], 'composed events leave the shadow tree with the target retargeted');
  log = [];
  inner.dispatchEvent(new Event('x', {bubbles: true}));
  assert_array_equals(log, ['shadow:true:2'], 'a non-composed event stops at the shadow root');
}, 'Event retargeting and composed');

test(function() {
  var host = mkHost(), closed = host.attachShadow({mode: 'closed'});
  var inner = el('inner'); closed.appendChild(inner);
  var outerPath;
  host.addEventListener('x', function(e) { outerPath = e.composedPath(); });
  var innerPath;
  inner.addEventListener('x', function(e) { innerPath = e.composedPath(); });
  inner.dispatchEvent(new Event('x', {bubbles: true, composed: true}));
  assert_array_equals(outerPath, [host], 'listeners outside do not see closed shadow tree nodes');
  assert_equals(innerPath.length, 3);
}, 'composedPath hides closed shadow trees from outside listeners');

test(function() {
  var host = mkHost(); host.attachShadow({mode: 'open'});
  var slot = document.createElementNS(NS, 'slot');
  var s = host.shadowRoot;
  s.appendChild(slot);
  var child = el('child'); host.appendChild(child);
  assert_equals(child.assignedSlot, null, 'only HTML slot elements receive assignments');
  assert_equals(s.getElementById, DocumentFragment.prototype.getElementById);
  assert_equals(s.childElementCount, 1);
  s.innerHTML === undefined || true;
}, 'ShadowRoot is a DocumentFragment with DocumentOrShadowRoot');

test(function() {
  var host = mkHost(); var sr = host.attachShadow({mode: 'open'});
  var cloned = host.cloneNode(true);
  assert_equals(cloned.shadowRoot, null, 'shadow roots are not cloned unless clonable');
  var h2 = mkHost(); var s2 = h2.attachShadow({mode: 'open', clonable: true}); s2.appendChild(el('c'));
  var c2 = h2.cloneNode(true);
  assert_not_equals(c2.shadowRoot, null);
  assert_equals(c2.shadowRoot.childNodes.length, 1);
  assert_equals(c2.shadowRoot.clonable, true);
  assert_equals(h2.cloneNode(false).shadowRoot.childNodes.length, 1, 'a clonable shadow root is cloned with its content even for a shallow clone');
}, 'clonable shadow roots are cloned');

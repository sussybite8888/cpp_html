// Behaviours of the html-elements-core elements through the JS bindings: metadata, URL decomposition, tables, event
// handlers, document members (HTML §4.1-§4.9, §8.1.8, §3.1).
var XHTML = 'http://www.w3.org/1999/xhtml';

test(function() {
  assert_true(document.body instanceof HTMLBodyElement);
  assert_true(document.documentElement instanceof HTMLHtmlElement);
  assert_true(document.head instanceof HTMLHeadElement);
  var classes = {a: 'HTMLAnchorElement', abbr: 'HTMLElement', body: 'HTMLBodyElement', br: 'HTMLBRElement', col: 'HTMLTableColElement',
    colgroup: 'HTMLTableColElement', data: 'HTMLDataElement', del: 'HTMLModElement', div: 'HTMLDivElement', dl: 'HTMLDListElement',
    font: 'HTMLFontElement', frameset: 'HTMLFrameSetElement', h3: 'HTMLHeadingElement', hr: 'HTMLHRElement', ins: 'HTMLModElement',
    li: 'HTMLLIElement', link: 'HTMLLinkElement', listing: 'HTMLPreElement', marquee: 'HTMLMarqueeElement', menu: 'HTMLMenuElement',
    meta: 'HTMLMetaElement', ol: 'HTMLOListElement', p: 'HTMLParagraphElement', q: 'HTMLQuoteElement', blockquote: 'HTMLQuoteElement',
    span: 'HTMLSpanElement', style: 'HTMLStyleElement', table: 'HTMLTableElement', tbody: 'HTMLTableSectionElement',
    td: 'HTMLTableCellElement', th: 'HTMLTableCellElement', time: 'HTMLTimeElement', title: 'HTMLTitleElement', tr: 'HTMLTableRowElement',
    ul: 'HTMLUListElement', caption: 'HTMLTableCaptionElement', base: 'HTMLBaseElement', dir: 'HTMLDirectoryElement', param: 'HTMLParamElement',
    section: 'HTMLElement', nonexistent: 'HTMLUnknownElement'};
  Object.keys(classes).forEach(function(tag) {
    var e = document.createElement(tag);
    assert_true(e instanceof window[classes[tag]], tag + ' is ' + classes[tag]);
    assert_true(e instanceof HTMLElement, tag + ' is an HTMLElement');
    if (classes[tag] !== 'HTMLElement') assert_equals(Object.getPrototypeOf(e), window[classes[tag]].prototype, tag + ' prototype');
  });
}, 'tags map to their interfaces');

test(function() {
  var t = document.createElement('title');
  assert_equals(t.text, ''); t.text = 'a b'; assert_equals(t.textContent, 'a b');
  document.head.appendChild(t);
  assert_equals(document.title, 'a b');
  document.title = '  spaced \n out  '; assert_equals(document.title, 'spaced out');
  assert_equals(t.text, '  spaced \n out  ');
  t.remove();
  var first = document.createElement('title'); first.text = 'one';
  document.head.appendChild(first);
  var second = document.createElement('title'); second.text = 'two';
  document.head.appendChild(second);
  assert_equals(document.title, 'one', 'the first title element in tree order');
  first.remove(); second.remove();
}, 'title element and document.title');

test(function() {
  var b = document.createElement('base');
  assert_equals(b.href, document.URL, 'no href: the document URL');
  b.href = 'http://example.test/base/dir/';
  assert_equals(b.href, 'http://example.test/base/dir/');
  document.head.appendChild(b);
  var a = document.createElement('a'); a.setAttribute('href', 'rel/x.html');
  assert_equals(a.href, 'http://example.test/base/dir/rel/x.html', 'resolved against the <base>');
  assert_equals(document.baseURI, 'http://example.test/base/dir/');
  b.remove();
  assert_equals(document.baseURI, document.URL);
  var second = document.createElement('base'); second.setAttribute('href', 'http://second.test/');
  var first = document.createElement('base'); first.setAttribute('href', 'http://first.test/');
  document.head.appendChild(first); document.head.appendChild(second);
  assert_equals(document.baseURI, 'http://first.test/', 'the first base element with an href');
  first.remove(); second.remove();
}, 'base element sets the document base URL');

test(function() {
  var a = document.createElement('a');
  a.href = 'https://user:pass@example.test:8080/a/b?q=1#frag';
  assert_equals(a.protocol, 'https:'); assert_equals(a.username, 'user'); assert_equals(a.password, 'pass');
  assert_equals(a.host, 'example.test:8080'); assert_equals(a.hostname, 'example.test'); assert_equals(a.port, '8080');
  assert_equals(a.pathname, '/a/b'); assert_equals(a.search, '?q=1'); assert_equals(a.hash, '#frag');
  assert_equals(a.origin, 'https://example.test:8080');
  a.pathname = '/c d'; a.search = 'x y'; a.hash = ''; a.port = '';
  assert_equals(a.href, 'https://user:pass@example.test/c%20d?x%20y');
  assert_equals(String(a), a.href, 'stringifier');
  assert_equals(a.getAttribute('href'), 'https://user:pass@example.test/c%20d?x%20y');
  a.removeAttribute('href');
  assert_equals(a.href, ''); assert_equals(a.protocol, ':'); assert_equals(a.pathname, '');
  a.text = 'link text'; assert_equals(a.textContent, 'link text');
  a.rel = 'noopener'; assert_equals(a.getAttribute('rel'), 'noopener');
}, 'anchor URL decomposition');

test(function() {
  var q = document.createElement('blockquote'); q.setAttribute('cite', 'src.html');
  assert_equals(q.cite, 'http://example.test/src.html'.replace('http://example.test/', document.baseURI.replace(/[^\/]*$/, '')));
  q.cite = 'other'; assert_equals(q.getAttribute('cite'), 'other');
  var l = document.createElement('link'); assert_equals(l.href, ''); l.href = 'x.css';
  assert_equals(l.href, document.baseURI.replace(/[^\/]*$/, '') + 'x.css');
  var bad = document.createElement('link'); bad.setAttribute('href', 'http://[bad'); assert_equals(bad.href, 'http://[bad');
}, '[ReflectURL] attributes resolve against the base URL');

// --- tables ------------------------------------------------------------------------------------------------------------

test(function() {
  var t = document.createElement('table');
  assert_equals(t.caption, null); assert_equals(t.tHead, null); assert_equals(t.tFoot, null);
  var cap = t.createCaption(); assert_equals(t.caption, cap); assert_equals(t.createCaption(), cap);
  var foot = t.createTFoot(); var body = t.createTBody(); var head = t.createTHead();
  assert_array_equals(Array.prototype.map.call(t.children, function(c) { return c.localName; }), ['caption', 'thead', 'tfoot', 'tbody']);
  assert_equals(t.tHead, head); assert_equals(t.tFoot, foot);
  assert_equals(t.tBodies.length, 1); assert_equals(t.tBodies[0], body); assert_equals(t.tBodies, t.tBodies);
  assert_throws_dom('HierarchyRequestError', function() { t.tHead = body; });
  assert_throws_dom('HierarchyRequestError', function() { t.tFoot = head; });
  var other = document.createElement('thead'); t.tHead = other; assert_equals(t.tHead, other); assert_equals(head.parentNode, null);
  var cap2 = document.createElement('caption'); t.caption = cap2; assert_equals(t.caption, cap2); assert_equals(cap.parentNode, null);
  t.caption = null; assert_equals(t.caption, null);
  t.deleteTHead(); t.deleteTFoot(); t.deleteCaption();
  assert_equals(t.children.length, 1);
}, 'HTMLTableElement sections');

test(function() {
  var t = document.createElement('table');
  var r0 = t.insertRow();
  assert_equals(r0.parentNode.localName, 'tbody', 'a tbody is created');
  var r1 = t.insertRow(-1), r2 = t.insertRow(0);
  assert_equals(t.rows.length, 3); assert_equals(t.rows[0], r2); assert_equals(t.rows[2], r1);
  assert_equals(r1.rowIndex, 2); assert_equals(r1.sectionRowIndex, 2);
  assert_throws_dom('IndexSizeError', function() { t.insertRow(4); });
  assert_throws_dom('IndexSizeError', function() { t.insertRow(-2); });
  assert_throws_dom('IndexSizeError', function() { t.deleteRow(3); });
  t.deleteRow(-1); assert_equals(t.rows.length, 2); assert_equals(r1.parentNode, null);
  t.deleteRow(0); t.deleteRow(0); assert_equals(t.rows.length, 0);
  t.deleteRow(-1);
  var c = r0.insertCell(); var d = r0.insertCell(-1); var e = r0.insertCell(0);
  assert_true(c instanceof HTMLTableCellElement);
  assert_equals(r0.cells.length, 3); assert_equals(e.cellIndex, 0); assert_equals(c.cellIndex, 1); assert_equals(d.cellIndex, 2);
  assert_equals(r0.rowIndex, -1);
  assert_throws_dom('IndexSizeError', function() { r0.deleteCell(3); });
  r0.deleteCell(-1); assert_equals(r0.cells.length, 2); assert_equals(d.cellIndex, -1);
  var section = document.createElement('tbody'); var sr = section.insertRow(); section.insertRow(0);
  assert_equals(section.rows.length, 2); assert_equals(sr.sectionRowIndex, 1);
  assert_throws_dom('IndexSizeError', function() { section.insertRow(3); });
}, 'insertRow, deleteRow, insertCell, deleteCell and indexes');

test(function() {
  var host = document.createElement('div');
  host.innerHTML = '<table><tfoot><tr id=f></tr></tfoot><tbody><tr id=b></tr></tbody><thead><tr id=h></tr></thead></table>';
  var rows = ['h', 'b', 'f'].map(function(id) { return host.querySelector ? host.querySelector('#' + id) : null; });
  if (rows[0]) {
    assert_equals(rows[0].rowIndex, 0, 'thead first'); assert_equals(rows[1].rowIndex, 1); assert_equals(rows[2].rowIndex, 2, 'tfoot last');
  } else {
    var table = host.firstChild;
    assert_equals(table.tHead.rows[0].rowIndex, 0); assert_equals(table.tFoot.rows[0].rowIndex, 2);
  }
}, 'rowIndex orders the head, the bodies and the foot');

// --- event handlers -----------------------------------------------------------------------------------------------------

test(function() {
  var d = document.createElement('div'), log = [];
  d.onclick = function() { log.push('handler'); };
  d.addEventListener('click', function() { log.push('listener'); });
  d.dispatchEvent(new Event('click'));
  var first = d.onclick;
  d.onclick = function() { log.push('replaced'); };
  d.dispatchEvent(new Event('click'));
  assert_array_equals(log, ['handler', 'listener', 'replaced', 'listener'], 'replacing the handler keeps its place');
  assert_not_equals(d.onclick, first);
  d.onclick = null; assert_equals(d.onclick, null);
  d.onclick = 5; assert_equals(d.onclick, null, 'non-callables are null');
  d.dispatchEvent(new Event('click'));
  assert_equals(log.length, 5);
}, 'event handler IDL attributes');

test(function() {
  var d = document.createElement('div'); window.__fired = 0;
  d.setAttribute('onclick', 'window.__fired++');
  d.dispatchEvent(new Event('click'));
  assert_equals(window.__fired, 1);
  d.removeAttribute('onclick');
  d.dispatchEvent(new Event('click'));
  assert_equals(window.__fired, 1);
  d.setAttribute('onfoo', 'window.__fired = 100');
  d.dispatchEvent(new Event('foo'));
  assert_equals(window.__fired, 1, 'onfoo is not an event handler content attribute');
  d.setAttribute('onerror', 'window.__fired += 10');
  d.dispatchEvent(new Event('error'));
  assert_equals(window.__fired, 11);
}, 'event handler content attributes');

test_skip_until('bindings-generator', function() {
  var d = document.createElement('div');
  d.setAttribute('onclick', 'return 1');
  assert_equals(typeof d.onclick, 'function', 'the getter compiles the content attribute handler');
}, 'the IDL getter returns the compiled content attribute handler');

test(function() {
  var calls = [];
  document.body.onresize = function() { calls.push('resize'); };
  window.dispatchEvent(new Event('resize'));
  assert_array_equals(calls, ['resize'], 'body.onresize is the window handler');
  document.body.onclick = function() { calls.push('click'); };
  window.dispatchEvent(new Event('click'));
  assert_array_equals(calls, ['resize'], 'body.onclick stays on the body');
  document.body.dispatchEvent(new Event('click'));
  assert_array_equals(calls, ['resize', 'click']);
  document.body.onresize = null;
  window.dispatchEvent(new Event('resize'));
  assert_equals(calls.length, 2);
  var fs = document.createElement('frameset'); fs.onunload = function() { calls.push('unload'); };
  window.dispatchEvent(new Event('unload'));
  assert_equals(calls[2], 'unload');
  fs.onunload = null;
  document.body.onclick = null;
}, 'body and frameset handlers reflect onto the window');

// --- document members ---------------------------------------------------------------------------------------------------------

test(function() {
  document.body.setAttribute('text', 'red');
  assert_equals(document.fgColor, 'red');
  document.linkColor = 'blue'; assert_equals(document.body.getAttribute('link'), 'blue');
  document.bgColor = '#abc'; assert_equals(document.body.getAttribute('bgcolor'), '#abc');
  assert_equals(document.vlinkColor, ''); assert_equals(document.alinkColor, '');
  ['text', 'link', 'bgcolor'].forEach(function(a) { document.body.removeAttribute(a); });
  document.clear(); document.captureEvents(); document.releaseEvents();
  assert_equals(document.forms.length, 0); assert_equals(document.images.length, 0); assert_equals(document.links.length, 0);
  assert_equals(document.anchors.length, 0);
  var a = document.createElement('a'); a.href = 'http://x.test/'; a.name = 'n'; document.body.appendChild(a);
  assert_equals(document.links.length, 1); assert_equals(document.anchors.length, 1);
  a.remove();
  assert_equals(document.getElementsByName('nothing').length, 0);
  assert_equals(document.readyState === 'loading' || document.readyState === 'interactive' || document.readyState === 'complete', true);
  assert_equals(document.visibilityState, 'visible'); assert_equals(document.hidden, false);
  assert_equals(typeof document.lastModified, 'string');
  var seen = 0; document.onreadystatechange = function() { seen++; };
  assert_equals(typeof document.onreadystatechange, 'function');
  document.onreadystatechange = null;
  document.body = document.body;
  var other = document.createElement('div');
  assert_throws_dom('HierarchyRequestError', function() { document.body = other; });
}, 'document members');

test(function() {
  // file: pages: cookies read as "" and writes are ignored, as in Chrome; data:/about:blank would throw.
  if (document.URL.indexOf('http') === 0) return;
  if (document.URL.indexOf('file:') === 0) {
    assert_equals(document.cookie, '');
    document.cookie = 'a=1';
    assert_equals(document.cookie, '');
  } else {
    assert_throws_dom('SecurityError', function() { return document.cookie; });
    assert_throws_dom('SecurityError', function() { document.cookie = 'a=1'; });
  }
  assert_equals(document.domain, '');
}, 'document.cookie and domain for an opaque origin');

test_skip_until('bindings-dom', function() {
  var d = document.createElement('div');
  d.setAttribute('data-foo-bar', 'v'); assert_equals(d.dataset.fooBar, 'v');
}, 'dataset (DOMStringMap needs a C++ class mapping in dom/manifests/nodes.json)');

// --- innerText ------------------------------------------------------------------------------------------------------------------

test(function() {
  var d = document.createElement('div');
  d.innerText = 'a\nb\r\nc';
  assert_equals(d.childNodes.length, 5); assert_equals(d.childNodes[1].localName, 'br');
  assert_equals(d.textContent, 'abc');
  d.innerText = ''; assert_equals(d.childNodes.length, 0);
  d.innerText = null; assert_equals(d.childNodes.length, 0, 'null is the empty string');
  var parent = document.createElement('div'); parent.appendChild(d);
  d.outerText = 'x\ny';
  assert_equals(parent.childNodes.length, 3); assert_equals(parent.textContent, 'xy');
  parent.appendChild(document.createTextNode('tail'));
  assert_throws_dom('NoModificationAllowedError', function() { document.createElement('div').outerText = 'z'; });
  assert_equals(parent.innerText, parent.textContent, 'not rendered: the text content');
}, 'innerText and outerText');

// --- stylesheets and load events ---------------------------------------------------------------------------------------------

function cssURL(text) { return 'data:text/css,' + encodeURIComponent(text); }

async_test(function(t) {
  var l = document.createElement('link');
  l.rel = 'stylesheet'; l.href = cssURL('p { color: red }');
  l.addEventListener('load', t.step_func_done(function() { assert_true(true); }));
  l.addEventListener('error', t.step_func_done(function() { assert_unreached('error'); }));
  document.head.appendChild(l);
}, 'a stylesheet link fires load');

async_test(function(t) {
  var l = document.createElement('link');
  l.rel = 'stylesheet'; l.href = cssURL('@import "' + cssURL('a{}') + '"; p{}');
  l.addEventListener('load', t.step_func_done());
  document.head.appendChild(l);
}, 'a stylesheet with an @import fires load');

async_test(function(t) {
  var l = document.createElement('link');
  l.rel = 'stylesheet'; l.href = 'data:text/plain,p%7B%7D';
  l.addEventListener('error', t.step_func_done());
  l.addEventListener('load', t.step_func(function() { assert_unreached('load'); }));
  document.head.appendChild(l);
}, 'a stylesheet with the wrong MIME type fires error');

async_test(function(t) {
  var l = document.createElement('link');
  l.rel = 'preload'; l.as = 'style'; l.href = cssURL('p{}');
  l.addEventListener('load', t.step_func_done());
  document.head.appendChild(l);
}, 'preload is fetch-only and fires load');

async_test(function(t) {
  var s = document.createElement('style');
  s.addEventListener('load', t.step_func_done());
  s.textContent = 'p { color: red }';
  document.head.appendChild(s);
}, 'a style element fires load');

// [SameObject, PutForwards=value, Reflect="rel"] DOMTokenList attributes: the generator reflects them as strings
// (bindings-generator must let a manifest get/impl override [Reflect] for interface types).
test_skip_until('bindings-generator', function() {
  var l = document.createElement('link'); l.rel = 'preload stylesheet';
  assert_true(l.relList.contains('preload')); assert_true(l.relList.supports('modulepreload'));
  assert_equals(l.relList, l.relList);
  var a = document.createElement('a'); a.relList.add('noopener'); assert_equals(a.rel, 'noopener');
  assert_true(document.createElement('style').blocking.supports('render'));
}, 'relList, sizes and blocking');

// Event handlers held by connected, unreachable elements must be traced once only (the slot is a listener of the element);
// a double report corrupts the collector and aborts the runtime at shutdown.
test(function() {
  var d = document.createElement('div');
  d.setAttribute('onclick', 'this.x = 1');
  document.body.appendChild(d);
  d.click();
  assert_equals(d.x, 1);
  (function() {
    var e = document.createElement('div');
    e.onclick = function() { this.y = 2; };
    document.body.appendChild(e);
  })();
  for (var i = 0; i < 3; i++) { var j = []; for (var k = 0; k < 20000; k++) j.push({a: k}); }
  document.body.lastChild.click();
  assert_equals(document.body.lastChild.y, 2);
  d.remove(); document.body.lastChild.remove();
}, 'event handlers survive garbage collection without double tracing');

// innerText brings style and layout up to date first, so nodes inserted by script are seen. (Replacing the text of an
// element that is already laid out, and toggling hidden, are not reflected by the incremental layout update yet:
// style-cascade / layout-tree-builder.)
test(function() {
  var d = document.createElement('div');
  d.innerHTML = '<p>static one</p><p>static two</p>';
  document.body.appendChild(d);
  assert_equals(d.innerText, 'static one\n\nstatic two');
  var p = document.createElement('p'); p.textContent = 'added';
  d.appendChild(p);
  assert_equals(d.innerText, 'static one\n\nstatic two\n\nadded', 'inserted nodes are laid out before reading');
  d.remove();
}, 'innerText sees script edits');

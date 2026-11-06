// w3-followups: JS members that real pages use and that the generator used to bind as throwing or not at all (Trusted Types
// unions, [Reflect] on interface types and elements, [ReflectDefault], GlobalEventHandlers on Document, the custom
// Date glue, @@iterator of indexed getters, popover and command wiring).
function el(markup) { var d = document.createElement('div'); d.innerHTML = markup; document.body.appendChild(d); return d.firstChild; }

test(function() {
  var s = document.createElement('script');
  assert_equals(s.src, '');
  s.src = 'a.js';
  assert_equals(s.getAttribute('src'), 'a.js');
  assert_true(s.src.endsWith('a.js'));
  s.text = 'x = 1'; assert_equals(s.text, 'x = 1'); assert_equals(s.textContent, 'x = 1');
  s.innerText = 'y = 2'; assert_equals(s.textContent, 'y = 2');
  s.textContent = null; assert_equals(s.textContent, '');
  assert_equals(s.blocking.length, 0);
  s.blocking = 'render'; assert_true(s.blocking.contains('render')); assert_equals(s.getAttribute('blocking'), 'render');
}, 'HTMLScriptElement src, text, innerText, textContent and blocking (Trusted Types unions are strings)');

test(function() {
  var f = document.createElement('iframe');
  assert_equals(f.srcdoc, '');
  f.srcdoc = '<p>x</p>'; assert_equals(f.srcdoc, '<p>x</p>'); assert_equals(f.getAttribute('srcdoc'), '<p>x</p>');
  f.sandbox = 'allow-scripts allow-forms';
  assert_true(f.sandbox.contains('allow-forms')); assert_equals(f.sandbox, f.sandbox, 'SameObject');
  f.sandbox.remove('allow-forms'); assert_equals(f.getAttribute('sandbox'), 'allow-scripts');
}, 'HTMLIFrameElement srcdoc and sandbox');

test(function() {
  var d = document.implementation.createHTMLDocument('t');
  assert_equals(typeof d.write, 'function'); assert_equals(typeof d.writeln, 'function');
  d.open(); d.write('<p>a', '</p>', '<p id=b>b'); d.writeln('!'); d.close();
  assert_equals(d.body.textContent.replace(/\s+/g, ' ').trim(), 'ab!');
  assert_equals(d.write.length, 0);
}, 'Document.write and writeln take a variadic list');

test(function() {
  assert_true('currentScript' in document);
  assert_equals(document.currentScript, null);
}, 'Document.currentScript outside a running script');

test(function() {
  ['a', 'area', 'link', 'form'].forEach(function(tag) {
    var e = document.createElement(tag);
    assert_true(e.relList instanceof DOMTokenList, tag + '.relList'); assert_equals(e.relList, e.relList, 'SameObject');
    e.relList.add('noopener'); assert_equals(e.getAttribute('rel'), 'noopener', tag);
    e.relList = 'x y'; assert_equals(e.getAttribute('rel'), 'x y', tag + ' PutForwards');
  });
  var l = document.createElement('link'); l.sizes = '16x16 32x32';
  assert_equals(l.sizes.length, 2); assert_equals(l.getAttribute('sizes'), '16x16 32x32');
  l.blocking = 'render'; assert_true(l.blocking.contains('render'));
  var st = document.createElement('style'); st.blocking.add('render'); assert_equals(st.getAttribute('blocking'), 'render');
  var o = document.createElement('output'); o.htmlFor = 'a b'; assert_equals(o.htmlFor.length, 2); assert_equals(o.getAttribute('for'), 'a b');
}, 'DOMTokenList [Reflect] attributes: relList, sizes, blocking, sandbox, htmlFor');

test(function() {
  var b = el('<button id=pb popovertarget=pp></button><div id=pp popover></div><div id=other></div>');
  var pp = document.getElementById('pp'), other = document.getElementById('other');
  assert_equals(b.popoverTargetElement, pp, 'resolved through the content attribute');
  b.popoverTargetElement = other;
  assert_equals(b.popoverTargetElement, other, 'an explicitly set element');
  assert_equals(b.getAttribute('popovertarget'), '', 'the content attribute becomes empty');
  b.setAttribute('popovertarget', 'pp');
  assert_equals(b.popoverTargetElement, pp, 'changing the content attribute forgets the element');
  b.popoverTargetElement = null;
  assert_equals(b.popoverTargetElement, null); assert_false(b.hasAttribute('popovertarget'));
  var detached = document.createElement('div');
  b.popoverTargetElement = detached;
  assert_equals(b.popoverTargetElement, null, 'an element outside the tree is not reachable');
  var i = document.createElement('input'); i.type = 'button';
  assert_equals(i.popoverTargetElement, null);
  var c = el('<button id=cb commandfor=dd command=show-modal></button><dialog id=dd></dialog>');
  assert_equals(c.commandForElement, document.getElementById('dd'));
  c.commandForElement = other; assert_equals(c.commandForElement, other);
}, 'popoverTargetElement and commandForElement reflect elements');

test(function() {
  var host = el('<div id=ah aria-activedescendant=ad></div><span id=ad></span>');
  var ad = document.getElementById('ad'), x = document.createElement('span');
  assert_equals(host.ariaActiveDescendantElement, ad);
  document.body.appendChild(x);
  host.ariaActiveDescendantElement = x;
  assert_equals(host.ariaActiveDescendantElement, x);
  var h2 = document.createElement('div'); document.body.appendChild(h2);
  assert_equals(h2.ariaControlsElements, null);
  h2.ariaControlsElements = [x, ad];
  var got = h2.ariaControlsElements;
  assert_equals(got.length, 2); assert_equals(got[0], x); assert_equals(got[1], ad);
  h2.ariaControlsElements = null; assert_equals(h2.ariaControlsElements, null);
}, 'ARIA element reference attributes');

test(function() {
  var d = document.createElement('div');
  d.dataset.fooBar = '1';
  assert_equals(d.getAttribute('data-foo-bar'), '1'); assert_equals(d.dataset, d.dataset);
  assert_array_equals(Object.keys(d.dataset), ['fooBar']);
  delete d.dataset.fooBar; assert_false(d.hasAttribute('data-foo-bar'));
  assert_throws_dom('NotSupportedError', function() { document.createElement('div').attachInternals(); },
                    'only a defined custom element has internals');
}, 'dataset and attachInternals');

test(function() {
  var f = document.createElement('form'), log = [];
  document.body.appendChild(f);
  f.addEventListener('submit', function(e) { e.preventDefault(); log.push(e.submitter && e.submitter.id); });
  f.innerHTML = '<button id=sb type=submit></button><button id=nb type=button></button>';
  f.requestSubmit(); f.requestSubmit(f.firstChild);
  assert_array_equals(log, [null, 'sb']);
  assert_throws_js(TypeError, function() { f.requestSubmit(document.createElement('div')); });
  assert_throws_dom('NotFoundError', function() { f.requestSubmit(document.createElement('button')); });
  var s = document.createElement('select'); s.innerHTML = '<option>a<option>b<optgroup label=g></optgroup>';
  var o = document.createElement('option'); o.text = 'z'; s.add(o, 1);
  assert_array_equals([].map.call(s.options, function(x) { return x.text; }), ['a', 'z', 'b']);
  var o2 = document.createElement('option'); o2.text = 'y'; s.options.add(o2, s.options[0]);
  assert_equals(s.options[0].text, 'y');
  var o3 = document.createElement('option'); o3.text = 'w'; s.add(o3, 99);
  assert_equals(s.options[s.options.length - 1].text, 'w');
  s.add(document.createElement('optgroup'), null);
  var l = el('<label for=lc>x</label><input id=lc>');
  assert_equals(l.control, document.getElementById('lc'));
}, 'requestSubmit, select.add, options.add and label.control');

test(function() {
  var f = document.createElement('form'); f.innerHTML = '<object name=o></object>';
  var o = f.firstChild;
  assert_equals(o.form, f); assert_true(o.validity instanceof ValidityState); assert_true(o.validity.valid);
  assert_equals(document.createElement('object').form, null);
}, 'HTMLObjectElement form and validity');

test(function() {
  var i = document.createElement('input');
  assert_equals(i.size, 20, 'the default size');
  i.size = 5; assert_equals(i.getAttribute('size'), '5');
  assert_throws_dom('IndexSizeError', function() { i.size = 0; });
  i.setAttribute('size', '-3'); assert_equals(i.size, 20);
  var t = document.createElement('textarea'); assert_equals(t.cols, 20); assert_equals(t.rows, 2);
  t.cols = 0; assert_equals(t.getAttribute('cols'), '20', 'zero stores the default');
  var s = document.createElement('select'); assert_equals(s.size, 0);
  var ol = document.createElement('ol'); assert_equals(ol.start, 1); ol.start = -3; assert_equals(ol.getAttribute('start'), '-3');
  var td = document.createElement('td'); td.setAttribute('colspan', '5000'); assert_equals(td.colSpan, 1000);
  td.setAttribute('colspan', 'x'); assert_equals(td.colSpan, 1);
  var m = document.createElement('marquee'); assert_equals(m.scrollAmount, 6); assert_equals(m.scrollDelay, 85);
  var p = document.createElement('progress'); assert_equals(p.max, 1); p.max = -1; assert_equals(p.max, 1);
}, '[ReflectDefault], [ReflectRange] and [ReflectPositiveWithFallback] members');

test(function() {
  var i = document.createElement('input'); i.type = 'date'; i.value = '2020-02-03';
  var d = i.valueAsDate;
  assert_true(d instanceof Date); assert_equals(d.toISOString(), '2020-02-03T00:00:00.000Z');
  i.valueAsDate = new Date(Date.UTC(2021, 0, 5)); assert_equals(i.value, '2021-01-05');
  i.valueAsDate = null; assert_equals(i.value, ''); assert_equals(i.valueAsDate, null);
  assert_throws_js(TypeError, function() { i.valueAsDate = 5; });
  var t = document.createElement('input'); assert_equals(t.valueAsDate, null);
  assert_throws_dom('InvalidStateError', function() { t.valueAsDate = new Date(0); });
}, 'HTMLInputElement.valueAsDate converts Date objects');

test(function() {
  assert_true('onclick' in document); assert_true('onpointerdown' in document);
  // Chrome (desktop) has no touch handler attributes: `'ontouchstart' in document` is the usual touch check.
  assert_false('ontouchstart' in document); assert_false('ontouchstart' in document.documentElement);
  assert_false('ontouchend' in document); assert_false('ontouchmove' in document.body); assert_false('ontouchcancel' in document);
  assert_true('onanimationend' in document); assert_true('ontransitionend' in document); assert_true('onselectstart' in document);
  assert_equals(document.onclick, null);
  var n = 0;
  document.onclick = function() { n++; };
  document.body.click();
  assert_equals(n, 1, 'bubbles to the document handler');
  assert_equals(typeof document.onclick, 'function');
  document.onclick = null; document.body.click(); assert_equals(n, 1);
  document.onkeydown = function() { n += 10; };
  document.dispatchEvent(new KeyboardEvent('keydown'));
  assert_equals(n, 11);
  var e = document.createElement('div'); e.setAttribute('onclick', 'window.__fired = 5');
  assert_equals(typeof e.onclick, 'function', 'a content attribute handler reads back compiled');
  assert_equals(e.onclick, e.onclick);
}, 'GlobalEventHandlers on Document and content attribute handlers');

test(function() {
  var t = new Touch({identifier: 7, target: document});
  var e = new TouchEvent('touchmove', {touches: [t], ctrlKey: true});
  assert_true(e instanceof UIEvent); assert_equals(e.touches[0], t); assert_true(e.ctrlKey);
  assert_equals(e.getModifierState, undefined, 'Chrome has no getModifierState on TouchEvent');
  assert_equals(e.foo, undefined);
}, 'TouchEvent');

test(function() {
  var table = document.createElement('table');
  table.innerHTML = '<tfoot><tr><td>f</td></tr></tfoot><tbody><tr><td>b1</td></tr></tbody><tr><td>b2</td></tr><thead><tr><td>h</td></tr></thead>';
  assert_array_equals([].map.call(table.rows, function(r) { return r.textContent; }), ['h', 'b1', 'b2', 'f']);
  assert_equals(table.rows[0].rowIndex, 0); assert_equals(table.rows[3].rowIndex, 3);
  var live = table.rows; table.deleteRow(0);
  assert_equals(live.length, 3);
}, 'table.rows is ordered thead, body rows, tfoot');

test(function() {
  var form = document.createElement('form'), sel = document.createElement('select');
  [document.body.children, document.body.attributes, form, sel, document.createElement('table').rows, new TouchEvent('x').touches].forEach(function(c, i) {
    assert_equals(c[Symbol.iterator], Array.prototype.values, 'indexed getter @@iterator ' + i);
  });
  assert_equals(Array.from(document.createElement('div').attributes).length, 0);
}, 'interfaces with an indexed getter and no iterable<> get @@iterator');

test(function() {
  var d = Object.getOwnPropertyDescriptor(window, 'queueMicrotask');
  assert_true(d.enumerable); assert_equals(queueMicrotask.length, 1);
  assert_throws_js(TypeError, function() { queueMicrotask(1); });
  var order = [];
  queueMicrotask(function() { order.push('m'); });
  order.push('s');
  assert_array_equals(order, ['s']);
}, 'queueMicrotask is the generated WindowOrWorkerGlobalScope member');

test(function() {
  var el = document.createElement('div');
  var fired = 0;
  el.setAttribute('onclick', 'window.__n = (window.__n || 0) + 1');
  document.body.appendChild(el);
  el.click(); el.click();
  assert_equals(window.__n, 2);
  el.remove();
}, 'attribute handlers run');

test(function() {
  var doc = new DOMParser().parseFromString('<?xml version="1.0" encoding="UTF-8"?><a><b x="1"/>t</a>', 'application/xml');
  assert_equals(doc.documentElement.localName, 'a');
  var xml = new XMLSerializer().serializeToString(doc);
  assert_equals(xml, '<?xml version="1.0" encoding="UTF-8"?><a><b x="1"/>t</a>', 'a parsed XML declaration is serialized first');
  assert_equals(new XMLSerializer().serializeToString(doc.documentElement), '<a><b x="1"/>t</a>');
  var html = new DOMParser().parseFromString('<p id=p>hi', 'text/html');
  assert_equals(html.getElementById('p').textContent, 'hi');
  assert_throws_js(TypeError, function() { new DOMParser().parseFromString('x', 'text/plain'); });
}, 'DOMParser.parseFromString and XMLSerializer.serializeToString');

test(function() {
  var c = new AbortController(), a = AbortSignal.any([c.signal]);
  c.abort();
  assert_true(a.aborted);
  assert_equals(a.reason, c.signal.reason, 'a dependent signal shares the reason object of its source');
  var s = AbortSignal.abort(), b = AbortSignal.any([s]);
  assert_equals(b.reason, s.reason);
}, 'AbortSignal.any keeps reason identity');

test(function() {
  var d = document.createElement('div'); d.className = 'a b a c';
  assert_true(d.classList.replace('b', 'a'));
  assert_equals(d.className, 'a c', 'the first instance of either token is replaced, the rest are dropped');
  var p = document.createElement('p'); d.appendChild(p); p.replaceWith();
  assert_false(d.contains(p), 'replaceWith() with no arguments removes the node');
}, 'DOMTokenList.replace and Node.replaceWith() edge cases');

test(function() {
  var i = document.createElement('input'); i.type = 'date';
  var d = new Date(86400000); d.valueOf = function() { throw new Error('valueOf ran'); };
  d[Symbol.toPrimitive] = function() { throw new Error('toPrimitive ran'); };
  i.valueAsDate = d;
  assert_equals(i.value, '1970-01-02', 'the internal time value is read, no script runs');
}, 'valueAsDate does not run script on the Date');

test(function() {
  var v = document.createElement('video');
  assert_equals(v.srcObject, null);
  v.srcObject = null;
  var t = document.createElement('input');
  assert_equals(t.files, null);
  t.type = 'file';
  assert_true(t.files instanceof FileList); assert_equals(t.files.length, 0);
}, 'HTMLMediaElement.srcObject and HTMLInputElement.files do not throw');

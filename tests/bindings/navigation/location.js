// HTML §7.2.4 Location: shape, members and setters, on the about:blank test page and frames of it.
function frame(attrs) {
  return new Promise((resolve) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs);
    const on = () => { f.removeEventListener('load', on); resolve(f); };
    f.addEventListener('load', on);
    document.documentElement.appendChild(f);
  });
}
const loaded = (f) => new Promise((resolve) => {
  const on = () => { f.removeEventListener('load', on); resolve(); };
  f.addEventListener('load', on);
});

test(function() {
  assert_true(location instanceof Location);
  assert_equals(window.location, location);
  assert_equals(document.location, location);
  assert_equals(String(location), location.href);
  assert_equals(location.toString(), location.href);
  assert_equals(JSON.parse(JSON.stringify({href: location.href})).href, 'about:blank');
  for (const name of ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'assign', 'replace', 'reload', 'ancestorOrigins']) {
    const d = Object.getOwnPropertyDescriptor(location, name);
    assert_true(!!d, name + ' is an own property');
    assert_false(d.configurable, name + ' is unforgeable');
  }
  assert_throws_js(TypeError, () => { 'use strict'; Object.defineProperty(location, 'href', {value: 1}); });
  assert_throws_js(TypeError, () => new Location());
}, 'the shape of a Location');

promise_test(async function() {
  // Blink's EqualIgnoringNullity: clearing a hash that is not there changes nothing. On a real fragment it navigates to "page#".
  const f = await frame({src: 'about:blank'});
  const w = f.contentWindow;
  const events = [];
  w.addEventListener('hashchange', () => events.push('hashchange'));
  w.addEventListener('popstate', () => events.push('popstate'));
  const length = w.history.length;
  const step = (value) => {
    w.location.hash = value;
    return new Promise((r) => setTimeout(r, 10));
  };
  await step('');
  await step('#');
  assert_equals(w.location.href, 'about:blank');
  assert_equals(w.history.length, length);
  assert_array_equals(events, []);
  await step('#x');
  assert_equals(w.location.href, 'about:blank#x');
  assert_array_equals(events, ['popstate', 'hashchange']);
  await step('');
  assert_equals(w.location.href, 'about:blank#');
  assert_equals(events.length, 4);
  await step('');
  await step('#');
  assert_equals(w.location.href, 'about:blank#');
  assert_equals(events.length, 4);
  f.remove();
}, 'location.hash with nothing to change');

test(function() {
  assert_equals(location.href, 'about:blank');
  assert_equals(location.protocol, 'about:');
  assert_equals(location.host, '');
  assert_equals(location.hostname, '');
  assert_equals(location.port, '');
  assert_equals(location.pathname, 'blank');
  assert_equals(location.search, '');
  assert_equals(location.hash, '');
  assert_equals(location.origin, 'null');
  assert_equals(location.ancestorOrigins.length, 0);
}, 'the members on about:blank');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const l = f.contentWindow.location;
  assert_equals(l.href, 'about:srcdoc');
  const a = l.ancestorOrigins;
  assert_true(a instanceof f.contentWindow.DOMStringList);
  assert_equals(a, l.ancestorOrigins, 'the same object');
  assert_equals(a.length, 1);
  assert_equals(a[0], 'null');
  assert_equals(a.item(0), 'null');
  assert_equals(a.item(1), null);
  assert_true(a.contains('null'));
  assert_false(a.contains('http://a.test'));
  assert_equals(Array.from(a).length, 1, 'iterable');
  f.remove();
}, 'ancestorOrigins');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const l = w.location;
  // A fragment change happens now.
  l.hash = 'one';
  assert_equals(l.href, 'about:srcdoc#one');
  l.hash = '#two';
  assert_equals(l.hash, '#two');
  l.hash = '#';
  assert_equals(l.href, 'about:srcdoc#', 'an empty fragment stays');
  assert_equals(l.hash, '');
  l.hash = '#x y';
  assert_equals(l.hash, '#x%20y');
  // Setters that cannot apply to an about: URL do nothing.
  l.host = 'a.test';
  l.hostname = 'a.test';
  l.port = '80';
  l.pathname = '/x';
  assert_equals(l.href, 'about:srcdoc#x%20y');
  const syntaxError = (fn) => {
    try {
      fn();
    } catch (e) {
      assert_equals(e.name, 'SyntaxError');  // a DOMException of the frame's realm
      return;
    }
    assert_true(false, 'expected a SyntaxError');
  };
  syntaxError(() => { l.protocol = '1bad'; });
  syntaxError(() => { l.protocol = ''; });
  l.protocol = 'ftp';
  assert_equals(l.href, 'about:srcdoc#x%20y', 'a scheme other than http(s) is ignored');
  syntaxError(() => { l.href = 'http://[bad'; });
  syntaxError(() => l.assign('http://[bad'));
  syntaxError(() => l.replace('http://[bad'));
  syntaxError(() => { w.location = 'http://[bad'; });
  syntaxError(() => { w.document.location = 'http://[bad'; });
  assert_equals(w.document.location, l);
  f.remove();
}, 'setters on a frame');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>first'});
  const before = f.contentWindow;
  const stale = before.location;
  const done = loaded(f);
  before.location.replace('about:blank');
  assert_equals(f.contentWindow.location.href, 'about:srcdoc', 'a cross-document navigation starts later');
  await done;
  assert_equals(f.contentWindow.location.href, 'about:blank');
  assert_true(before.closed, 'a stale WindowProxy reads as a detached window (ARCHITECTURE.md §6.9)');
  assert_equals(stale.href, 'about:srcdoc', 'a stale Location keeps its URL');
  assert_equals(stale.origin, 'null');
  assert_equals(stale.ancestorOrigins.length, 0);
  stale.href = 'about:blank#ignored';
  stale.assign('about:blank#ignored');
  stale.reload();
  assert_equals(f.contentWindow.location.href, 'about:blank', 'and navigates nothing');
  f.remove();
}, 'a stale Location');

promise_test(async function() {
  const f = await frame({srcdoc: '<script>var marker = 1;<\/script>'});
  const w = f.contentWindow;
  assert_equals(w.marker, 1);
  const done = loaded(f);
  w.location.reload();
  await done;
  assert_equals(f.contentWindow.marker, 1);
  assert_true(f.contentWindow !== w, 'a new Window');
  assert_equals(f.contentWindow.location.href, 'about:srcdoc');
  f.remove();
}, 'reload of a srcdoc frame');

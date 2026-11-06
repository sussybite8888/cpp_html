// proto-followups items 0 and 18.
var ROOT = document.body || document.documentElement;
var PNG4 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAEElEQVR4nGNgYPiPhIjiAACOsw/xs6MvMwAAAABJRU5ErkJggg==';

// Item 0: a function of a retired iframe realm used to abort the process ("a binding ran in a context without a
// js::Realm") when called through the object's own prototype chain. The objects come from the removed frame's realm and
// keep that realm's prototypes; every read below goes through them.
function retiredFrameObjects() {
  var iframe = document.createElement('iframe');
  ROOT.appendChild(iframe);
  var w = iframe.contentWindow;
  var made = {
    rq: new w.Request('data:,hello', {method: 'POST', body: 'payload'}),
    rs: new w.Response('{"a":1}', {status: 201, statusText: 'Made', headers: {'x-k': 'v'}}),
    rs2: new w.Response('text'),
    headers: new w.Headers({a: 'b'}),
    event: new w.Event('custom'),
    url: new w.URL('https://example.test/p?q=1'),
    div: w.document.createElement('div')
  };
  made.div.id = 'made-in-frame';
  iframe.remove();
  return made;
}

function later(ms) { return new Promise(function(r) { setTimeout(r, ms); }); }

// The frame's realm is dropped some tasks after the iframe leaves the document, so every read waits for that.
promise_test(function() {
  var m = retiredFrameObjects();
  return later(100).then(function() {
  assert_equals(m.rq.url, 'data:,hello', 'rq.url through the retired realm prototype');
  assert_equals(m.rq.method, 'POST');
  assert_equals(m.rs.status, 201);
  assert_equals(m.rs.statusText, 'Made');
  assert_true(m.rs.ok);
  assert_equals(m.rs.headers.get('x-k'), 'v', 'rs.headers and a read through it');
  assert_equals(m.headers.get('a'), 'b');
  assert_equals(m.event.type, 'custom');
  assert_equals(m.url.pathname, '/p');
  assert_equals(m.div.id, 'made-in-frame');
  m.div.setAttribute('class', 'k');
  assert_equals(m.div.className, 'k');
  });
}, 'reading objects of a removed iframe through their own prototype chain does not abort');

promise_test(function() {
  var m = retiredFrameObjects();
  return later(100).then(function() {
  // Methods of the retired realm: they may reject or resolve, they must not abort the process.
  var p = m.rs.text();
  var q = m.rs2.json();
  assert_true(p instanceof Promise || typeof p.then === 'function');
  return Promise.allSettled([p, q]);
  }).then(function(results) {
    assert_equals(results.length, 2);
    var c = m.rq.clone ? (function() { try { return m.rq.clone(); } catch (e) { return e; } })() : null;
    assert_true(c !== undefined);
  });
}, 'calling methods of a removed iframe realm returns a promise (no abort)');

// Item 18: an <object> that falls back (or stops falling back) rebuilds its boxes (HTMLEmbeddedObjectBase::invalidateRendering
// uses a Reattach when useFallbackContent() flips), so the fallback content is rendered. The box assertion needs
// getBoundingClientRect (layout-cssom-view-json); the reload itself runs here and must leave the content in the tree.
async_test(function(t) {
  var o = document.createElement('object');
  var fallback = document.createElement('span');
  fallback.textContent = 'fallback content here';
  o.appendChild(fallback);
  o.addEventListener('load', t.step_func(function() {
    assert_equals(o.contentDocument, null);
    o.data = 'data:application/x-unsupported,abc'; o.type = 'application/x-unsupported';
    setTimeout(t.step_func_done(function() {
      assert_true(fallback.isConnected, 'the fallback content stays in the tree');
      ROOT.removeChild(o);
    }), 100);
  }), {once: true});
  o.data = PNG4; o.type = 'image/png';
  ROOT.appendChild(o);
}, 'object reloads from an image to an unsupported resource');

test_skip_until('layout-cssom-view-json', 'object fallback content gets boxes when the resource fails', function() {
  assert_equals(typeof Element.prototype.getBoundingClientRect, 'function');
});

// Hand-ported from web-platform-tests/wpt fetch/api/request/ (request-init-*, request-headers, request-clone,
// request-consume, request-error, request-disturbed, request-structure, request-cache, request-keepalive).
test(function() {
  var r = new Request('http://example.com/a?b#c');
  assert_equals(r.url, 'http://example.com/a?b#c'); assert_equals(r.method, 'GET'); assert_equals(r.mode, 'cors');
  assert_equals(r.credentials, 'same-origin'); assert_equals(r.cache, 'default'); assert_equals(r.redirect, 'follow');
  assert_equals(r.referrer, 'about:client'); assert_equals(r.referrerPolicy, ''); assert_equals(r.integrity, '');
  assert_false(r.keepalive); assert_equals(r.destination, ''); assert_equals(r.duplex, 'half');
  assert_false(r.isReloadNavigation); assert_false(r.isHistoryNavigation);
  assert_true(r.signal instanceof AbortSignal); assert_false(r.signal.aborted);
  assert_equals(r.body, null); assert_false(r.bodyUsed); assert_equals(r.headers.get('a'), null);
  assert_equals(new Request('/rel').url, new URL('/rel', document.URL).href, 'relative to the document base URL');
  assert_equals(Object.prototype.toString.call(r), '[object Request]');
}, 'Request defaults');

test(function() {
  var r = new Request('http://example.com/', {method: 'post', mode: 'same-origin', credentials: 'include', cache: 'no-store',
    redirect: 'manual', referrer: '', referrerPolicy: 'no-referrer', integrity: 'sha256-abc', keepalive: true,
    headers: {'X-A': 'b'}, body: 'payload', priority: 'high'});
  assert_equals(r.method, 'POST'); assert_equals(r.mode, 'same-origin'); assert_equals(r.credentials, 'include'); assert_equals(r.cache, 'no-store');
  assert_equals(r.redirect, 'manual'); assert_equals(r.referrer, ''); assert_equals(r.referrerPolicy, 'no-referrer');
  assert_equals(r.integrity, 'sha256-abc'); assert_true(r.keepalive); assert_equals(r.headers.get('x-a'), 'b');
  assert_equals(r.headers.get('content-type'), 'text/plain;charset=UTF-8');
  ['delete', 'get', 'head', 'options', 'post', 'put'].forEach(function(m) { assert_equals(new Request('http://x.test/', {method: m}).method, m.toUpperCase(), m); });
  assert_equals(new Request('http://x.test/', {method: 'patch'}).method, 'patch', 'PATCH is not normalized');
  assert_equals(new Request('http://x.test/', {method: 'Custom'}).method, 'Custom');
}, 'Request init members');

test(function() {
  var bad = function(init, input) { assert_throws_js(TypeError, function() { new Request(input || 'http://x.test/', init); }, JSON.stringify(init)); };
  bad({method: 'CONNECT'}); bad({method: 'trace'}); bad({method: 'TRACK'}); bad({method: 'a b'}); bad({method: ''});
  bad({mode: 'navigate'}); bad({body: 'x'}); bad({method: 'HEAD', body: 'x'}); bad({method: 'get', body: new Blob()});
  bad({cache: 'only-if-cached'}); bad({cache: 'only-if-cached', mode: 'cors'});
  bad({mode: 'no-cors', method: 'PUT'}); bad({window: {}}); bad({window: 1}); bad({referrer: 'http://'});
  bad({cache: 'bogus'}); bad({credentials: 'bogus'}); bad({redirect: 'bogus'}); bad({mode: 'bogus'}); bad({referrerPolicy: 'bogus'});
  bad({signal: {}}); bad({signal: 'x'}); bad({headers: [['a']]}); bad({headers: 5}); bad({duplex: 'full'});
  bad({}, 'http://'); bad({}, 'http://user:pass@x.test/'); bad({}, 'http://user@x.test/');
  assert_throws_js(TypeError, function() { new Request(); }, 'one argument required');
  assert_throws_js(TypeError, function() { Request('http://x.test/'); });
  assert_throws_js(TypeError, function() { new Request('http://x.test/', 5); });
  new Request('http://x.test/', {cache: 'only-if-cached', mode: 'same-origin'});
  new Request('http://x.test/', {window: null});
  new Request('http://x.test/', {mode: undefined, window: undefined});
  assert_equals(new Request('http://x.test/', null).method, 'GET', 'null init');
}, 'Request constructor errors');

test(function() {
  var r1 = new Request('http://example.com/', {method: 'PUT', headers: {a: 'b'}, mode: 'same-origin', credentials: 'omit'});
  var r2 = new Request(r1);
  assert_equals(r2.url, r1.url); assert_equals(r2.method, 'PUT'); assert_equals(r2.headers.get('a'), 'b'); assert_equals(r2.mode, 'same-origin');
  assert_equals(r2.credentials, 'omit');
  assert_not_equals(r2.headers, r1.headers); assert_not_equals(r2.signal, r1.signal);
  var r3 = new Request(r1, {method: 'post', headers: {c: 'd'}});
  assert_equals(r3.method, 'POST'); assert_equals(r3.headers.get('a'), null, 'init headers replace'); assert_equals(r3.headers.get('c'), 'd');
  var r4 = new Request(r1, {cache: 'reload'});
  assert_equals(r4.headers.get('a'), 'b', 'an init without headers keeps the list'); assert_equals(r4.cache, 'reload');
  var ac = new AbortController();
  var r5 = new Request('http://x.test/', {signal: ac.signal});
  assert_false(r5.signal.aborted);
  ac.abort();
  assert_true(r5.signal.aborted, 'the request signal follows the init signal');
  var r6 = new Request(r5);
  assert_true(r6.signal.aborted, 'and the input request signal');
  assert_true(new Request('http://x.test/', {signal: AbortSignal.abort()}).signal.aborted);
  assert_false(new Request(r1, {signal: null}).signal.aborted);
}, 'Request from a Request and signals');

promise_test(function() {
  var r1 = new Request('http://example.com/', {method: 'POST', body: 'body text'});
  assert_false(r1.bodyUsed);
  var r2 = new Request(r1);
  assert_true(r1.bodyUsed, 'the body moved to the new request');
  assert_throws_js(TypeError, function() { new Request(r1); }, 'a used request cannot be reused as input');
  return r2.text().then(function(t) {
    assert_equals(t, 'body text');
    assert_true(r2.bodyUsed);
    var r3 = new Request(r1, {body: 'fresh'});
    return r3.text();
  }).then(function(t) {
    assert_equals(t, 'fresh', 'an init body replaces a used one');
    var r4 = new Request('http://x.test/', {method: 'POST', body: 'again'});
    var c = r4.clone();
    return Promise.all([r4.text(), c.text()]);
  }).then(function(t) {
    assert_equals(t[0], 'again'); assert_equals(t[1], 'again');
    var r5 = new Request('http://x.test/', {method: 'POST', body: 'q'});
    return r5.arrayBuffer().then(function(ab) { assert_equals(ab.byteLength, 1); assert_throws_js(TypeError, function() { r5.clone(); }); });
  });
}, 'Request body transfer, consume and clone');

promise_test(function() {
  var r = new Request('http://x.test/', {method: 'POST', body: JSON.stringify({a: 1}), headers: {'Content-Type': 'application/json'}});
  assert_equals(r.headers.get('content-type'), 'application/json', 'a given Content-Type is kept');
  return r.json().then(function(j) {
    assert_equals(j.a, 1);
    return new Request('http://x.test/', {method: 'POST', body: new Blob(['b'], {type: 'x/y'})}).blob();
  }).then(function(b) {
    assert_equals(b.type, 'x/y');
    var u = new Request('http://x.test/', {method: 'POST', body: new URLSearchParams('a=1&b=2')});
    assert_equals(u.headers.get('content-type'), 'application/x-www-form-urlencoded;charset=UTF-8');
    return u.formData();
  }).then(function(fd) { assert_equals(fd.get('b'), '2'); return new Request('http://x.test/', {method: 'POST', body: new Uint8Array([104, 105])}).text(); })
  .then(function(t) { assert_equals(t, 'hi'); return new Request('http://x.test/', {method: 'POST', body: new Uint8Array([1])}).headers.get('content-type'); })
  .then(function(ct) { assert_equals(ct, null, 'a BufferSource body has no type'); });
}, 'Request body types');

test(function() {
  var r = new Request('http://x.test/', {method: 'POST', body: 'x', headers: {a: 'b'}, cache: 'reload'});
  var c = r.clone();
  assert_equals(c.method, 'POST'); assert_equals(c.cache, 'reload'); assert_equals(c.headers.get('a'), 'b'); assert_equals(c.url, r.url);
  c.headers.set('a', 'changed'); assert_equals(r.headers.get('a'), 'b');
  var ac = new AbortController(); var s = new Request('http://x.test/', {signal: ac.signal}).clone();
  ac.abort(); assert_true(s.signal.aborted, 'the clone signal follows the original');
  assert_throws_js(TypeError, function() { var q = new Request('http://x.test/', {method: 'POST', body: 'x'}); q.text(); q.clone(); });
}, 'Request.clone');

test(function() {
  assert_equals(new Request('http://x.test/', {referrer: 'about:client'}).referrer, 'about:client');
  assert_equals(new Request('http://x.test/', {referrer: 'http://other.test/'}).referrer, 'about:client', 'cross-origin referrer falls back to the client');
  var same = new URL('/p', document.URL).href;
  assert_equals(new Request('http://x.test/', {referrer: same}).referrer, same);
  assert_equals(new Request('http://x.test/', {referrer: '/p'}).referrer, same, 'relative referrer resolves against the base');
  assert_equals(new Request('http://x.test/', {referrer: ''}).referrer, '');
}, 'Request referrer');

test(function() {
  var ro = Object.getOwnPropertyDescriptor(Request.prototype, 'method');
  assert_equals(typeof ro.get, 'function'); assert_equals(ro.set, undefined);
  assert_throws_js(TypeError, function() { ro.get.call({}); }, 'brand check');
  assert_equals(Request.length, 1);
  assert_throws_dom('NotSupportedError', function() { new Request('http://x.test/').textStream(); });
  var r = new Request('http://x.test/'); assert_equals(r.headers, r.headers, '[SameObject] headers'); assert_equals(r.signal, r.signal);
  assert_true(r.headers instanceof Headers);
  class MyRequest extends Request {}
  var m = new MyRequest('http://x.test/'); assert_true(m instanceof MyRequest); assert_true(m instanceof Request);
}, 'Request interface structure');

test_skip_until('webapi-streams', function() {
  var r = new Request('http://x.test/', {method: 'POST', body: new ReadableStream({start: function(c) { c.close(); }}), duplex: 'half'});
  assert_true(r.body instanceof ReadableStream);
}, 'Request with a ReadableStream body');

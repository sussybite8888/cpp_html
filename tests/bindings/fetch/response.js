// Hand-ported from web-platform-tests/wpt fetch/api/response/ (response-init-001/002, response-static-error,
// response-static-redirect, response-static-json, response-clone, response-consume, response-error, response-cancel).
test(function() {
  var r = new Response();
  assert_equals(r.type, 'default'); assert_equals(r.status, 200); assert_equals(r.statusText, ''); assert_true(r.ok);
  assert_equals(r.url, ''); assert_false(r.redirected); assert_equals(r.body, null); assert_false(r.bodyUsed);
  assert_equals(r.headers.get('content-type'), null);
  var s = new Response('x', {status: 404, statusText: 'Not Here', headers: {'X-A': 'b'}});
  assert_equals(s.status, 404); assert_equals(s.statusText, 'Not Here'); assert_false(s.ok); assert_equals(s.headers.get('x-a'), 'b');
  assert_equals(new Response(null).body, null);
  assert_equals(new Response(undefined, {status: 299}).ok, true);
  assert_equals(new Response('', {status: 599}).status, 599);
  assert_equals(Object.prototype.toString.call(r), '[object Response]');
  assert_throws_js(TypeError, function() { Response(); });
}, 'Response constructor defaults and init');

test(function() {
  assert_throws_js(RangeError, function() { new Response('', {status: 199}); });
  assert_throws_js(RangeError, function() { new Response('', {status: 600}); });
  assert_throws_js(RangeError, function() { new Response('', {status: 0}); });
  assert_equals(new Response('', {status: '201'}).status, 201, 'converted to an unsigned short');
  assert_throws_js(TypeError, function() { new Response('', {statusText: 'a\nb'}); });
  assert_throws_js(TypeError, function() { new Response('', {statusText: 'Ā'}); });
  assert_equals(new Response('', {statusText: 'ok\tüß'.replace('üß', '')}).statusText, 'ok\t');
  assert_throws_js(TypeError, function() { new Response('body', {status: 204}); }, 'null body status with a body');
  assert_throws_js(TypeError, function() { new Response('body', {status: 304}); });
  assert_equals(new Response(null, {status: 204}).status, 204);
  assert_throws_js(TypeError, function() { new Response('', {headers: [['a']]}); });
  assert_throws_js(TypeError, function() { new Response('', 5); });
  assert_equals(new Response('', null).status, 200, 'null init is an empty dictionary');
}, 'Response init validation');

test(function() {
  var e = Response.error();
  assert_equals(e.type, 'error'); assert_equals(e.status, 0); assert_equals(e.statusText, ''); assert_false(e.ok);
  assert_equals(e.body, null); assert_equals([...e.headers].length, 0);
  var r = Response.redirect('http://example.com/a?b#c', 307);
  assert_equals(r.status, 307); assert_equals(r.headers.get('location'), 'http://example.com/a?b#c'); assert_equals(r.type, 'default');
  assert_equals(Response.redirect('http://x.test/').status, 302);
  [301, 302, 303, 307, 308].forEach(function(s) { assert_equals(Response.redirect('http://x.test/', s).status, s); });
  [200, 300, 304, 305, 306, 309, 400, 0].forEach(function(s) { assert_throws_js(RangeError, function() { Response.redirect('http://x.test/', s); }, 'status ' + s); });
  assert_throws_js(TypeError, function() { Response.redirect('http://'); });
  assert_equals(Response.redirect('/rel', 301).headers.get('location'), new URL('/rel', document.URL).href, 'relative to the API base URL');
  assert_throws_js(TypeError, function() { new Response.error(); });
}, 'Response.error and Response.redirect');

promise_test(function() {
  var r = Response.json({a: [1, 2], b: 'é'});
  assert_equals(r.headers.get('content-type'), 'application/json');
  assert_equals(r.status, 200);
  return r.text().then(function(t) {
    assert_equals(t, '{"a":[1,2],"b":"é"}');
    var r2 = Response.json('str', {status: 201, headers: {'content-type': 'application/vnd.x+json', 'X-A': 'b'}});
    assert_equals(r2.status, 201); assert_equals(r2.headers.get('content-type'), 'application/vnd.x+json'); assert_equals(r2.headers.get('x-a'), 'b');
    return r2.json();
  }).then(function(v) {
    assert_equals(v, 'str');
    assert_throws_js(TypeError, function() { Response.json(undefined); });
    assert_throws_js(TypeError, function() { Response.json(function() {}); });
    assert_throws_js(TypeError, function() { Response.json(Symbol('s')); });
    var cyclic = {}; cyclic.self = cyclic;
    assert_throws_js(TypeError, function() { Response.json(cyclic); }, 'JSON.stringify throws on cycles');
    assert_throws_js(TypeError, function() { Response.json(1n); });
    assert_throws_js(RangeError, function() { Response.json({}, {status: 700}); });
    assert_throws_js(TypeError, function() { Response.json(null, {status: 204}); }, 'null body status');
    assert_throws_js(TypeError, function() { Response.json(); });
    return Response.json(null).json();
  }).then(function(v) { assert_equals(v, null); });
}, 'Response.json');

promise_test(function() {
  var calls = [];
  var r = new Response('{"x":1,"x":2,"__proto__":{"p":1}}');
  return r.json().then(function(j) {
    assert_equals(j.x, 2, 'JSON.parse: the last duplicate wins');
    assert_true(Object.prototype.hasOwnProperty.call(j, '__proto__'), '__proto__ is an own property, as JSON.parse');
    assert_true(r.bodyUsed);
    return r.json();
  }).then(function() { assert_unreached('second read must reject'); }, function(e) {
    assert_true(e instanceof TypeError);
    return new Response('{bad json').json();
  }).then(function() { assert_unreached(); }, function(e) {
    assert_true(e instanceof SyntaxError, 'a parse failure rejects with SyntaxError (got ' + e + ')');
    return new Response('').json();
  }).then(function() { assert_unreached('empty body is not JSON'); }, function(e) { assert_true(e instanceof SyntaxError); });
}, 'Response.json() parses with JSON.parse semantics and rejects on errors');

promise_test(function() {
  var r = new Response('héllo');
  assert_false(r.bodyUsed);
  var p = r.text();
  assert_true(r.bodyUsed, 'bodyUsed is set synchronously');
  return p.then(function(t) {
    assert_equals(t, 'héllo');
    return r.arrayBuffer().then(function() { assert_unreached(); }, function(e) { assert_true(e instanceof TypeError); });
  }).then(function() { return new Response(new Uint8Array([0xEF, 0xBB, 0xBF, 0x61, 0xC3, 0xA9, 0xFF])).text(); })
  .then(function(t) { assert_equals(t, 'aé�', 'UTF-8 decode drops the BOM and replaces errors'); })
  .then(function() { return new Response('abc').arrayBuffer(); })
  .then(function(ab) { assert_true(ab instanceof ArrayBuffer); assert_equals(ab.byteLength, 3); assert_equals(new Uint8Array(ab)[2], 99);
    return new Response(new Uint8Array([1, 2, 3])).bytes(); })
  .then(function(u8) { assert_true(u8 instanceof Uint8Array); assert_equals(u8.length, 3); assert_equals(u8[2], 3);
    return new Response(new Uint8Array([1, 2, 3]).buffer).arrayBuffer(); })
  .then(function(ab) { assert_equals(ab.byteLength, 3);
    return new Response(new DataView(new ArrayBuffer(8), 2, 4)).arrayBuffer(); })
  .then(function(ab) { assert_equals(ab.byteLength, 4, 'only the view window is the body');
    return new Response(null).text(); })
  .then(function(t) { assert_equals(t, '', 'a null body reads as empty');
    return new Response().blob(); })
  .then(function(b) { assert_true(b instanceof Blob); assert_equals(b.size, 0); });
}, 'Response body consumption');

promise_test(function() {
  var r = new Response(new Blob(['xyz'], {type: 'text/x-blob'}));
  assert_equals(r.headers.get('content-type'), 'text/x-blob');
  return r.blob().then(function(b) {
    assert_equals(b.type, 'text/x-blob'); assert_equals(b.size, 3);
    return new Response('s', {headers: {'Content-Type': 'Text/HTML; Charset=UTF-8'}}).blob();
  }).then(function(b) {
    assert_equals(b.type, 'text/html;charset=UTF-8', 'serialized MIME type: essence lowercased, parameters kept');
    return new Response('s', {headers: {'Content-Type': 'not a mime type'}}).blob();
  }).then(function(b) {
    assert_equals(b.type, '', 'an unparsable type gives an empty blob type');
    return new Response(new Blob(['q']), {headers: {'content-type': 'a/b'}}).headers.get('content-type');
  }).then(function(t) { assert_equals(t, 'a/b', 'an explicit Content-Type wins over the body type'); });
}, 'Response body types and Content-Type');

promise_test(function() {
  var r = new Response('clone me', {status: 202, headers: {a: 'b'}});
  var c = r.clone();
  assert_equals(c.status, 202); assert_equals(c.headers.get('a'), 'b'); assert_not_equals(c.headers, r.headers);
  return Promise.all([r.text(), c.text()]).then(function(texts) {
    assert_equals(texts[0], 'clone me'); assert_equals(texts[1], 'clone me', 'both branches read the body');
    assert_throws_js(TypeError, function() { r.clone(); }, 'a used response cannot be cloned');
    var again = new Response('z');
    again.clone().text();
    return again.text();
  }).then(function(t) { assert_equals(t, 'z'); });
}, 'Response.clone');

promise_test(function() {
  var fd = new FormData(); fd.append('a', '1'); fd.append('b', new Blob(['file body'], {type: 'text/plain'}), 'f.txt');
  var r = new Response(fd);
  assert_regexp_match(r.headers.get('content-type'), /^multipart\/form-data; boundary=----WebKitFormBoundary[A-Za-z0-9]{16}$/);
  return r.formData().then(function(parsed) {
    assert_equals(parsed.get('a'), '1');
    var f = parsed.get('b');
    assert_true(f instanceof File); assert_equals(f.name, 'f.txt'); assert_equals(f.type, 'text/plain');
    return f.text();
  }).then(function(t) {
    assert_equals(t, 'file body');
    var u = new Response(new URLSearchParams({k: 'v w', 'é': '&'}));
    assert_equals(u.headers.get('content-type'), 'application/x-www-form-urlencoded;charset=UTF-8');
    return u.clone().text().then(function(text) { assert_equals(text, 'k=v+w&%C3%A9=%26'); return u.formData(); });
  }).then(function(p) {
    assert_equals(p.get('k'), 'v w'); assert_equals(p.get('é'), '&');
    return new Response('x', {headers: {'content-type': 'text/plain'}}).formData();
  }).then(function() { assert_unreached('text/plain is not form data'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'Response.formData for multipart and urlencoded bodies');

test(function() {
  var proto = Response.prototype;
  ['arrayBuffer', 'blob', 'bytes', 'formData', 'json', 'text', 'clone'].forEach(function(m) { assert_equals(typeof proto[m], 'function', m); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(proto, 'status').get.call({}); }, 'brand check');
  assert_equals(Response.length, 0); assert_equals(Response.json.length, 1); assert_equals(Response.redirect.length, 1);
  assert_throws_dom('NotSupportedError', function() { new Response('x').textStream(); }, 'textStream needs streams');
}, 'Response interface structure');

promise_test(function() {
  return Response.prototype.text.call({}).then(function() { assert_unreached(); }, function(e) {
    assert_true(e instanceof TypeError, 'a promise-returning method rejects on a bad this');
    return Response.prototype.json.call(5);
  }).then(function() { assert_unreached(); }, function(e) { assert_true(e instanceof TypeError); });
}, 'Response methods reject on an illegal this');

test_skip_until('webapi-streams', function() {
  var r = new Response('stream me');
  assert_true(r.body instanceof ReadableStream, 'Response.body is a ReadableStream');
}, 'Response.body is a ReadableStream');

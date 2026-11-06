// Hand-ported from web-platform-tests/wpt fetch/api/headers/ (headers-basic, headers-casing, headers-combine,
// headers-errors, headers-no-cors, headers-normalize, headers-record, header-setcookie, headers-structure) and the
// Headers sections of Fetch Standard §5.2.
test(function() {
  var h = new Headers();
  assert_equals(h.get('a'), null);
  h.append('A', 'one'); h.append('a', 'two'); h.append('B', 'x');
  assert_equals(h.get('a'), 'one, two');
  assert_equals(h.get('A'), 'one, two', 'names are case-insensitive');
  assert_true(h.has('b')); assert_false(h.has('c'));
  h.set('A', 'only');
  assert_equals(h.get('a'), 'only');
  h.delete('B');
  assert_false(h.has('b'));
  h.delete('missing');
  assert_equals(Object.prototype.toString.call(h), '[object Headers]');
}, 'Headers append, set, get, has, delete');

test(function() {
  assert_equals(new Headers([['a', '1'], ['b', '2']]).get('b'), '2');
  assert_equals(new Headers({a: '1', b: '2'}).get('a'), '1');
  assert_equals(new Headers(new Headers({x: 'y'})).get('x'), 'y', 'a Headers object is iterable');
  assert_equals(new Headers(new Map([['m', 'n']])).get('m'), 'n');
  assert_equals(new Headers(undefined).get('a'), null);
  assert_throws_js(TypeError, function() { new Headers([['a']]); }, 'pair with one item');
  assert_throws_js(TypeError, function() { new Headers([['a', 'b', 'c']]); }, 'pair with three items');
  assert_throws_js(TypeError, function() { new Headers(['ab']); }, 'a string is not a pair');
  assert_throws_js(TypeError, function() { new Headers(null); });
  assert_throws_js(TypeError, function() { new Headers(1); });
  assert_throws_js(TypeError, function() { new Headers('a'); });
  assert_throws_js(TypeError, function() { Headers(); }, 'needs new');
  var record = {}; record['Z'] = '1'; Object.defineProperty(record, 'hidden', {value: 'h', enumerable: false});
  assert_false(new Headers(record).has('hidden'), 'non-enumerable record keys are skipped');
  var sym = {}; sym[Symbol('s')] = 'v';
  assert_throws_js(TypeError, function() { new Headers(sym); }, 'a symbol key cannot convert to ByteString');
}, 'Headers constructor: sequence, record, Headers and errors');

test(function() {
  var h = new Headers();
  assert_throws_js(TypeError, function() { h.append('a b', 'c'); }, 'space in name');
  assert_throws_js(TypeError, function() { h.append('', 'c'); }, 'empty name');
  assert_throws_js(TypeError, function() { h.append('a', 'b\nc'); }, 'LF in value');
  assert_throws_js(TypeError, function() { h.append('a', 'b\rc'); }, 'CR in value');
  assert_throws_js(TypeError, function() { h.append('a', 'b\0c'); }, 'NUL in value');
  assert_throws_js(TypeError, function() { h.set('a:b', 'c'); });
  assert_throws_js(TypeError, function() { h.get('a b'); });
  assert_throws_js(TypeError, function() { h.has('é'); });
  assert_throws_js(TypeError, function() { h.delete('a(b'); });
  assert_throws_js(TypeError, function() { h.append('a', 'Ā'); }, 'a value above U+00FF is not a ByteString');
  h.append('x', 'é'); assert_equals(h.get('x'), 'é', 'Latin-1 values are fine');
  h.append('ok', '\t v \t'); assert_equals(h.get('ok'), 'v', 'leading and trailing whitespace is stripped');
  h.append('ok2', ' \t '); assert_equals(h.get('ok2'), '', 'only whitespace normalizes to empty');
  assert_throws_js(TypeError, function() { h.append(); }, 'missing arguments');
}, 'Headers validation');

test(function() {
  var h = new Headers([['b', '2'], ['A', '1'], ['b', '3'], ['c', '']]);
  assert_equals(JSON.stringify([...h]), '[["a","1"],["b","2, 3"],["c",""]]', 'sorted by name, combined');
  assert_equals(JSON.stringify([...h.keys()]), '["a","b","c"]');
  assert_equals(JSON.stringify([...h.values()]), '["1","2, 3",""]');
  assert_equals(JSON.stringify([...h.entries()]), JSON.stringify([...h]));
  var seen = [];
  h.forEach(function(v, k, o) { seen.push(k + '=' + v); assert_equals(o, h); });
  assert_equals(seen.join('&'), 'a=1&b=2, 3&c=');
  assert_equals(Headers.prototype[Symbol.iterator], Headers.prototype.entries);
  // the iterator reads the live list
  var it = h.entries(); assert_equals(it.next().value[0], 'a');
  h.append('aa', 'x');
  assert_equals(it.next().value[0], 'aa', 'iteration observes the append');
}, 'Headers iteration: sorted, combined and live');

test(function() {
  var h = new Headers();
  h.append('Set-Cookie', 'a=1'); h.append('set-cookie', 'b=2'); h.append('x', 'y');
  assert_equals(JSON.stringify(h.getSetCookie()), '["a=1","b=2"]');
  assert_equals(h.get('set-cookie'), 'a=1, b=2');
  assert_equals(JSON.stringify([...h]), '[["set-cookie","a=1"],["set-cookie","b=2"],["x","y"]]', 'set-cookie is not combined in iteration');
  assert_equals(new Headers().getSetCookie().length, 0);
}, 'Headers getSetCookie');

test(function() {
  // guard "request": forbidden request headers are silently ignored
  var r = new Request('http://example.com/', {headers: {'Host': 'x', 'Cookie': 'a=b', 'Sec-Foo': 'x', 'Proxy-Bar': 'x', 'Accept-Encoding': 'gzip', 'Content-Length': '3', 'X-Ok': 'y'}});
  assert_false(r.headers.has('host')); assert_false(r.headers.has('cookie')); assert_false(r.headers.has('sec-foo'));
  assert_false(r.headers.has('proxy-bar')); assert_false(r.headers.has('accept-encoding')); assert_false(r.headers.has('content-length'));
  assert_equals(r.headers.get('x-ok'), 'y');
  r.headers.append('Origin', 'http://evil'); assert_false(r.headers.has('origin'));
  r.headers.set('x-http-method-override', 'TRACE'); assert_false(r.headers.has('x-http-method-override'), 'override naming a forbidden method');
  r.headers.set('x-http-method-override', 'PUT'); assert_true(r.headers.has('x-http-method-override'));
  r.headers.set('X-Method-Override', 'get, connect'); assert_false(r.headers.has('x-method-override'), 'a list containing a forbidden method');
  // guard "response": forbidden response header names
  var resp = new Response('', {headers: {'Set-Cookie': 'a=b', 'Set-Cookie2': 'c=d', 'X-Y': 'z'}});
  assert_false(resp.headers.has('set-cookie')); assert_false(resp.headers.has('set-cookie2'));
  assert_equals(resp.headers.get('x-y'), 'z');
}, 'Headers guards: request and response');

test(function() {
  var r = new Request('http://example.com/', {mode: 'no-cors', headers: {'Accept': 'text/html', 'X-Custom': 'no', 'Content-Type': 'application/json', 'Accept-Language': 'en'}});
  assert_equals(r.headers.get('accept'), 'text/html');
  assert_false(r.headers.has('x-custom'), 'non-safelisted header dropped in no-cors');
  assert_false(r.headers.has('content-type'), 'application/json is not safelisted');
  assert_equals(r.headers.get('accept-language'), 'en');
  r.headers.set('content-type', 'text/plain'); assert_equals(r.headers.get('content-type'), 'text/plain');
  r.headers.append('content-type', 'application/json'); assert_equals(r.headers.get('content-type'), 'text/plain', 'combined value must stay safelisted');
  r.headers.delete('X-Custom');
  r.headers.append('accept', '*/*'); assert_equals(r.headers.get('accept'), 'text/html, */*');
  r.headers.set('Accept', 'a'.repeat(200)); assert_equals(r.headers.get('accept'), 'text/html, */*', 'a value over 128 bytes is not safelisted');
}, 'Headers guard request-no-cors');

test(function() {
  var resp = Response.error();
  assert_throws_js(TypeError, function() { resp.headers.append('a', 'b'); }, 'immutable guard (error response)');
  assert_throws_js(TypeError, function() { resp.headers.set('a', 'b'); });
  assert_throws_js(TypeError, function() { resp.headers.delete('a'); });
  var redirect = Response.redirect('http://example.com/x', 301);
  assert_throws_js(TypeError, function() { redirect.headers.set('a', 'b'); });
  assert_equals(redirect.headers.get('location'), 'http://example.com/x');
}, 'Headers guard immutable');

test(function() {
  var h = new Headers({'content-type': 'text/plain'});
  var copy = new Headers(h); copy.set('content-type', 'x');
  assert_equals(h.get('content-type'), 'text/plain', 'the copy is independent');
  assert_class_string(h, 'Headers');
  assert_equals(Headers.length, 0);
  assert_equals(Headers.prototype.append.length, 2);
  assert_equals(Headers.prototype.get.length, 1);
}, 'Headers structure');

test(function() {
  var r = new Request('http://example.com/', {mode: 'no-cors', headers: {'content-type': 'text/plain'}});
  assert_equals(r.headers.get('content-type'), 'text/plain');
  r.headers.delete('content-type');
  assert_false(r.headers.has('content-type'), 'delete() tests the name only under the request-no-cors guard');
  var q = new Request('http://example.com/', {mode: 'no-cors'});
  q.headers.append('accept', 'a/b');
  q.headers.delete('accept');
  assert_false(q.headers.has('accept'));
}, 'Headers.delete under the request-no-cors guard');

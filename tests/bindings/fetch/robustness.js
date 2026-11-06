// Hostile and odd inputs: throwing getters, proxies, huge values, wrong receivers. None may crash; errors surface as
// the right exception type or as a rejection.
test(function() {
  var boom = new Error('getter');
  var init = {get method() { throw boom; }};
  assert_throws_exactly(boom, function() { new Request('data:,', init); });
  assert_throws_exactly(boom, function() { new Response('', {get status() { throw boom; }}); });
  assert_throws_exactly(boom, function() { new Headers({get a() { throw boom; }}); });
  assert_throws_exactly(boom, function() { new Headers([{[Symbol.iterator]: function() { throw boom; }}]); });
  var revoked = Proxy.revocable({}, {}); revoked.revoke();
  assert_throws_js(TypeError, function() { new Headers(revoked.proxy); });
  assert_throws_js(TypeError, function() { new Request('data:,', revoked.proxy); });
  var tracing = [];
  var proxy = new Proxy({method: 'POST', body: 'x'}, {get: function(t, k) { tracing.push(String(k)); return t[k]; }});
  assert_equals(new Request('data:,', proxy).method, 'POST');
  assert_true(tracing.indexOf('body') < tracing.indexOf('method'), 'members are read in lexicographic order');
  assert_throws_js(TypeError, function() { new Response(Symbol('s')); });
  assert_throws_js(TypeError, function() { new Headers({a: Symbol('s')}); });
  assert_equals(new Headers({a: 1n}).get('a'), '1', 'BigInt converts through ToString');
  assert_equals(new Headers({a: {toString: function() { return 'obj'; }}}).get('a'), 'obj');
  assert_equals(new Request({toString: function() { return '/stringified'; }}).url, new URL('/stringified', document.URL).href);
}, 'throwing getters, proxies and odd values');

test(function() {
  var huge = 'x'.repeat(200000);
  var h = new Headers({big: huge}); assert_equals(h.get('big').length, 200000);
  var many = []; for (var i = 0; i < 5000; i++) many.push(['h' + (i % 50), String(i)]);
  var combined = new Headers(many); assert_equals([...combined].length, 50);
  assert_equals(new Request('http://x.test/' + huge).url.length, 'http://x.test/'.length + 200000);
  assert_throws_js(TypeError, function() { new Request('http://' + 'a'.repeat(70000) + '.test:99999/'); });
  var deep = []; for (var d = 0; d < 1000; d++) deep = [deep];
  assert_throws_js(TypeError, function() { new Headers(deep); });
  var r = new Response(new Uint8Array(65536)); for (var c = 0; c < 20; c++) r = r.clone();
  assert_equals(r.status, 200);
}, 'huge and deep inputs');

test(function() {
  var h = new Headers(), req = new Request('data:,'), res = new Response('');
  [Headers.prototype.append, Headers.prototype.get, Headers.prototype.getSetCookie].forEach(function(f) {
    [{}, null, undefined, 5, 'str', req, res].forEach(function(self) { assert_throws_js(TypeError, function() { f.call(self, 'a', 'b'); }); });
  });
  assert_throws_js(TypeError, function() { Request.prototype.clone.call(res); });
  assert_throws_js(TypeError, function() { Response.prototype.clone.call(req); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(Response.prototype, 'headers').get.call(req); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(XMLHttpRequest.prototype, 'readyState').get.call(h); });
  assert_throws_js(TypeError, function() { XMLHttpRequest.prototype.open.call(h, 'GET', 'data:,'); });
  assert_throws_js(TypeError, function() { XMLHttpRequest.prototype.send.call({}); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(XMLHttpRequest.prototype, 'response').get.call(h); });
}, 'wrong receivers');

test(function() {
  var x = new XMLHttpRequest();
  assert_throws_js(TypeError, function() { x.open(Symbol('s'), 'data:,'); });
  x.open(undefined, 'data:,'); assert_equals(x.readyState, 1, '"undefined" is a valid method token');
}, 'XMLHttpRequest argument conversion');

promise_test(function() {
  var odd = [undefined, null, 5, {}, [], Symbol.iterator, function() {}];
  var settled = odd.map(function(v) { return fetch(v).then(function() { return 'ok'; }, function(e) { return e instanceof TypeError ? 'TypeError' : String(e); }); });
  return Promise.all(settled).then(function(r) {
    assert_equals(r.join(), 'ok,ok,ok,ok,ok,TypeError,ok', 'values are stringified into relative URLs; a Symbol cannot be');
    var x = new XMLHttpRequest(); x.open('POST', 'data:,');
    assert_throws_js(TypeError, function() { x.send(Symbol('s')); });
    var ac = new AbortController();
    var req = new Request('data:,x', {signal: ac.signal});
    ac.abort();
    return fetch(req).then(function() { assert_unreached(); }, function(e) { assert_equals(e.name, 'AbortError'); return Promise.all([fetch('data:,1'), fetch('data:,2', {signal: AbortSignal.any([ac.signal])})].map(function(p) { return p.then(function() { return 'ok'; }, function() { return 'abort'; }); })); });
  }).then(function(r) { assert_equals(r.join(), 'ok,abort'); });
}, 'fetch with odd arguments and combined signals');

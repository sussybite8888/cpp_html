// Hand-ported from web-platform-tests/wpt url/ (url-constructor, url-searchparams, urlsearchparams-*.any.js,
// url-setters, url-origin, url-tojson) at the essentials level: a representative slice of urltestdata.json is in
// src/webapi/test/url_test.cpp (all 896 entries through DOMURL, >= 99%); this file covers the JS object semantics.
test(function() {
  assert_throws_js(TypeError, function() { new URL(); });
  assert_throws_js(TypeError, function() { new URL('//foo/bar'); });
  assert_throws_js(TypeError, function() { new URL('http://a b/'); });
  assert_throws_js(TypeError, function() { new URL('/x', 'not a url'); });
  assert_equals(new URL('/x?y#z', 'https://example.org/a/b').href, 'https://example.org/x?y#z');
  assert_equals(new URL('../c', 'http://example.org/a/b/d').href, 'http://example.org/a/c');
  assert_equals(new URL('https://a.com').pathname, '/');
  assert_equals(String(new URL('HTTP://EXAMPLE.COM:80/%7Efoo')), 'http://example.com/%7Efoo');
}, 'URL constructor and stringifier');

test(function() {
  var u = new URL('https://user:pw@example.com:8080/a/b?x=1&y=2#frag');
  assert_equals(u.protocol, 'https:');
  assert_equals(u.username, 'user');
  assert_equals(u.password, 'pw');
  assert_equals(u.host, 'example.com:8080');
  assert_equals(u.hostname, 'example.com');
  assert_equals(u.port, '8080');
  assert_equals(u.pathname, '/a/b');
  assert_equals(u.search, '?x=1&y=2');
  assert_equals(u.hash, '#frag');
  assert_equals(u.origin, 'https://example.com:8080');
  assert_equals(JSON.stringify({u: u}), '{"u":"https://user:pw@example.com:8080/a/b?x=1&y=2#frag"}');
  assert_equals(u.toJSON(), u.href);
}, 'URL getters');

test(function() {
  assert_equals(new URL('file:///tmp/x.html').origin, 'file://', 'Chrome serializes the origin of a file: URL as file://');
  assert_equals(new URL('data:text/plain,hi').origin, 'null');
  assert_equals(new URL('blob:https://a.com/uuid').origin, 'https://a.com');
  assert_equals(new URL('blob:null/uuid').origin, 'null');
  assert_equals(new URL('ws://h:81/').origin, 'ws://h:81');
}, 'URL.origin');

test(function() {
  var u = new URL('http://example.org/p?q#h');
  u.protocol = 'https';  assert_equals(u.href, 'https://example.org/p?q#h');
  u.protocol = 'bad scheme!'; assert_equals(u.protocol, 'https:');
  u.username = 'a b'; u.password = 'p@ss';
  assert_equals(u.href, 'https://a%20b:p%40ss@example.org/p?q#h');
  u.host = 'other.example:99'; assert_equals(u.host, 'other.example:99');
  u.hostname = 'x.example'; assert_equals(u.host, 'x.example:99');
  u.port = '443'; assert_equals(u.port, '');
  u.port = '70000'; assert_equals(u.port, '');
  u.pathname = '/a b/../c'; assert_equals(u.pathname, '/c');
  u.search = 'a=1 2'; assert_equals(u.search, '?a=1%202');
  u.search = ''; assert_equals(u.search, ''); assert_equals(u.href.indexOf('?'), -1);
  u.hash = 'x y'; assert_equals(u.hash, '#x%20y');
  u.hash = ''; assert_equals(u.hash, '');
}, 'URL setters');

test(function() {
  var u = new URL('http://example.org/');
  assert_throws_js(TypeError, function() { u.href = 'not a url'; });
  u.href = 'ftp://f.example/x';
  assert_equals(u.protocol, 'ftp:');
  assert_equals(URL.canParse('http://x'), true);
  assert_equals(URL.canParse('x'), false);
  assert_equals(URL.canParse('x', 'http://b/'), true);
  assert_equals(URL.canParse('x', 'bad'), false);
  assert_equals(URL.parse('x'), null);
  assert_equals(URL.parse('/p', 'http://b').href, 'http://b/p');
}, 'URL.href, canParse and parse');

test(function() {
  var u = new URL('http://example.org/?a=1&b=2&a=3');
  assert_equals(u.searchParams, u.searchParams, '[SameObject]');
  assert_equals(u.searchParams.size, 3);
  u.searchParams.delete('a');
  assert_equals(u.search, '?b=2');
  u.searchParams.set('c', 'x&y');
  assert_equals(u.href, 'http://example.org/?b=2&c=x%26y');
  u.search = '?z=9';
  assert_equals(u.searchParams.get('z'), '9');
  assert_equals(u.searchParams.has('b'), false);
  u.href = 'http://example.org/?k=v';
  assert_equals(u.searchParams.toString(), 'k=v');
  u.searchParams.delete('k');
  assert_equals(u.href, 'http://example.org/', 'an empty list nulls the query');
  var v = new URL('http://example.org/?q=1');
  v.hash = 'h';
  v.searchParams.append('r', '2');
  assert_equals(v.href, 'http://example.org/?q=1&r=2#h');
}, 'URL.searchParams stays in sync');

test(function() {
  var p = new URLSearchParams('?a=b&c=d&a=e');
  assert_equals(p.toString(), 'a=b&c=d&a=e');
  assert_equals(p.get('a'), 'b');
  assert_equals(p.get('missing'), null);
  assert_array_equals(p.getAll('a'), ['b', 'e']);
  assert_true(p.has('c'));
  assert_true(p.has('a', 'e'));
  assert_false(p.has('a', 'z'));
  p.delete('a', 'e');
  assert_equals(p.toString(), 'a=b&c=d');
  p.set('a', 'z'); assert_equals(p.toString(), 'a=z&c=d');
  p.append('a', 'y'); p.set('a', 'q'); assert_equals(p.toString(), 'a=q&c=d');
  assert_equals(p.size, 2);
  assert_equals(new URLSearchParams().toString(), '');
  assert_equals(new URLSearchParams('a=%20b+c%zz&&=x').toString(), 'a=+b+c%25zz&=x');
}, 'URLSearchParams basics');

test(function() {
  assert_equals(new URLSearchParams([['a', '1'], ['b', '2']]).toString(), 'a=1&b=2');
  assert_equals(new URLSearchParams({x: 'y', z: 'w'}).toString(), 'x=y&z=w');
  assert_throws_js(TypeError, function() { new URLSearchParams([['a']]); });
  assert_throws_js(TypeError, function() { new URLSearchParams([['a', 'b', 'c']]); });
  var src = new URLSearchParams('a=1');
  assert_equals(new URLSearchParams(src).toString(), 'a=1', 'a URLSearchParams is an iterable of pairs');
  assert_equals(new URLSearchParams({'\uD800': '\uDC00'}).toString(), '%EF%BF%BD=%EF%BF%BD', 'USVString conversion');
}, 'URLSearchParams constructor union');

test(function() {
  var p = new URLSearchParams('z=1&a=2&z=0&b=3&é=4&a=1');
  p.sort();
  assert_equals(p.toString(), 'a=2&a=1&b=3&z=1&z=0&%C3%A9=4', 'stable sort by code units');
  var keys = [], vals = [], pairs = [];
  p.forEach(function(v, k) { pairs.push(k + v); });
  for (var k of p.keys()) keys.push(k);
  for (var v of p.values()) vals.push(v);
  assert_array_equals(keys, ['a', 'a', 'b', 'z', 'z', 'é']);
  assert_array_equals(vals, ['2', '1', '3', '1', '0', '4']);
  assert_array_equals(pairs, ['a2', 'a1', 'b3', 'z1', 'z0', 'é4']);
  var e = [];
  for (var kv of p) e.push(kv[0] + '=' + kv[1]);
  assert_equals(e.length, 6);
  var live = new URLSearchParams('a=1&b=2&c=3'), seen = [];
  for (var item of live) { seen.push(item[0]); if (item[0] === 'a') live.delete('b'); }
  assert_array_equals(seen, ['a', 'c'], 'iteration is live');
}, 'URLSearchParams sort and iteration');

test(function() {
  assert_equals(new URLSearchParams('a=ü ~*\'()!').toString(), 'a=%C3%BC+%7E*%27%28%29%21');
  assert_equals(new URLSearchParams('%FF=%F0%9F%98%80').get('�'), '😀');
}, 'URLSearchParams percent coding');

test(function() {
  assert_equals(Object.prototype.toString.call(new URL('http://a/')), '[object URL]');
  assert_equals(typeof webkitURL, 'function', 'LegacyWindowAlias');
  assert_equals(Object.prototype.toString.call(new URLSearchParams()), '[object URLSearchParams]');
  assert_throws_js(TypeError, function() { URL('http://a/'); });
}, 'URL interface objects');

test(function() {
  var b = new Blob(['hello'], {type: 'Text/Plain'});
  var url = URL.createObjectURL(b);
  assert_true(url.indexOf('blob:') === 0, url);
  var u = new URL(url);
  assert_equals(u.protocol, 'blob:');
  URL.revokeObjectURL(url);
  URL.revokeObjectURL('blob:nothing');
  assert_throws_js(TypeError, function() { URL.createObjectURL({}); });
  assert_throws_js(TypeError, function() { URL.createObjectURL(); });
}, 'URL.createObjectURL and revokeObjectURL');

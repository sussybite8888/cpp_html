// Hand-ported from web-platform-tests/wpt urlpattern/ (urlpattern.any.js cases of urlpatterntestdata.json that
// exercise the tokenizer, parser, constructor string parser, init processing and matching).
function m(pattern, input, base) {
  var p = Array.isArray(pattern) ? new URLPattern(...pattern) : new URLPattern(pattern);
  return base === undefined ? p.exec(input) : p.exec(input, base);
}

test(function() {
  var p = new URLPattern({pathname: '/foo/:id'});
  assert_equals(p.pathname, '/foo/:id');
  assert_equals(p.protocol, '*'); assert_equals(p.hostname, '*'); assert_equals(p.search, '*');
  assert_true(p.test('https://example.com/foo/123'));
  assert_false(p.test('https://example.com/foo/123/456'));
  assert_false(p.test('https://example.com/bar'));
  var r = p.exec('https://example.com/foo/123?x=y#z');
  assert_equals(r.pathname.input, '/foo/123');
  assert_equals(r.pathname.groups.id, '123');
  assert_equals(r.search.input, 'x=y'); assert_equals(r.hash.input, 'z');
  assert_equals(r.protocol.input, 'https'); assert_equals(r.hostname.input, 'example.com');
  assert_equals(r.inputs.length, 1); assert_equals(r.inputs[0], 'https://example.com/foo/123?x=y#z');
  assert_equals(p.exec('https://example.com/nope'), null);
  assert_equals(Object.prototype.toString.call(p), '[object URLPattern]');
  assert_false(p.hasRegExpGroups);
}, 'URLPattern with an init dictionary');

test(function() {
  var p = new URLPattern('https://example.com/books/:id');
  assert_equals(p.protocol, 'https'); assert_equals(p.hostname, 'example.com');
  assert_equals(p.pathname, '/books/:id');
  assert_equals(p.port, ''); assert_equals(p.search, '*'); assert_equals(p.hash, '*');
  assert_true(p.test('https://example.com/books/12'));
  assert_false(p.test('http://example.com/books/12'));
  assert_true(p.test('https://example.com/books/12?q#h'), 'search and hash are wildcards');
  assert_false(p.test('https://example.com:81/books/12'), 'the empty port pattern matches only the default port');
  assert_false(new URLPattern('https://example.com/a?').test('https://example.com/a?q'));
  var q = new URLPattern('https://example.com:8080/a?b=:c#:d');
  assert_equals(q.port, '8080'); assert_equals(q.search, 'b=:c'); assert_equals(q.hash, ':d');
  var r = q.exec('https://example.com:8080/a?b=1#2');
  assert_equals(r.search.groups.c, '1'); assert_equals(r.hash.groups.d, '2');
  var s = new URLPattern('/foo', 'https://example.com');
  assert_equals(s.hostname, 'example.com'); assert_equals(s.pathname, '/foo');
  assert_true(s.test('https://example.com/foo'));
  assert_throws_js(TypeError, function() { new URLPattern('/foo'); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/x'}, 'https://example.com'); });
  assert_throws_js(TypeError, function() { new URLPattern('/foo', 'bad base'); });
}, 'URLPattern from a constructor string');

test(function() {
  var p = new URLPattern({pathname: '/a/*'});
  assert_equals(p.exec({pathname: '/a/b/c'}).pathname.groups[0], 'b/c');
  assert_equals(new URLPattern({pathname: '/:a/:b?'}).exec({pathname: '/x'}).pathname.groups.b, undefined);
  var r = new URLPattern({pathname: '/:a/:b?'}).exec({pathname: '/x'});
  assert_true('b' in r.pathname.groups);
  assert_equals(new URLPattern({pathname: '/:a+'}).exec({pathname: '/x/y/z'}).pathname.groups.a, 'x/y/z');
  assert_equals(new URLPattern({pathname: '/:a*'}).exec({pathname: ''}).pathname.groups.a, undefined);
  assert_equals(new URLPattern({pathname: '/:a*'}).exec({pathname: '/'}), null, 'the prefix is part of the optional group');
  assert_equals(new URLPattern({pathname: '/(\\d+)'}).exec({pathname: '/42'}).pathname.groups[0], '42');
  assert_equals(new URLPattern({pathname: '/(\\d+)'}).exec({pathname: '/x'}), null);
  assert_true(new URLPattern({pathname: '/(\\d+)'}).hasRegExpGroups);
  assert_equals(new URLPattern({pathname: '/foo{/bar}?'}).exec({pathname: '/foo'}) !== null, true);
  assert_equals(new URLPattern({pathname: '/foo{/bar}?'}).exec({pathname: '/foo/bar'}) !== null, true);
  assert_equals(new URLPattern({pathname: '/foo{/bar}?'}).exec({pathname: '/foo/baz'}), null);
  assert_equals(new URLPattern({pathname: '/:foo(bar)'}).exec({pathname: '/bar'}).pathname.groups.foo, 'bar');
  assert_equals(new URLPattern({pathname: '/a\\.b'}).pathname, '/a.b');
  assert_equals(new URLPattern({pathname: '/:a-:b'}).exec({pathname: '/x-y'}).pathname.groups.b, 'y');
  assert_equals(new URLPattern({pathname: '/:été'}).exec({pathname: '/x'}).pathname.groups['été'], 'x');
}, 'URLPattern modifiers, groups and regexp groups');

test(function() {
  assert_equals(new URLPattern({hostname: ':sub.example.com'}).exec({hostname: 'a.example.com'}).hostname.groups.sub, 'a');
  assert_false(new URLPattern({hostname: ':sub.example.com'}).test({hostname: 'a.b.example.com'}), 'the hostname delimiter is .');
  assert_equals(new URLPattern({hostname: '*.example.com'}).exec({hostname: 'a.b.example.com'}).hostname.groups[0], 'a.b');
  assert_equals(new URLPattern({hostname: 'EXAMPLE.com'}).hostname, 'example.com');
  assert_equals(new URLPattern({protocol: 'HTTPS:'}).protocol, 'https');
  assert_equals(new URLPattern({protocol: 'http{s}?'}).test('https://x/'), true);
  assert_equals(new URLPattern({port: '80', protocol: 'http'}).port, '', 'a default port is dropped');
  assert_equals(new URLPattern({port: '8080'}).port, '8080');
  assert_equals(new URLPattern({username: 'a b'}).username, 'a%20b');
  assert_equals(new URLPattern({search: 'a=b c'}).search, 'a=b%20c');
  assert_equals(new URLPattern({hash: 'x y'}).hash, 'x%20y');
  assert_equals(new URLPattern({pathname: '/a/../b'}).pathname, '/b');
  assert_equals(new URLPattern({hostname: '[\\:\\:1]'}).hostname, '[\\:\\:1]');
  assert_true(new URLPattern({hostname: '[\\:\\:1]'}).test('http://[::1]/'));
  assert_equals(new URLPattern({pathname: '/a b'}).pathname, '/a%20b');
}, 'URLPattern canonicalization');

test(function() {
  var p = new URLPattern({pathname: '/Foo'}, {ignoreCase: true});
  assert_true(p.test({pathname: '/foo'}));
  assert_false(new URLPattern({pathname: '/Foo'}).test({pathname: '/foo'}));
}, 'URLPattern ignoreCase');

test(function() {
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/:'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/(('}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/()'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/(?<x>a)'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/:a/:a'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/{a'}); });
  assert_throws_js(TypeError, function() { new URLPattern({protocol: 'a b'}); });
  assert_throws_js(TypeError, function() { new URLPattern({port: 'abc'}); });
  assert_throws_js(TypeError, function() { new URLPattern({port: '99999'}); });
  assert_throws_js(TypeError, function() { new URLPattern({hostname: 'a\\:b'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/(a'}); });
  assert_throws_js(TypeError, function() { new URLPattern({pathname: '/(\\d'}); });
}, 'URLPattern invalid patterns');

test(function() {
  var p = new URLPattern({pathname: '/foo'});
  assert_false(p.test('not a url'));
  assert_equals(p.exec('not a url'), null);
  assert_true(p.test('/foo', 'https://example.com'));
  assert_true(p.test({pathname: '/foo'}));
  assert_throws_js(TypeError, function() { p.test({pathname: '/foo'}, 'https://example.com'); });
  assert_equals(p.exec('/foo', 'https://example.com').inputs.length, 2);
  assert_true(new URLPattern().test('https://anything/at/all?x#y'), 'the default pattern matches everything');
  assert_equals(new URLPattern({}).pathname, '*');
  var r = new URLPattern({pathname: '/:x'}).exec({pathname: '/1', search: 'a'});
  assert_equals(r.search.input, 'a');
}, 'URLPattern test and exec inputs');

test(function() {
  var p = new URLPattern({pathname: '/:a{-:b}?'});
  assert_equals(p.pathname, '/:a{-:b}?');
  assert_equals(new URLPattern({pathname: '/:a/*'}).pathname, '/:a/*');
  assert_equals(new URLPattern({pathname: '/foo/(.*)'}).pathname, '/foo/*');
  assert_equals(new URLPattern({pathname: '/foo/:bar(\\d+)'}).pathname, '/foo/:bar(\\d+)');
  assert_equals(new URLPattern({pathname: '/:foo(.*)'}).pathname, '/:foo(.*)');
  assert_equals(new URLPattern({pathname: '/foo/:bar([^\\/]+?)'}).pathname, '/foo/:bar');
}, 'URLPattern pattern string normalization');

// Truncation and corruption sweeps: untrusted pattern strings either compile or throw a TypeError.
test(function() {
  var seeds = ['https://user:pass@*.example.com:8080/books/:id(\\d+)?/{:a-:b}*?q=:q&r=(.*)#:hash',
               '/:a+/:b*/(x|y)/{foo}?/\\\\(esc\\\\)/*', 'http{s}?://[\\:\\:1]:*/:p([^\\/]+?)'];
  var junk = ['(', ')', '{', '}', ':', '\\', '*', '?', '+', '#', '/', '[', ']', '\u00e9', ' '];
  var constructed = 0, rejected = 0, seed = 7;
  function rnd(n) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; }
  function attempt(s, base) {
    try { var p = base ? new URLPattern(s, base) : new URLPattern(s); constructed++; p.test('https://example.com/books/12?q=1#h'); p.exec({pathname: '/a/b'}); }
    catch (e) { assert_true(e instanceof TypeError, String(e) + ' for ' + s); rejected++; }
  }
  seeds.forEach(function(s) {
    for (var i = 0; i <= s.length; i++) { attempt(s.slice(0, i)); attempt(s.slice(0, i), 'https://example.com/x'); }
    for (var k = 0; k < 60; k++) {
      var c = s.split('');
      c[rnd(c.length)] = junk[rnd(junk.length)];
      if (k % 3 === 0) c.splice(rnd(c.length), 0, junk[rnd(junk.length)]);
      attempt(c.join(''), 'https://example.com/x');
    }
  });
  for (var d = 0; d < 40; d++) {
    var init = {};
    ['protocol', 'username', 'password', 'hostname', 'port', 'pathname', 'search', 'hash'].forEach(function(f) {
      if (rnd(3) === 0) init[f] = seeds[rnd(3)].slice(rnd(10), 10 + rnd(30)) + junk[rnd(junk.length)];
    });
    try { new URLPattern(init).exec('https://example.com/'); } catch (e) { assert_true(e instanceof TypeError, String(e)); }
  }
  assert_greater_than(constructed, 10); assert_greater_than(rejected, 10);
}, 'URLPattern sweep');

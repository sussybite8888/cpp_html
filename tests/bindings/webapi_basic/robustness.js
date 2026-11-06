// Untrusted input never crashes: corrupted URLs, search strings, encodings, blob slices and form data.
test(function() {
  var seed = 99;
  function rnd(n) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; }
  var alphabet = ['%', '%4', '%zz', '/', '\\', '?', '#', '@', ':', '[', ']', '.', '..', ' ', '\t', '\u00e9', '\uD83D', 'a', '0', '\u0000', '\uFFFF', '//', 'xn--'];
  var parsed = 0;
  for (var i = 0; i < 400; i++) {
    var s = '', n = 1 + rnd(8);
    while (n--) s += alphabet[rnd(alphabet.length)];
    var base = i % 3 === 0 ? 'http://example.com/a/b?c#d' : i % 3 === 1 ? 'file:///C:/x' : undefined;
    try {
      var u = new URL(s, base);
      parsed++;
      u.protocol = s; u.host = s; u.port = s; u.pathname = s; u.search = s; u.hash = s; u.username = s; u.href;
      u.searchParams.append(s, s);
      new URLSearchParams(s).sort();
      new URL(u.href);
    } catch (e) { assert_true(e instanceof TypeError, String(e)); }
  }
  assert_greater_than(parsed, 20);
}, 'URL parsing and setters over corrupted input');

test(function() {
  var bytes = new Uint8Array(256);
  for (var i = 0; i < 256; i++) bytes[i] = (i * 37 + 11) & 255;
  ['utf-8', 'utf-16le', 'utf-16be', 'gb18030', 'big5', 'euc-jp', 'iso-2022-jp', 'shift_jis', 'euc-kr', 'windows-1252', 'x-user-defined', 'ibm866'].forEach(function(label) {
    [false, true].forEach(function(fatal) {
      var d = new TextDecoder(label, {fatal: fatal});
      for (var cut = 0; cut < 256; cut += 17) {
        try { d.decode(bytes.subarray(cut, cut + 40), {stream: cut % 2 === 0}); } catch (e) { assert_true(fatal && e instanceof TypeError, String(e)); }
      }
      try { d.decode(); } catch (e) { assert_true(e instanceof TypeError); }
    });
  });
  var e = new TextEncoder();
  for (var n = 0; n < 12; n++) {
    var r = e.encodeInto('a\u00e9\u20ac\uD83D\uDE00\uD800', new Uint8Array(n));
    assert_less_than_equal(r.written, n);
  }
}, 'TextDecoder and TextEncoder over every encoding and cut');

test(function() {
  var b = new Blob(['0123456789']);
  var extremes = [0, 1, -1, 5, -5, 10, 11, -11, 2147483647, -2147483648, 9007199254740991, -9007199254740991, Infinity, -Infinity, NaN, 1e30];
  extremes.forEach(function(a) {
    extremes.forEach(function(z) {
      var s = b.slice(a, z);
      assert_less_than_equal(s.size, 10);
      assert_greater_than_equal(s.size, 0);
    });
  });
  var fd = new FormData();
  for (var i = 0; i < 100; i++) fd.append('k' + (i % 7), i % 2 ? 'v' : new Blob([String(i)]));
  fd.set('k3', 'x'); fd.delete('k1');
  assert_equals(fd.getAll('k3').length, 1);
  var r = new FileReader();
  r.readAsArrayBuffer(new Blob([]));
  r.abort(); r.abort();
}, 'Blob.slice extremes and FormData churn');

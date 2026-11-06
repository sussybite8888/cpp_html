// Hand-ported from web-platform-tests/wpt encoding/ (textencoder-constructor-non-utf, textencoder-utf16-surrogates,
// encodeInto, textdecoder-fatal, textdecoder-ignorebom, textdecoder-streaming, textdecoder-labels subset).
function bytes() { return new Uint8Array(Array.prototype.slice.call(arguments)); }

test(function() {
  var e = new TextEncoder();
  assert_equals(e.encoding, 'utf-8');
  assert_array_equals(e.encode('Aé€😀'), [0x41, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80]);
  assert_array_equals(e.encode(), []);
  assert_array_equals(e.encode('\uD800'), [0xEF, 0xBF, 0xBD], 'lone surrogate');
  assert_array_equals(e.encode('a\uDC00b'), [0x61, 0xEF, 0xBF, 0xBD, 0x62]);
  assert_true(e.encode('x') instanceof Uint8Array);
  assert_throws_js(TypeError, function() { TextEncoder(); });
}, 'TextEncoder.encode');

test(function() {
  var e = new TextEncoder();
  var dest = new Uint8Array(8);
  var r = e.encodeInto('Aé€', dest);
  assert_equals(r.read, 3); assert_equals(r.written, 6);
  assert_array_equals(dest.subarray(0, 6), [0x41, 0xC3, 0xA9, 0xE2, 0x82, 0xAC]);
  dest = new Uint8Array(5);
  r = e.encodeInto('Aé€', dest);
  assert_equals(r.read, 2); assert_equals(r.written, 3, 'a sequence is never split');
  dest = new Uint8Array(4);
  r = e.encodeInto('😀x', dest);
  assert_equals(r.read, 2); assert_equals(r.written, 4);
  dest = new Uint8Array(3);
  r = e.encodeInto('😀', dest);
  assert_equals(r.read, 0); assert_equals(r.written, 0);
  r = e.encodeInto('\uD800', new Uint8Array(3));
  assert_equals(r.read, 1); assert_equals(r.written, 3);
  var buf = new Uint8Array(new ArrayBuffer(10), 2, 4);
  e.encodeInto('abcdefgh', buf);
  assert_array_equals(new Uint8Array(buf.buffer), [0, 0, 0x61, 0x62, 0x63, 0x64, 0, 0, 0, 0], 'writes through the view');
  assert_throws_js(TypeError, function() { e.encodeInto('a', new Uint16Array(2)); });
  assert_throws_js(TypeError, function() { e.encodeInto('a', new ArrayBuffer(2)); });
}, 'TextEncoder.encodeInto');

test(function() {
  var d = new TextDecoder();
  assert_equals(d.encoding, 'utf-8'); assert_false(d.fatal); assert_false(d.ignoreBOM);
  assert_equals(d.decode(bytes(0x68, 0xC3, 0xA9)), 'hé');
  assert_equals(d.decode(), '');
  assert_equals(d.decode(bytes(0xEF, 0xBB, 0xBF, 0x41)), 'A', 'BOM stripped');
  assert_equals(d.decode(bytes(0xFF, 0x41)), '�A');
  assert_equals(d.decode(new Uint8Array([0xE2, 0x82]).buffer), '�');
  assert_equals(new TextDecoder('utf-8', {ignoreBOM: true}).decode(bytes(0xEF, 0xBB, 0xBF, 0x41)), '﻿A');
  assert_true(new TextDecoder('UTF8', {fatal: true}).fatal);
  assert_equals(new TextDecoder(' Latin1 ').encoding, 'windows-1252');
  assert_equals(new TextDecoder('latin1').decode(bytes(0xE9, 0x80)), 'é€');
  assert_equals(new TextDecoder('utf-16le').decode(bytes(0x41, 0, 0x3D, 0xD8, 0x00, 0xDE)), 'A😀');
  assert_equals(new TextDecoder('utf-16be').encoding, 'utf-16be');
  assert_equals(new TextDecoder('shift_jis').decode(bytes(0x82, 0xA0)), 'あ');
  assert_equals(new TextDecoder('euc-kr').decode(bytes(0xB0, 0xA1)), '가');
  assert_equals(new TextDecoder('gbk').encoding, 'gbk');
  assert_equals(new TextDecoder('windows-1251').decode(bytes(0xC0)), 'А');
}, 'TextDecoder.decode');

test(function() {
  assert_throws_js(RangeError, function() { new TextDecoder('nonexistent'); });
  assert_throws_js(RangeError, function() { new TextDecoder('replacement'); });
  assert_throws_js(RangeError, function() { new TextDecoder(''); });
  var d = new TextDecoder('utf-8', {fatal: true});
  assert_throws_js(TypeError, function() { d.decode(bytes(0xFF)); });
  assert_equals(d.decode(bytes(0x41)), 'A', 'usable after an error');
  assert_throws_js(TypeError, function() { d.decode(bytes(0xC3)); }, 'truncated sequence');
  assert_throws_js(TypeError, function() { new TextDecoder().decode({}); });
  assert_throws_js(TypeError, function() { TextDecoder(); });
}, 'TextDecoder errors');

test(function() {
  var d = new TextDecoder();
  var out = d.decode(bytes(0xE2, 0x82), {stream: true});
  out += d.decode(bytes(0xAC), {stream: true});
  out += d.decode(bytes(0x41));
  assert_equals(out, '€A');
  assert_equals(d.decode(bytes(0xE2), {stream: true}), '');
  assert_equals(d.decode(), '�', 'the final flush reports the pending sequence');
  var b = new TextDecoder();
  assert_equals(b.decode(bytes(0xEF, 0xBB), {stream: true}) + b.decode(bytes(0xBF, 0x42), {stream: true}) + b.decode(), 'B', 'a BOM split across chunks');
  var f = new TextDecoder('utf-8', {fatal: true});
  f.decode(bytes(0xE2), {stream: true});
  assert_throws_js(TypeError, function() { f.decode(); });
  var s = new TextDecoder('utf-16le');
  assert_equals(s.decode(bytes(0x41), {stream: true}) + s.decode(bytes(0x00), {stream: true}), 'A');
}, 'TextDecoder streaming');

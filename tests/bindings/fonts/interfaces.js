// FIXTURE: tests/data/fonts/colr-test.ttf (1.9 KB, glyphs A-Y) as a data URL and as bytes.
var FONT_B64 = "AAEAAAAMAIAAAwBAQ09MUt3aenMAAARAAAAC00NQQUzX/iN5AAAHFAAAAFRPUy8yRYVGQQAAAUgAAABgY21hcAARAKwAAAHoAAAANGdseWalzZpWAAACXAAAAKRoZWFkMQlnDgAAAMwAAAA2aGhlYQduA4YAAAEEAAAAJGhtdHgGQADIAAABqAAAAEBsb2NhBG8EmQAAAhwAAABAbWF4cAAhABIAAAEoAAAAIG5hbWXKhfAAAAADAAAAAGxwb3N00dIjFQAAA2wAAADUAAEAAAABAAAdPvY2Xw889QADA+gAAAAA5wWRIwAAAADnBZEjAGQAZAOEA4QAAAADAAIAAAAAAAAAAQAAA4T/OAAAA+gAZABkA4QAAQAAAAAAAAAAAAAAAAAAAAEAAQAAAB8AEAABAAAAAAACAAAAAAAAAAAAAAAAAAAAAAADA+gBkAAFAAQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAA/Pz8/AAAAQQBZA4T/OAAAA4QAyAAAAAAAAAAAAAAAAAAAACAAAAPoAAAAZABkAGQAZAGQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACAAAAAwAAABQAAwABAAAAFAAEACAAAAAEAAQAAQAAAFn//wAAAEH////FAAEAAAAAAAAAAAANACoAOABFAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgBSAFIAUgABAGQAZAOEA4QAAwAANxEhEWQDIGQDIPzgAAEAZABkA4QDhAAPAAABNCcmIyIHBhUUFxYzMjc2A4R1daamdXV1daamdXUB9KZ1dXV1pqZ1dXV1AAABAGQAZAOEA4QAAgAANwEBZAGQAZBkAyD84AAAAQBkAZADhAJYAAMAABM1IRVkAyABkMjIAAABAZABkAJYAlgAAwAAATUzFQGQyAGQyMgAAAAABAA2AAEAAAAAAAEACwAAAAEAAAAAAAIABwALAAMAAQQJAAEAFgASAAMAAQQJAAIADgAoQ3BwSHRtbFRlc3RSZWd1bGFyAEMAcABwAEgAdABtAGwAVABlAHMAdABSAGUAZwB1AGwAYQByAAIAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAHwAAAQIBAwEEAF8BBQEGAQcBCAEJAQoBCwEMAQ0BDgEPARABEQESARMBFAEVARYBFwEYARkBGgEbARwBHQEeAnNxBGNpcmMDdHJpA2RvdANnX0EDZ19CA2dfQwNnX0QDZ19FA2dfRgNnX0cDZ19IA2dfSQNnX0oDZ19LA2dfTANnX00DZ19OA2dfTwNnX1ADZ19RA2dfUgNnX1MDZ19UA2dfVQNnX1YDZ19XA2dfWANnX1kAAQABAAAAIgAAACgAAgAAADAAAAKcAAACvgAAAAAAAAAAAAYAAAACAAEAAAACAAIAAAAYAAcAAAIpAAgAAAHjAAkAAACUAAoAAAC5AAsAAADeAAwAAAEDAA0AAAEuAA4AAAFVAA8AAAF6ABAAAAGCABEAAAGKABIAAAGWABMAAAGmABQAAAG0ABUAAAHAABYAAAHIABcAAAHQABgAAAIIABkAAAIWABoAAAI0ABsAAAI6ABwAAAI9AB0AAAJIAB4AAAJNCgAABgABBAAAEABkAGQDhABkAGQDhAEAAgAAAABAABAAAAJAAAoAAAYAAQQAABAAZABkA4QAZABkA4QCAAIAAAAAQAAQAAACQAAKAAAGAAIGAAAQAfQB9AAAAfQB9AGQAAACAAAAA0AAQAAAAUAACgAABgABBgAAEAEsAfQAMgJYAfQBLAAAAwAAAANAACAAAAFAAEAAAAJAAAoAAAYAAggAAAwB9AH00AAwAAAAAwAAAABAACAAAANAAEAAAAJAAAwAAAcAAA0KAAEiAAQAAIAAAAAAAAAAAAAAAQAAAPoAAAAAAAAOAAA0AGT/nBAAAKcgAEAAEgAA7iAAMAAAZABkGgAACgqrAfQB9AoAAEkABBwAAAgHHAAACgAAmgABHgAAdQAABVUB9AH0IAAAUAUAAGkgAABICAAAYSAAAAgXAAATCgAABgADAgADQAAKAAAGAAEEAAAQAGQAZAOEAGQAZAOEAAACAAAAAEAAQAAAAkAAIAAACAsAACEKAABuAAIgAAAIDQAAEwoAAAYAAwIAAiAACgAABgABAgAAQAABAgAAAAALAAcKAAAGAAEC//9AAAIAAUAABAAAEADIAMgDIADIAMgDIAAAAgAAAANAAEAAAAJAAAAAAAIAAAAMAAAAFwoAAAYAAQIAAkAACgAABgADAgAAIAABAAAAAQAdAB4AAAwBAMgAyAMgAyAAAAEABgACAAwAAAAcAAAABgAAAEwAAAAAAAAAAC4u4/9Asi7/5kwm/xrZ//8AAACA/////4CA//+A5mb//5mA/2by//////+AAAAA/wAAAAEAAAAC";
var FONT_URL = "data:font/ttf;base64," + FONT_B64;
function fontBytes() {  // base64 decoding by hand: atob is not part of this package
  var alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", out = [], bits = 0, n = 0;
  for (var i = 0; i < FONT_B64.length; i++) {
    var v = alphabet.indexOf(FONT_B64[i]);
    if (v < 0) continue;
    bits = (bits << 6) | v;
    n += 6;
    if (n >= 8) { n -= 8; out.push((bits >> n) & 255); bits &= (1 << n) - 1; }
  }
  return new Uint8Array(out);
}

// CSS Font Loading 3 §2 FontFace, §4 FontFaceSet, FontFaceSetLoadEvent and Document.fonts: IDL surface, defaults,
// descriptor normalization, setlike behaviour, event objects and error handling. Hand-written after
// web-platform-tests css/css-font-loading/*.

test(function() {
  assert_equals(typeof FontFace, 'function');
  assert_equals(typeof FontFaceSet, 'function');
  assert_equals(typeof FontFaceSetLoadEvent, 'function');
  assert_true(document.fonts instanceof FontFaceSet);
  assert_true(document.fonts instanceof EventTarget);
  assert_equals(document.fonts, document.fonts, 'document.fonts is the same object');
  assert_equals(Object.prototype.toString.call(document.fonts), '[object FontFaceSet]');
  assert_throws_js(TypeError, function() { new FontFaceSet(); }, 'FontFaceSet has no constructor');
  assert_true('onloading' in document.fonts && 'onloadingdone' in document.fonts && 'onloadingerror' in document.fonts);
  assert_equals(document.fonts.onloading, null);
}, 'interfaces and Document.fonts');

test(function() {
  var f = new FontFace('Foo Bar', 'url(x.woff2)');
  assert_true(f instanceof FontFace);
  assert_equals(f.family, '"Foo Bar"');
  assert_equals(new FontFace('Foo', 'url(x)').family, 'Foo');
  assert_equals(new FontFace('"Q"', 'url(x)').family, '"\\"Q\\""', 'quotes are part of the literal name');
  assert_equals(f.style, 'normal');
  assert_equals(f.weight, 'normal');
  assert_equals(f.stretch, 'normal');
  assert_equals(f.unicodeRange, 'U+0-10FFFF');
  assert_equals(f.featureSettings, 'normal');
  assert_equals(f.variationSettings, 'normal');
  assert_equals(f.display, 'auto');
  assert_equals(f.ascentOverride, 'normal');
  assert_equals(f.descentOverride, 'normal');
  assert_equals(f.lineGapOverride, 'normal');
  assert_equals(f.status, 'unloaded');
  assert_true(f.loaded instanceof Promise);
  assert_equals(f.loaded, f.loaded, 'loaded is the same promise');
}, 'FontFace defaults');

test(function() {
  assert_throws_js(TypeError, function() { new FontFace(); });
  assert_throws_js(TypeError, function() { new FontFace('a'); });
  assert_equals(new FontFace('a', {}).status, 'error', 'an object that is no BufferSource is converted to a string, which is no src');
  assert_throws_js(TypeError, function() { FontFace('a', 'url(x)'); }, 'needs new');
}, 'FontFace constructor arguments');

test(function() {
  var f = new FontFace('A', 'url(x)', {weight: '100 900', style: 'oblique 10deg 20deg', stretch: '75% 125%',
    unicodeRange: 'U+0-7F, u+400-4ff', display: 'swap', ascentOverride: '90%', descentOverride: '10%',
    lineGapOverride: '0%', featureSettings: '"liga" 0', variationSettings: '"wght" 500'});
  assert_equals(f.weight, '100 900');
  assert_equals(f.style, 'oblique 10deg 20deg');
  assert_equals(f.stretch, '75% 125%');
  assert_equals(f.unicodeRange, 'U+0-7F, U+400-4FF');
  assert_equals(f.display, 'swap');
  assert_equals(f.ascentOverride, '90%');
  assert_equals(f.descentOverride, '10%');
  assert_equals(f.lineGapOverride, '0%');
  assert_equals(f.featureSettings, '"liga" 0');
  assert_equals(f.variationSettings, '"wght" 500');
  assert_equals(f.status, 'unloaded');
}, 'descriptors are normalized');

promise_test(function(t) {
  var bad = [{weight: 'heavy'}, {style: 'slanted'}, {stretch: '-5%'}, {unicodeRange: 'U+zz'}, {display: 'now'},
             {ascentOverride: '-4%'}, {featureSettings: 'liga'}];
  var faces = bad.map(function(d) { return new FontFace('A', 'url(x)', d); });
  faces.push(new FontFace('A', 'nonsense'));
  faces.push(new FontFace('A', 'url(x) format(svg)'));
  faces.forEach(function(f) { assert_equals(f.status, 'error'); });
  return Promise.all(faces.map(function(f) {
    return promise_rejects_dom(t, 'SyntaxError', f.loaded);
  }));
}, 'an invalid descriptor, family or src makes the face an error with a SyntaxError');

test(function() {
  var f = new FontFace('A', 'url(x)');
  f.weight = '700';
  assert_equals(f.weight, '700');
  f.family = 'B C';
  assert_equals(f.family, '"B C"');
  f.unicodeRange = 'U+41';
  assert_equals(f.unicodeRange, 'U+41');
  assert_throws_dom('SyntaxError', function() { f.weight = 'nope'; });
  assert_equals(f.weight, '700', 'a failed set leaves the value');
  assert_throws_dom('SyntaxError', function() { f.display = 'sometimes'; });
  f.family = 'serif';
  assert_equals(f.family, '"serif"', 'the family is a literal name, quoted when it is not a plain identifier');
  f.status = 'loaded';
  assert_equals(f.status, 'unloaded', 'status is read-only');
}, 'descriptor setters');

test(function() {
  var f = new FontFace('Buf', fontBytes());
  assert_equals(f.status, 'loaded', 'valid bytes load at once');
  var g = new FontFace('Buf', fontBytes().buffer);
  assert_equals(g.status, 'loaded', 'an ArrayBuffer source');
  var h = new FontFace('Buf', new Uint8Array([1, 2, 3, 4]));
  assert_equals(h.status, 'error', 'invalid bytes');
  h.loaded.catch(function() {});
}, 'BufferSource sources');

promise_test(function(t) {
  var f = new FontFace('Buf', fontBytes());
  return f.loaded.then(function(v) { assert_equals(v, f, 'loaded resolves with the face'); });
}, 'loaded resolves with the FontFace');

promise_test(function(t) {
  var f = new FontFace('Buf', new Uint8Array([9, 9, 9]));
  return promise_rejects_dom(t, 'SyntaxError', f.loaded);
}, 'invalid font data in a buffer rejects with a SyntaxError');

test(function() {
  var s = document.fonts;
  var a = new FontFace('SetA', 'url(a)'), b = new FontFace('SetB', 'url(b)'), c = new FontFace('SetC', 'url(c)');
  var base = s.size;
  assert_equals(s.add(a), s, 'add returns the set');
  s.add(b).add(c);
  assert_equals(s.add(a), s, 'adding twice is a no-op');
  assert_equals(s.size, base + 3);
  assert_true(s.has(a) && s.has(b) && s.has(c));
  var seen = [];
  s.forEach(function(face, same, set) { seen.push(face); assert_equals(face, same); assert_equals(set, s); });
  assert_array_equals(seen.slice(base), [a, b, c], 'insertion order');
  assert_array_equals(Array.from(s.values()).slice(base), [a, b, c]);
  assert_array_equals(Array.from(s.keys()).slice(base), [a, b, c]);
  assert_array_equals(Array.from(s).slice(base), [a, b, c]);
  assert_equals(Array.from(s.entries())[base][1], a);
  assert_true(s.delete(b));
  assert_false(s.delete(b), 'deleting an absent face');
  assert_false(s.has(b));
  assert_equals(s.size, base + 2);
  s.clear();
  assert_equals(s.size, 0);
  assert_false(s.has(a));
  assert_throws_js(TypeError, function() { s.add({}); }, 'add needs a FontFace');
  assert_throws_js(TypeError, function() { s.has({}); });
}, 'FontFaceSet is a setlike of FontFace');

test(function() {
  assert_equals(document.fonts.status, 'loaded');
  assert_true(document.fonts.ready instanceof Promise);
  var l = function() {};
  document.fonts.onloading = l;
  assert_equals(document.fonts.onloading, l);
  document.fonts.onloading = 5;
  assert_equals(document.fonts.onloading, null, 'a non-callable value is null');
  document.fonts.onloadingdone = l;
  document.fonts.onloadingerror = l;
  assert_equals(document.fonts.onloadingerror, l);
  document.fonts.onloading = document.fonts.onloadingdone = document.fonts.onloadingerror = null;
}, 'status, ready and event handler attributes');

test(function() {
  var f = new FontFace('Ev', 'url(x)');
  var e = new FontFaceSetLoadEvent('loadingdone', {fontfaces: [f]});
  assert_true(e instanceof Event);
  assert_equals(e.type, 'loadingdone');
  assert_equals(e.bubbles, false);
  assert_equals(e.cancelable, false);
  assert_equals(e.isTrusted, false);
  assert_equals(e.fontfaces.length, 1);
  assert_equals(e.fontfaces[0], f);
  assert_true(Object.isFrozen(e.fontfaces), 'a FrozenArray');
  assert_equals(e.fontfaces, e.fontfaces, '[SameObject]');
  assert_equals(new FontFaceSetLoadEvent('x').fontfaces.length, 0);
  assert_equals(new FontFaceSetLoadEvent('x', {bubbles: true}).bubbles, true);
  assert_throws_js(TypeError, function() { new FontFaceSetLoadEvent(); });
  assert_throws_js(TypeError, function() { new FontFaceSetLoadEvent('x', {fontfaces: [1]}); });
}, 'FontFaceSetLoadEvent');

promise_test(function(t) {
  return promise_rejects_dom(t, 'SyntaxError', document.fonts.load('this is not a font'));
}, 'load() with an unparsable font rejects with a SyntaxError');

test(function() {
  assert_throws_dom('SyntaxError', function() { document.fonts.check(''); });
  assert_throws_dom('SyntaxError', function() { document.fonts.check('12px'); });
  assert_equals(document.fonts.check('12px NoSuchWebFontFamily'), true, 'no web face: nothing to wait for');
  assert_equals(document.fonts.check('bold italic 16px/2 "Quoted Name", serif', 'abc'), true);
}, 'check()');

promise_test(function(t) {
  return document.fonts.load('12px NoSuchWebFontFamily').then(function(r) {
    assert_true(Array.isArray(r));
    assert_equals(r.length, 0);
  });
}, 'load() of an unknown family resolves with an empty list');

test(function() {
  var d = Object.getOwnPropertyDescriptor(FontFace.prototype, 'status');
  assert_true(d.get !== undefined && d.set === undefined);
  assert_true(Object.getOwnPropertyDescriptor(FontFace.prototype, 'weight').set !== undefined);
  ['load', 'features', 'variations', 'palettes'].forEach(function(n) { assert_true(n in FontFace.prototype, n); });
  ['add', 'delete', 'clear', 'has', 'forEach', 'entries', 'keys', 'values', 'load', 'check'].forEach(function(n) {
    assert_equals(typeof FontFaceSet.prototype[n], 'function', n);
  });
  assert_equals(FontFaceSet.prototype[Symbol.iterator], FontFaceSet.prototype.values);
}, 'prototype shape');

promise_test(function(t) {
  var r = document.fonts.ready;
  assert_equals(r, document.fonts.ready, 'ready is the same promise while nothing changes');
  return r.then(function(v) { assert_equals(v, document.fonts); });
}, 'ready resolves with the set');

// FIXTURE: tests/data/fonts/colr-test.ttf (1.9 KB, glyphs A-Y) as a data URL and as bytes.
var FONT_B64 = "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";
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

// CSS-connected faces (Font Loading §2.2): @font-face rules show up in document.fonts, load lazily and obey the
// FontFaceSet rules for CSS-connected faces.
var styles = [];
function addStyle(text) {
  var s = document.createElement('style');
  s.textContent = text;
  document.head.appendChild(s);
  styles.push(s);
  return s;
}
add_completion_callback(function() { styles.forEach(function(s) { s.remove(); }); });

test(function() {
  var before = document.fonts.size;
  var s = addStyle('@font-face { font-family: CssA; src: url(' + FONT_URL + '); font-weight: 700 }' +
                   '@font-face { font-family: CssB; src: url(' + FONT_URL + ') format("truetype") }' +
                   '@font-face { font-family: NoSrc }');
  assert_equals(document.fonts.size, before + 2, 'a rule without src is ignored');
  var faces = Array.from(document.fonts);
  var a = faces.filter(function(f) { return f.family === 'CssA'; })[0];
  assert_true(a !== undefined);
  assert_equals(a.weight, '700');
  assert_equals(a.status, 'unloaded', 'no load before a style needs the font');
  assert_true(document.fonts.has(a));
  s.remove();
  assert_equals(document.fonts.size, before);
}, 'rules appear in document.fonts and leave with their sheet');

test(function() {
  var s = addStyle('@font-face { font-family: CssC; src: url(' + FONT_URL + ') }');
  var c = Array.from(document.fonts).filter(function(f) { return f.family === 'CssC'; })[0];
  assert_false(document.fonts.delete(c), 'a CSS-connected face cannot be deleted');
  assert_true(document.fonts.has(c));
  var n = document.fonts.size;
  document.fonts.clear();
  assert_true(document.fonts.has(c), 'clear() keeps CSS-connected faces');
  s.remove();
}, 'CSS-connected faces stay in the set');

promise_test(function(t) {
  var s = addStyle('@font-face { font-family: CssLoad; src: url(' + FONT_URL + ') }');
  var f = Array.from(document.fonts).filter(function(x) { return x.family === 'CssLoad'; })[0];
  assert_equals(document.fonts.check('16px CssLoad'), false);
  return document.fonts.load('16px CssLoad').then(function(faces) {
    assert_array_equals(faces, [f]);
    assert_equals(f.status, 'loaded');
    assert_equals(document.fonts.check('16px CssLoad'), true);
    return f.loaded;
  }).then(function(v) { assert_equals(v, f); s.remove(); });
}, 'document.fonts.load() loads a CSS-connected face');

test(function() {
  var s = addStyle('@font-face { font-family: "Quote d"; src: local("Nope"), url(' + FONT_URL + ') }');
  var f = Array.from(document.fonts).filter(function(x) { return x.family === '"Quote d"'; })[0];
  assert_true(f !== undefined);
  assert_equals(document.fonts.check('16px "Quote d"'), false);
  assert_equals(document.fonts.check("16px 'quote D'"), false, 'family names match case-insensitively');
  s.remove();
}, 'family names in quotes and case-insensitive matching');

test(function() {
  var s = addStyle('@font-face { font-family: Mut; src: url(' + FONT_URL + ') }');
  var f = Array.from(document.fonts).filter(function(x) { return x.family === 'Mut'; })[0];
  s.sheet.deleteRule(0);
  assert_false(document.fonts.has(f), 'a deleted rule disconnects its face');
  s.sheet.insertRule('@font-face { font-family: Mut2; src: url(' + FONT_URL + ') }', 0);
  assert_equals(Array.from(document.fonts).filter(function(x) { return x.family === 'Mut2'; }).length, 1);
  s.remove();
}, 'CSSOM changes to @font-face rules update the set');

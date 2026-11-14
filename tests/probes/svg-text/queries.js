// svg-text probe: SVGTextContentElement queries and getBBox of the text layouts in queries.html (Chrome reference for
// src/svg/test/svg_text_test.cpp, which renders the same page and compares every number). Each entry is a JSON string so
// the reference stays one line per element.
await new Promise((r) => setTimeout(r, 50));
var r = (v) => Math.round(v * 1000) / 1000;
var rect = (b) => [r(b.x), r(b.y), r(b.width), r(b.height)];
var out = {};
for (var e of document.querySelectorAll('text, tspan, textPath')) {
  if (!e.id) continue;
  var o = {bbox: rect(e.getBBox()), n: e.getNumberOfChars(), len: r(e.getComputedTextLength())};
  var chars = [];
  for (var i = 0; i < o.n; i++) {
    var s = e.getStartPositionOfChar(i), en = e.getEndPositionOfChar(i);
    chars.push([r(s.x), r(s.y), r(en.x), r(en.y), rect(e.getExtentOfChar(i)), r(e.getRotationOfChar(i))]);
  }
  o.chars = chars;
  if (o.n > 2) o.sub12 = r(e.getSubStringLength(1, 2));
  out[e.id] = JSON.stringify(o);
}
var t = document.getElementById('plain');
var p0 = t.getStartPositionOfChar(1);
out.charAt = JSON.stringify([t.getCharNumAtPosition({x: p0.x + 1, y: p0.y - 5}), t.getCharNumAtPosition({x: 0, y: 0}),
              document.getElementById('nested').getCharNumAtPosition({x: 30, y: 232})]);
return out;

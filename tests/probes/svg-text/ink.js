// svg-text probe: getBBox of SVG text covers glyph ink beyond the character cells (negative side bearing, italic overhang, accents).
var r2 = (b) => [b.x, b.y, b.width, b.height].map(v => Math.round(v*1000)/1000);
var out = {};
for (var id of ['a','b','c','d','e','f']) { var t = document.getElementById(id); out[id] = JSON.stringify({bbox: r2(t.getBBox()), ext: r2(t.getExtentOfChar(0))}); }
return out;

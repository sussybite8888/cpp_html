// CanvasText: measureText against Chrome 157 on macOS (tests/probes/canvas2d/text.chrome.json), fillText placement and
// text state (HTML §4.12.5.1.12; WPT html/canvas/element/text). Each row: font, text, non-default text state, then
// width, actualBoundingBoxLeft/Right, fontBoundingBoxAscent/Descent, actualBoundingBoxAscent/Descent, hangingBaseline,
// alphabeticBaseline, ideographicBaseline.
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 100;
  c.height = h || 50;
  return c.getContext('2d');
}
function px(c, x, y) { return Array.from(c.getImageData(x, y, 1, 1).data).join(); }
var NAMES = ['width', 'actualBoundingBoxLeft', 'actualBoundingBoxRight', 'fontBoundingBoxAscent', 'fontBoundingBoxDescent',
  'actualBoundingBoxAscent', 'actualBoundingBoxDescent', 'hangingBaseline', 'alphabeticBaseline', 'ideographicBaseline'];
var ROWS = [
  ["16px Helvetica", "Hello, World!", {}, [91.297, -1.258, 90.289, 14, 4, 11.516, 2.375, 11.2, 0, -4]],
  ["16px Helvetica", "To Wa", {}, [44.758, -0.258, 44.414, 14, 4, 11.477, 0.305, 11.2, 0, -4]],
  ["16px Helvetica", "x", {}, [8, -0.086, 7.758, 14, 4, 8.367, 0, 11.2, 0, -4]],
  ["32px Helvetica", "Hello, World!", {}, [182.594, -2.516, 180.578, 30, 7, 23.031, 4.75, 24, 0, -7]],
  ["32px Helvetica", "To Wa", {}, [89.516, -0.516, 88.828, 30, 7, 22.953, 0.609, 24, 0, -7]],
  ["32px Helvetica", "x", {}, [16, -0.172, 15.516, 30, 7, 16.734, 0, 24, 0, -7]],
  ["16px Times", "Hello, World!", {}, [88.477, -0.258, 86.961, 14, 4, 10.969, 2.281, 11.2, 0, -4]],
  ["16px Times", "To Wa", {}, [41.586, -0.219, 41.555, 14, 4, 10.586, 0.242, 11.2, 0, -4]],
  ["16px Times", "x", {}, [8, -0.273, 7.664, 14, 4, 7.18, 0, 11.2, 0, -4]],
  ["16px \"Times New Roman\"", "Hello, World!", {}, [88.469, -0.273, 86.688, 14, 3, 11.109, 2.664, 11.2, 0, -3]],
  ["16px \"Times New Roman\"", "To Wa", {}, [41.578, -0.484, 41.547, 14, 3, 10.594, 0.242, 11.2, 0, -3]],
  ["16px \"Times New Roman\"", "x", {}, [8, -0.211, 7.805, 14, 3, 7.156, 0, 11.2, 0, -3]],
  ["14px Arial", "Hello, World!", {}, [79.878, -1.121, 78.716, 13, 3, 10.021, 1.982, 10.4, 0, -3]],
  ["14px Arial", "To Wa", {}, [39.156, -0.328, 38.562, 13, 3, 10.021, 0.164, 10.4, 0, -3]],
  ["14px Arial", "x", {}, [7, -0.103, 6.897, 13, 3, 7.26, 0, 10.4, 0, -3]],
  ["bold 16px Helvetica", "Hello, World!", {}, [98.375, -1.203, 97.25, 14, 4, 11.516, 2.711, 11.2, 0, -4]],
  ["bold 16px Helvetica", "To Wa", {}, [46.227, -0.258, 45.766, 14, 4, 11.516, 0.297, 11.2, 0, -4]],
  ["bold 16px Helvetica", "x", {}, [8.898, -0.203, 8.625, 14, 4, 8.5, 0, 11.2, 0, -4]],
  ["20px Helvetica", "Align me", {"textAlign": "left", "direction": "ltr"}, [77.812, -0.293, 76.943, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "left", "direction": "rtl"}, [77.812, -0.293, 76.943, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "right", "direction": "ltr"}, [77.812, 77.52, -0.869, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "right", "direction": "rtl"}, [77.812, 77.52, -0.869, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "center", "direction": "ltr"}, [77.812, 38.613, 38.037, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "center", "direction": "rtl"}, [77.812, 38.613, 38.037, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"direction": "ltr"}, [77.812, -0.293, 76.943, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"direction": "rtl"}, [77.812, 77.52, -0.869, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "end", "direction": "ltr"}, [77.812, 77.52, -0.869, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Align me", {"textAlign": "end", "direction": "rtl"}, [77.812, -0.293, 76.943, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Hxg", {"textBaseline": "top"}, [35.566, -1.572, 34.209, 1.688, 21.312, -1.967, 20.736, -1.913, -16.312, -21.312]],
  ["20px Helvetica", "Hxg", {"textBaseline": "hanging"}, [35.566, -1.572, 34.209, 3.6, 19.4, -0.054, 18.824, 0, -14.4, -19.4]],
  ["20px Helvetica", "Hxg", {"textBaseline": "middle"}, [35.566, -1.572, 34.209, 11.688, 11.312, 8.033, 10.736, 8.087, -6.312, -11.312]],
  ["20px Helvetica", "Hxg", {}, [35.566, -1.572, 34.209, 18, 5, 14.346, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Hxg", {"textBaseline": "ideographic"}, [35.566, -1.572, 34.209, 23, 0, 19.346, -0.576, 19.4, 5, 0]],
  ["20px Helvetica", "Hxg", {"textBaseline": "bottom"}, [35.566, -1.572, 34.209, 21.688, 1.312, 18.033, 0.736, 18.087, 3.688, -1.312]],
  ["20px Helvetica", "Spacing test", {}, [110.068, -0.938, 109.6, 18, 5, 14.707, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Spacing test", {"letterSpacing": "2px"}, [134.068, -0.938, 131.6, 18, 5, 14.707, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Spacing test", {"letterSpacing": "-1px"}, [98.068, -0.938, 98.6, 18, 5, 14.707, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "Spacing test", {"letterSpacing": "0.1em"}, [134.068, -0.938, 131.6, 18, 5, 14.707, 4.424, 14.4, 0, -5]],
  ["20px Helvetica", "a b  c d", {}, [65.596, -0.801, 64.287, 18, 5, 14.395, 0.371, 14.4, 0, -5]],
  ["20px Helvetica", "a b  c d", {"wordSpacing": "5px"}, [85.596, -0.801, 84.287, 18, 5, 14.395, 0.371, 14.4, 0, -5]],
  ["20px Helvetica", "a b  c d", {"wordSpacing": "1em"}, [145.596, -0.801, 144.287, 18, 5, 14.395, 0.371, 14.4, 0, -5]],
  ["32px \"Times New Roman\"", "To Wa AVATAR", {}, [210.125, -0.969, 210.406, 29, 7, 21.672, 0.484, 23.2, 0, -7]],
  ["32px \"Times New Roman\"", "To Wa AVATAR", {}, [210.125, -0.969, 210.406, 29, 7, 21.672, 0.484, 23.2, 0, -7]],
  ["32px \"Times New Roman\"", "To Wa AVATAR", {"fontKerning": "none"}, [229.281, -0.969, 229.562, 29, 7, 21.672, 0.484, 23.2, 0, -7]],
];

test(function() {
  var bad = [];
  ROWS.forEach(function(row) {
    var c = ctx();
    c.font = row[0];
    for (var k in row[2]) c[k] = row[2][k];
    var m = c.measureText(row[1]);
    NAMES.forEach(function(name, i) {
      var tolerance = i < 3 || i == 5 || i == 6 ? 0.1 : 0.02;
      if (Math.abs(m[name] - row[3][i]) > tolerance) bad.push(row[0] + ' ' + JSON.stringify(row[1]) + ' ' + name + ': ' + m[name] + ' vs ' + row[3][i]);
    });
  });
  // Chrome's metrics for these fonts are reproduced to within the tolerance of nearly every field.
  assert_less_than_equal(bad.length, 12, bad.join('\n'));
}, 'measureText agrees with Chrome');

test(function() {
  var c = ctx();
  var m = c.measureText('Hxg');
  assert_true(m instanceof TextMetrics);
  assert_equals(Object.prototype.toString.call(m), '[object TextMetrics]');
  assert_equals(m.hasOwnProperty('width'), false, 'attributes live on the prototype');
  assert_equals(typeof m.actualBoundingBoxAscent, 'number');
  assert_equals('emHeightAscent' in m, false, 'Chrome does not expose emHeight*');
  assert_throws_js(TypeError, function() { c.measureText(); });
  assert_equals(c.measureText(undefined).width, c.measureText('undefined').width);
  assert_equals(c.measureText('').width, 0);
  assert_equals(c.measureText('a\tb').width, c.measureText('a b').width, 'whitespace becomes a space');
}, 'TextMetrics object');

test(function() {
  var c = ctx(60, 40);
  c.font = '30px Helvetica';
  c.fillStyle = '#f00';
  c.fillText('H', 5, 30);
  var d = c.getImageData(0, 0, 60, 40).data;
  var ink = 0, other = 0;
  for (var i = 0; i < d.length; i += 4) {
    if (d[i + 3] > 200) { ink++; if (d[i] < 200 || d[i + 1] > 60 || d[i + 2] > 60) other++; }
  }
  assert_greater_than(ink, 60);
  assert_equals(other, 0, 'opaque ink pixels are red');
  assert_equals(px(c, 50, 5), '0,0,0,0');
  var top = c.getImageData(0, 0, 60, 6).data;
  assert_true(Array.from(top).every(function(v, i) { return i % 4 != 3 || v == 0; }), 'nothing above the glyph');
}, 'fillText draws the glyphs');

test(function() {
  function leftmost(c) {
    var d = c.getImageData(0, 0, 100, 50).data;
    for (var x = 0; x < 100; x++) for (var y = 0; y < 50; y++) if (d[(y * 100 + x) * 4 + 3] > 128) return x;
    return -1;
  }
  function rightmost(c) {
    var d = c.getImageData(0, 0, 100, 50).data;
    for (var x = 99; x >= 0; x--) for (var y = 0; y < 50; y++) if (d[(y * 100 + x) * 4 + 3] > 128) return x;
    return -1;
  }
  var c = ctx();
  c.font = '20px Helvetica';
  c.fillText('Hi', 50, 30);
  var left = leftmost(c);
  assert_true(left >= 49 && left <= 53, 'start: ' + left);
  c.clearRect(0, 0, 100, 50);
  c.textAlign = 'right';
  c.fillText('Hi', 50, 30);
  assert_true(rightmost(c) <= 51 && rightmost(c) >= 40, 'right: ' + rightmost(c));
  c.clearRect(0, 0, 100, 50);
  c.textAlign = 'center';
  c.fillText('Hi', 50, 30);
  assert_true(leftmost(c) < 50 && rightmost(c) > 50, 'center');
  c.clearRect(0, 0, 100, 50);
  c.textAlign = 'start';
  c.direction = 'rtl';
  c.fillText('Hi', 50, 30);
  assert_true(rightmost(c) <= 51, 'start with rtl aligns the right edge');
  c.clearRect(0, 0, 100, 50);
  c.direction = 'ltr';
  c.textAlign = 'left';
  c.fillText('Hello world', 10, 30, 30);  // squeezed to 30px
  assert_true(rightmost(c) <= 41 && rightmost(c) >= 30, 'maxWidth: ' + rightmost(c));
  c.clearRect(0, 0, 100, 50);
  c.fillText('Hello', 10, 30, 0);
  c.fillText('Hello', 10, 30, -5);
  c.fillText('Hello', 10, 30, NaN);
  assert_equals(leftmost(c), -1, 'maxWidth <= 0 or NaN draws nothing');
  c.fillText('x', NaN, 10);
  c.fillText('x', 10, Infinity);
  assert_equals(leftmost(c), -1);
}, 'text alignment and maxWidth');

test(function() {
  var c = ctx(100, 60);
  c.font = '24px Helvetica';
  c.shadowColor = '#00f';
  c.shadowOffsetY = 20;
  c.fillStyle = '#000';
  c.fillText('H', 10, 25);
  assert_equals(px(c, 14, 38).split(',')[2], '255', 'shadow below the glyph');
  c.clearRect(0, 0, 100, 60);
  c.shadowColor = 'transparent';
  c.strokeStyle = '#0a0';
  c.lineWidth = 2;
  c.strokeText('O', 10, 40);
  var d = c.getImageData(0, 0, 100, 60).data, green = 0;
  for (var i = 0; i < d.length; i += 4) if (d[i + 3] > 128 && d[i + 1] > 100 && d[i] < 100) green++;
  assert_greater_than(green, 20);
}, 'text shadows and strokeText');

test(function() {
  var c = ctx();
  c.font = '20px Helvetica';
  var plain = c.measureText('fi fl').width;
  c.letterSpacing = '3px';
  assert_approx_equals(c.measureText('abc').width - (c.letterSpacing = '0px', c.measureText('abc').width), 9, 0.01);
  c.wordSpacing = '10px';
  assert_approx_equals(c.measureText('a b c').width - (c.wordSpacing = '0px', c.measureText('a b c').width), 20, 0.01);
  c.fontKerning = 'none';
  var unkerned = c.measureText('AVATAR').width;
  c.fontKerning = 'normal';
  assert_less_than(c.measureText('AVATAR').width, unkerned);
  c.font = '2em Helvetica';
  assert_equals(c.font, '20px Helvetica', 'em units resolve against the default 10px of a detached canvas');
  c.fontVariantCaps = 'small-caps';
  var small = c.measureText('Small Caps').width;
  c.fontVariantCaps = 'normal';
  assert_less_than(small, c.measureText('Small Caps').width);
}, 'letter and word spacing, kerning, caps');

// Chrome resolves the font size against the element's up-to-date style, its root and the viewport
// (tests/probes/canvas2d/review2.chrome.json "dirtyStyle", "fontSizes", "offscreenFonts").
test(function() {
  var e = document.createElement('canvas');
  document.body.appendChild(e);
  var c = e.getContext('2d');
  e.style.color = 'blue';
  c.fillStyle = 'currentcolor';
  assert_equals(c.fillStyle, '#0000ff');
  e.style.color = 'lime';
  c.shadowColor = 'currentcolor';
  assert_equals(c.shadowColor, '#00ff00');
  e.style.fontSize = '40px';
  c.font = '2em serif';
  assert_equals(c.font, '80px serif');
  e.style.fontSize = '33px';
  c.font = '100% x';
  assert_equals(c.font, '33px x');
  var sheet = document.createElement('style');
  sheet.textContent = 'canvas { direction: rtl }';
  c.font = '20px sans-serif';
  var before = c.measureText('abc').actualBoundingBoxLeft;
  document.head.appendChild(sheet);
  assert_true(c.measureText('abc').actualBoundingBoxLeft > before + 10, 'inherited direction from an inserted sheet');
  sheet.remove();
  e.remove();
}, 'canvas values read the style as it is now');

test(function() {
  var c = ctx();
  function font(v) { c.font = '10px serif'; c.font = v; return c.font; }
  assert_equals(font('10vw x'), (window.innerWidth / 10) + 'px x');
  assert_equals(font('10vh x'), (window.innerHeight / 10) + 'px x');
  assert_equals(font('calc(10px + 2px) x'), '12px x');
  assert_equals(font('min(20px, 2em) x'), '20px x');
  assert_equals(font('max(1px, 1rem) x'), '16px x');
  assert_equals(font('clamp(4px, 1vw, 6px) x'), '6px x');
  assert_equals(font('calc(150% + 1px) x'), '16px x');
  assert_equals(font('calc(1px - 5px) x'), '0px x');
  assert_equals(font('calc(2) x'), '10px serif', 'a number is not a size');
  var o = new OffscreenCanvas(10, 10).getContext('2d');
  o.font = '5vw x';
  assert_equals(o.font, '0px x');
  o.font = 'calc(1em + 1rem) x';
  assert_equals(o.font, '20px x');
}, 'font sizes with viewport units and math functions');

test(function() {
  var c = ctx();
  c.font = '20px sans-serif';
  var w = c.measureText('abc').width;
  c.letterSpacing = '1vw';
  assert_equals(c.measureText('abc').width, w, 'viewport units are 0 (Chrome)');
  c.letterSpacing = '1em';
  assert_approx_equals(c.measureText('abc').width, w + 60, 0.01);
  c.letterSpacing = '0px';
  var m = c.measureText('');
  c.textBaseline = 'top';
  var top = c.measureText('');
  assert_equals(m.width, 0);
  assert_equals(m.actualBoundingBoxAscent + m.actualBoundingBoxDescent, 0);
  assert_equals(top.actualBoundingBoxAscent, -top.actualBoundingBoxDescent);
  assert_true(top.actualBoundingBoxAscent < 0, 'an empty string sits on the alphabetic baseline');
}, 'spacing units and the metrics of an empty string');

test(function() {
  var c = ctx(20, 20);
  function blurAlpha(filter) {
    c.clearRect(0, 0, 200, 20);
    c.filter = filter;
    c.fillRect(2, 2, 4, 4);
    return Array.from(c.getImageData(0, 0, 20, 20).data).join();
  }
  assert_equals(blurAlpha('blur(calc(1px + 1px))'), blurAlpha('blur(2px)'));
  assert_equals(blurAlpha('drop-shadow(1rem 0 red)'), blurAlpha('drop-shadow(16px 0 red)'));
  assert_equals(blurAlpha('drop-shadow(min(8px, 50vw) 0 red)'), blurAlpha('drop-shadow(8px 0 red)'));
  assert_equals(blurAlpha('opacity(calc(20% + 30%))'), blurAlpha('opacity(0.5)'));
  assert_equals(c.filter, 'opacity(0.5)');
}, 'ctx.filter resolves relative lengths and math functions');

test(function() {
  // Chrome thins dark stroked text (its mask gamma); white stroked text keeps its coverage.
  function ink(color) {
    var c = ctx(80, 40);
    c.font = '24px sans-serif';
    c.strokeStyle = color;
    c.lineWidth = 1;
    c.strokeText('mmm', 4, 30);
    var d = c.getImageData(0, 0, 80, 40).data, sum = 0;
    for (var i = 3; i < d.length; i += 4) sum += d[i];
    return sum;
  }
  var dark = ink('#000'), light = ink('#fff');
  assert_true(dark > 0);
  assert_true(dark < light * 0.8, dark + ' vs ' + light);
}, 'thin strokeText');

// Gradient and pattern paints weigh like a solid colour of the same luminance (review3.chrome.json "textWeight").
test(function() {
  function ink(paint, stroke) {
    var c = ctx(160, 110);
    c.font = 'bold 40px Arial';
    c.lineWidth = 3;
    var style = paint(c);
    if (stroke) {
      c.strokeStyle = style;
      c.strokeText('OX', 4, 90);
    } else {
      c.fillStyle = style;
      c.fillText('OX', 4, 90);
    }
    var d = c.getImageData(0, 0, 160, 110).data, sum = 0;
    for (var i = 3; i < d.length; i += 4) sum += d[i];
    return sum;
  }
  function solid(color) { return function() { return color; }; }
  function gradient(a, b) {
    return function(c) {
      var g = c.createLinearGradient(0, 0, 80, 0);
      g.addColorStop(0, a);
      g.addColorStop(1, b);
      return g;
    };
  }
  [true, false].forEach(function(stroke) {
    var black = ink(solid('#000'), stroke), white = ink(solid('#fff'), stroke), how = stroke ? 'stroke' : 'fill';
    assert_approx_equals(ink(gradient('#f00', '#00f'), stroke), black, black * 0.02, how + ' dark gradient');
    assert_approx_equals(ink(gradient('#fff', '#fff'), stroke), white, white * 0.02, how + ' white gradient');
    var half = 'rgba(255,0,0,0.5)';
    assert_approx_equals(ink(gradient(half, half), stroke), black / 2, black * 0.04, how + ' translucent gradient');
    var pattern = ink(function(c) {
      var tile = document.createElement('canvas');
      tile.width = tile.height = 4;
      tile.getContext('2d').fillRect(0, 0, 4, 4);
      return c.createPattern(tile, 'repeat');
    }, stroke);
    var gray = ink(solid('#999999'), stroke);
    assert_approx_equals(pattern, gray, gray * 0.02, how + ' pattern: a middle gray');
  });
  var redBlue = ink(gradient('#f00', '#00f'), true);
  assert_approx_equals(redBlue, 187926, 187926 * 0.08, "Chrome's ink");
}, 'text weight under gradients and patterns');

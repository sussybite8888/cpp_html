// Hostile arguments: nothing crashes, hangs or allocates without bound (every call returns or throws a JS error).
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 20;
  c.height = h || 20;
  return c.getContext('2d');
}

test(function() {
  var c = ctx();
  var odd = [NaN, Infinity, -Infinity, 1e300, -1e300, 2 ** 53, -(2 ** 31), 2 ** 31, 0, -0, '1e999', {}, [], null, undefined];
  var methods = ['fillRect', 'strokeRect', 'clearRect', 'rect', 'moveTo', 'lineTo', 'scale', 'translate', 'rotate', 'transform', 'setTransform',
                 'arc', 'arcTo', 'ellipse', 'quadraticCurveTo', 'bezierCurveTo', 'fillText', 'strokeText', 'measureText', 'getImageData',
                 'createImageData', 'createLinearGradient', 'createRadialGradient', 'createConicGradient', 'isPointInPath', 'isPointInStroke'];
  methods.forEach(function(m) {
    odd.forEach(function(a) {
      try { c[m](a, a, a, a, a, a, a); } catch (e) { assert_true(e instanceof Error || e instanceof DOMException, m); }
    });
    try { c[m](); } catch (e) {}
  });
  c.beginPath();
  c.fill();
  c.stroke();
  c.clip();
}, 'every drawing method takes every number');

test(function() {
  var c = ctx();
  ['shadowBlur', 'shadowOffsetX', 'shadowOffsetY', 'lineWidth', 'miterLimit', 'lineDashOffset', 'globalAlpha'].forEach(function(k) {
    [1e300, -1e300, NaN, Infinity, 2 ** 40].forEach(function(v) { c[k] = v; });
  });
  c.shadowColor = 'red';
  c.shadowBlur = 1e300;
  c.shadowOffsetX = 1e300;
  c.fillRect(0, 0, 10, 10);
  c.filter = 'blur(1e300px)';
  c.fillRect(0, 0, 10, 10);
  c.font = '1e9px Helvetica';
  c.fillText('x', 0, 10);
  c.letterSpacing = '1e300px';
  c.fillText('abc', 0, 10);
  c.setLineDash(new Array(100000).fill(0.5));
  c.lineWidth = 1;
  c.strokeRect(1, 1, 10, 10);
  c.font = '12px serif';
  c.letterSpacing = '0px';
  c.fillText('x'.repeat(50000), 0, 10, 3);
  assert_equals(c.measureText('x'.repeat(50000)).width > 0, true);
}, 'extreme state values stay bounded');

test(function() {
  var c = document.createElement('canvas');
  c.width = 2 ** 31 - 1;
  c.height = 2 ** 31 - 1;
  var g = c.getContext('2d');
  g.fillRect(0, 0, 10, 10);
  g.fillText('x', 0, 0);
  g.getImageData(0, 0, 1, 1);
  assert_throws_js(RangeError, function() { g.getImageData(0, 0, 2 ** 31 - 1, 2 ** 31 - 1); });
  var o = new OffscreenCanvas(2 ** 40, 2 ** 40);
  var og = o.getContext('2d');
  og.fillRect(0, 0, 10, 10);
  assert_equals(o.width, 2 ** 40);
  assert_throws_js(TypeError, function() { new OffscreenCanvas(2 ** 64, 1); });
}, 'canvases too large for a bitmap draw nothing');

promise_test(function(t) {
  var c = ctx();
  return Promise.all([
    promise_rejects_js(t, RangeError, createImageBitmap(c.canvas, { resizeWidth: 2 ** 31 })),
    promise_rejects_js(t, TypeError, createImageBitmap(c.canvas, { resizeWidth: 2 ** 33 })),
    promise_rejects_js(t, RangeError, createImageBitmap(c.canvas, 0, 0, 2 ** 31 - 1, 2 ** 31 - 1)),
    createImageBitmap(c.canvas, -(2 ** 31), 0, 5, 5).then(function(b) { assert_equals(b.width, 5); }),
  ]);
}, 'createImageBitmap with absurd sizes');

// Each saved state with a clip holds its own mask (about 1 MB here): without a bound on their memory these loops need
// well over 1 GB.
test(function() {
  var c = ctx(1000, 1000);
  for (var i = 0; i < 1200; ++i) {
    c.save();
    c.beginPath();
    c.arc(500, 500, 500, 0, Math.PI * 2);
    c.clip();
  }
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 1000, 1000);
  assert_equals(c.getImageData(500, 500, 1, 1).data[0], 255);
  assert_equals(c.getImageData(1, 1, 1, 1).data[3], 0);
  for (i = 0; i < 1200; ++i) c.restore();
  c.fillRect(0, 0, 1000, 1000);
  assert_equals(c.getImageData(1, 1, 1, 1).data[3], 255, 'every restore() matched its save()');
}, 'thousands of nested save() + clip() stay bounded');

test(function() {
  var c = ctx();
  c.setLineDash(new Array(32768).fill(1));
  for (var i = 0; i < 4000; ++i) c.save();
  c.lineWidth = 3;
  for (i = 0; i < 4000; ++i) c.restore();
  assert_equals(c.lineWidth, 1);
}, 'saved dash lists stay bounded');

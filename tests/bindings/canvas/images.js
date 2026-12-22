// drawImage, createPattern, ImageData, getImageData/putImageData, ImageBitmap, createImageBitmap and OffscreenCanvas
// (HTML §4.12.5.1.7, §4.12.5.1.11, §4.12.5.1.14, §4.12.5.1.15, §4.12.5.2; WPT html/canvas/element/{drawing-images-to-the-canvas,
// pixel-manipulation,fill-and-stroke-styles}, html/canvas/offscreen).
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 20;
  c.height = h || 20;
  return c.getContext('2d');
}
function px(c, x, y) { return Array.from(c.getImageData(x, y, 1, 1).data).join(); }
var RED = '255,0,0,255', GREEN = '0,255,0,255', BLUE = '0,0,255,255', CLEAR = '0,0,0,0';
function solid(w, h, color) {
  var c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  var g = c.getContext('2d');
  g.fillStyle = color;
  g.fillRect(0, 0, w, h);
  return c;
}

test(function() {
  var c = ctx(40, 40);
  var src = solid(10, 10, '#f00');
  c.drawImage(src, 5, 5);
  assert_equals(px(c, 7, 7), RED);
  assert_equals(px(c, 16, 16), CLEAR);
  c.drawImage(src, 20, 20, 5, 5);
  assert_equals(px(c, 22, 22), RED);
  assert_equals(px(c, 26, 26), CLEAR);
  var two = document.createElement('canvas');
  two.width = 10;
  two.height = 10;
  var g = two.getContext('2d');
  g.fillStyle = '#0f0';
  g.fillRect(0, 0, 5, 10);
  g.fillStyle = '#00f';
  g.fillRect(5, 0, 5, 10);
  c.clearRect(0, 0, 40, 40);
  c.drawImage(two, 5, 0, 5, 10, 0, 0, 20, 20);  // the blue half scaled up
  assert_equals(px(c, 10, 10), BLUE);
  c.clearRect(0, 0, 40, 40);
  c.drawImage(two, 0, 0, 10, 10, 30, 30, -10, -10);  // a negative size only names the rectangle: no mirroring
  assert_equals(px(c, 22, 25), GREEN);
  assert_equals(px(c, 28, 25), BLUE);
  c.drawImage(two, 10, 10, -10, -10, 20, 0, -20, 20);  // negative source and destination sizes
  assert_equals(px(c, 4, 5), GREEN);
  assert_equals(px(c, 16, 5), BLUE);
  c.drawImage(two, 10, 0, -5, 10, 0, 0, 20, 20);  // the source rectangle 5..10: the blue half
  assert_equals(px(c, 4, 5), BLUE);
  c.drawImage(two, 100, 100, 5, 5, 0, 0, 5, 5);  // source outside the image: nothing
  c.drawImage(two, 0, 0, 0, 5, 0, 0, 5, 5);     // empty source: nothing
  c.drawImage(two, NaN, 0);
  c.drawImage(two, 0, 0, Infinity, 5);
}, 'drawImage of a canvas');

test(function() {
  var c = ctx();
  assert_throws_js(TypeError, function() { c.drawImage(null, 0, 0); });
  assert_throws_js(TypeError, function() { c.drawImage({}, 0, 0); });
  assert_throws_js(TypeError, function() { c.drawImage(solid(2, 2, '#000'), 0, 0, 1); });
  assert_throws_js(TypeError, function() { c.drawImage(solid(2, 2, '#000')); });
  var empty = document.createElement('canvas');
  empty.width = 0;
  assert_throws_dom('InvalidStateError', function() { c.drawImage(empty, 0, 0); });
  var broken = new Image();
  broken.src = 'data:image/png;base64,AAAA';  // not an image: broken once the load fails
  c.drawImage(broken, 0, 0);  // not complete yet: nothing happens
}, 'drawImage argument checking');

test(function() {
  var c = ctx(40, 40);
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 40, 40);
  var src = solid(10, 10, 'rgba(0, 0, 255, 0.5)');
  c.drawImage(src, 0, 0);
  var p = c.getImageData(5, 5, 1, 1).data;
  assert_approx_equals(p[0], 128, 2);
  assert_approx_equals(p[2], 128, 2);
  c.globalAlpha = 0.5;
  c.drawImage(solid(10, 10, '#0f0'), 20, 20);
  p = c.getImageData(25, 25, 1, 1).data;
  assert_approx_equals(p[0], 128, 2);
  assert_approx_equals(p[1], 128, 2);
}, 'drawImage composites with alpha');

test(function() {
  var c = ctx(40, 40);
  var small = document.createElement('canvas');
  small.width = small.height = 2;
  var g = small.getContext('2d');
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 1, 2);
  g.fillStyle = '#00f';
  g.fillRect(1, 0, 1, 2);
  c.imageSmoothingEnabled = false;
  c.drawImage(small, 0, 0, 40, 40);
  assert_equals(px(c, 19, 5), RED, 'pixelated: no blending at the seam');
  assert_equals(px(c, 20, 5), BLUE);
  c.imageSmoothingEnabled = true;
  c.clearRect(0, 0, 40, 40);
  c.drawImage(small, 0, 0, 40, 40);
  var seam = c.getImageData(19, 5, 2, 1).data;
  assert_true(seam[0] > 0 && seam[2] > 0 || seam[4] > 0, 'smoothed');
}, 'imageSmoothingEnabled');

test(function() {
  var c = ctx(20, 4);
  var tile = document.createElement('canvas');
  tile.width = 2;
  tile.height = 2;
  var g = tile.getContext('2d');
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 1, 2);
  g.fillStyle = '#00f';
  g.fillRect(1, 0, 1, 2);
  var p = c.createPattern(tile, 'repeat');
  assert_true(p instanceof CanvasPattern);
  c.fillStyle = p;
  c.fillRect(0, 0, 20, 4);
  assert_equals(px(c, 0, 0), RED);
  assert_equals(px(c, 1, 0), BLUE);
  assert_equals(px(c, 2, 0), RED);
  assert_equals(px(c, 19, 3), BLUE);
  c.clearRect(0, 0, 20, 4);
  c.fillStyle = c.createPattern(tile, 'no-repeat');
  c.fillRect(0, 0, 20, 4);
  assert_equals(px(c, 0, 0), RED);
  assert_equals(px(c, 4, 0), CLEAR);
  c.clearRect(0, 0, 20, 4);
  c.fillStyle = c.createPattern(tile, 'repeat-x');
  c.fillRect(0, 0, 20, 4);
  assert_equals(px(c, 4, 1), RED);
  assert_equals(px(c, 4, 3), CLEAR);
  c.clearRect(0, 0, 20, 4);
  c.fillStyle = c.createPattern(tile, 'repeat-y');
  c.fillRect(0, 0, 20, 4);
  assert_equals(px(c, 0, 3), RED);
  assert_equals(px(c, 2, 3), CLEAR);
  p = c.createPattern(tile, '');
  assert_true(p instanceof CanvasPattern, 'empty repetition is repeat');
  assert_true(c.createPattern(tile, null) instanceof CanvasPattern, 'null converts to the empty string');
  assert_throws_dom('SyntaxError', function() { c.createPattern(tile, 'bogus'); });
  var zero = document.createElement('canvas');
  zero.width = 0;
  assert_throws_dom('InvalidStateError', function() { c.createPattern(zero, 'repeat'); });
  p.setTransform({ a: 2, d: 2 });
  p.setTransform();
  assert_throws_js(TypeError, function() { p.setTransform({ a: 1, m11: 2 }); });
  c.clearRect(0, 0, 20, 4);
  var shifted = c.createPattern(tile, 'repeat');
  shifted.setTransform(new DOMMatrix([1, 0, 0, 1, 1, 0]));
  c.fillStyle = shifted;
  c.fillRect(0, 0, 20, 4);
  assert_equals(px(c, 0, 0), BLUE, 'the pattern transform shifts the tile');
}, 'createPattern');

test(function() {
  var c = ctx(20, 2);
  var g = c.createLinearGradient(0, 0, 20, 0);
  assert_true(g instanceof CanvasGradient);
  assert_throws_dom('IndexSizeError', function() { g.addColorStop(1.5, 'red'); });
  assert_throws_dom('IndexSizeError', function() { g.addColorStop(-0.1, 'red'); });
  assert_throws_dom('SyntaxError', function() { g.addColorStop(0.5, 'bogus'); });
  assert_throws_js(TypeError, function() { g.addColorStop(NaN, 'red'); });
  g.addColorStop(0, '#000');
  g.addColorStop(1, '#fff');
  c.fillStyle = g;
  c.fillRect(0, 0, 20, 2);
  assert_true(c.getImageData(2, 0, 1, 1).data[0] < c.getImageData(17, 0, 1, 1).data[0]);
  assert_equals(c.fillStyle, g, 'the gradient object is returned');
  c.fillStyle = 'red';
  assert_equals(c.fillStyle, '#ff0000');
  var empty = c.createLinearGradient(0, 0, 20, 0);
  c.fillStyle = empty;
  c.clearRect(0, 0, 20, 2);
  c.fillRect(0, 0, 20, 2);
  assert_equals(px(c, 5, 0), CLEAR, 'a gradient without stops paints transparent black');
  assert_throws_dom('IndexSizeError', function() { c.createRadialGradient(0, 0, -1, 0, 0, 1); });
  assert_throws_js(TypeError, function() { c.createRadialGradient(0, 0, Infinity, 0, 0, 1); });
  assert_throws_js(TypeError, function() { c.createLinearGradient(NaN, 0, 1, 1); });
  var radial = c.createRadialGradient(10, 1, 0, 10, 1, 10);
  radial.addColorStop(0, '#f00');
  radial.addColorStop(1, '#00f');
  c.fillStyle = radial;
  c.fillRect(0, 0, 20, 2);
  assert_true(c.getImageData(10, 1, 1, 1).data[0] > 200);
  assert_true(c.getImageData(1, 1, 1, 1).data[2] > 100);
  var conic = c.createConicGradient(0, 10, 1);
  conic.addColorStop(0, '#0f0');
  conic.addColorStop(1, '#0f0');
  c.fillStyle = conic;
  c.fillRect(0, 0, 20, 2);
  assert_equals(px(c, 15, 1), GREEN);
  c.fillStyle = null;  // not a colour: ignored
  assert_equals(c.fillStyle, conic);
}, 'gradients');

test(function() {
  var c = ctx(10, 10);
  var d = c.createImageData(3, 2);
  assert_true(d instanceof ImageData);
  assert_equals(d.width, 3);
  assert_equals(d.height, 2);
  assert_equals(d.data.length, 24);
  assert_true(d.data instanceof Uint8ClampedArray);
  assert_equals(d.data, d.data, 'the same array every time');
  assert_equals(d.colorSpace, 'srgb');
  assert_equals(d.pixelFormat, 'rgba-unorm8');
  d.data[0] = 300;
  d.data[1] = -5;
  d.data[2] = 3.5;
  assert_array_equals(Array.from(d.data.slice(0, 3)), [255, 0, 4], 'clamped, round half to even');
  var e = c.createImageData(d);
  assert_equals(e.width, 3);
  assert_equals(e.data[0], 0, 'createImageData(ImageData) copies the size only');
  var n = c.createImageData(-3, -2);
  assert_equals(n.width, 3);
  assert_equals(n.height, 2);
  assert_throws_dom('IndexSizeError', function() { c.createImageData(0, 5); });
  assert_throws_js(RangeError, function() { c.createImageData(1e9, 1e9); });
  assert_throws_js(TypeError, function() { c.createImageData(null); });
  assert_throws_js(TypeError, function() { c.createImageData(1); });
}, 'createImageData');

test(function() {
  var d = new ImageData(new Uint8ClampedArray(8), 2);
  assert_equals([d.width, d.height, d.colorSpace, d.pixelFormat].join(), '2,1,srgb,rgba-unorm8');
  assert_throws_dom('InvalidStateError', function() { new ImageData(new Uint8ClampedArray(7), 2); });
  assert_throws_dom('IndexSizeError', function() { new ImageData(new Uint8ClampedArray(8), 3); });
  assert_throws_dom('IndexSizeError', function() { new ImageData(new Uint8ClampedArray(8), 2, 3); });
  assert_throws_dom('IndexSizeError', function() { new ImageData(0, 1); });
  assert_throws_dom('IndexSizeError', function() { new ImageData(1, 0); });
  assert_throws_js(TypeError, function() { new ImageData(1); });
  assert_equals(new ImageData(new Uint8ClampedArray(4), 1, 1, { colorSpace: 'display-p3' }).colorSpace, 'display-p3');
  assert_throws_js(TypeError, function() { new ImageData(1, 1, { colorSpace: 'bogus' }); });
  var s = new ImageData(2, 3);
  assert_equals(s.data.length, 24);
  assert_equals(new ImageData(new Uint8ClampedArray([1, 2, 3, 4]), 1).data[2], 3);
}, 'new ImageData');

test(function() {
  var c = ctx(10, 10);
  c.fillStyle = '#0f0';
  c.fillRect(2, 2, 4, 4);
  var d = c.getImageData(1, 1, 6, 6);
  assert_equals(d.width, 6);
  assert_equals(Array.from(d.data.slice(0, 4)).join(), '0,0,0,0');
  assert_equals(Array.from(d.data.slice((1 * 6 + 1) * 4, (1 * 6 + 1) * 4 + 4)).join(), GREEN);
  var p = c.getImageData(-2, -2, 4, 4);  // partly outside: transparent there
  assert_equals(p.data[3], 0);
  assert_equals(p.data[(2 * 4 + 2) * 4 + 3], 0);
  var neg = c.getImageData(6, 6, -4, -4);  // negative sizes name the rectangle with that corner
  assert_equals(neg.width, 4);
  assert_equals(Array.from(neg.data.slice(0, 4)).join(), GREEN);
  assert_throws_dom('IndexSizeError', function() { c.getImageData(0, 0, 0, 5); });
  assert_throws_js(TypeError, function() { c.getImageData(NaN, 0, 5, 5); });
  assert_throws_js(TypeError, function() { c.getImageData(0, 0, Infinity, 5); });
  d.data[(1 * 6 + 1) * 4] = 255;
  c.putImageData(d, 1, 1);
  assert_equals(px(c, 2, 2), '255,255,0,255');
  var e = c.createImageData(2, 2);
  e.data.fill(255);
  c.putImageData(e, 8, 8);
  assert_equals(px(c, 9, 9), '255,255,255,255');
  assert_equals(px(c, 7, 7), CLEAR);
  c.putImageData(e, 0, 0, 1, 1, 1, 1);  // only the dirty rectangle (1,1)-(2,2) lands, at (1,1)
  assert_equals(px(c, 1, 1), '255,255,255,255');
  assert_equals(px(c, 0, 0), CLEAR);
  c.putImageData(e, 100, 100);
  c.putImageData(e, -100, -100);
  c.putImageData(e, 0, 0, 5, 5, 1, 1);  // a dirty rectangle outside the data: nothing
  assert_throws_js(TypeError, function() { c.putImageData(null, 0, 0); });
  assert_throws_js(TypeError, function() { c.putImageData(e, 0); });
  c.globalAlpha = 0.1;
  c.setTransform(2, 0, 0, 2, 5, 5);
  c.putImageData(e, 3, 3);
  assert_equals(px(c, 3, 3), '255,255,255,255', 'transform and alpha are ignored');
}, 'getImageData and putImageData');

test(function() {
  var c = ctx(2, 2);
  c.fillStyle = 'rgba(255, 128, 0, 0.5)';
  c.fillRect(0, 0, 2, 2);
  var d = c.getImageData(0, 0, 1, 1).data;
  assert_equals(d[3], 128);
  assert_approx_equals(d[0], 255, 1, 'straight alpha: the colour is not darkened by the coverage');
  assert_approx_equals(d[1], 128, 2);
}, 'image data holds straight (non-premultiplied) pixels');

test(function() {
  var t = new OffscreenCanvas(10, 20);
  assert_equals(t.width, 10);
  assert_equals(t.height, 20);
  var g = t.getContext('2d');
  assert_true(g instanceof OffscreenCanvasRenderingContext2D);
  assert_equals(Object.prototype.toString.call(g), '[object OffscreenCanvasRenderingContext2D]');
  assert_equals(g.canvas, t);
  assert_equals(t.getContext('2d'), g);
  assert_equals(t.getContext('bitmaprenderer'), null, 'the context mode is fixed');
  assert_equals(new OffscreenCanvas(5, 5).getContext('webgl'), null);
  assert_throws_js(TypeError, function() { new OffscreenCanvas(5, 5).getContext('bogus'); });
  assert_throws_js(TypeError, function() { new OffscreenCanvas(-1, 5); });
  assert_throws_js(TypeError, function() { new OffscreenCanvas(5); });
  var z = new OffscreenCanvas(0, 0);
  assert_equals(z.width, 0);
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 10, 20);
  assert_equals(px(g, 5, 5), RED);
  t.width = 30;
  assert_equals(t.width, 30);
  assert_equals(px(g, 5, 5), CLEAR, 'setting a dimension resets the bitmap');
  assert_equals(g.fillStyle, '#000000');
  assert_true(t.oncontextlost === null);
  var seen = false;
  t.oncontextlost = function() { seen = true; };
  assert_equals(typeof t.oncontextlost, 'function');
  assert_true(t instanceof EventTarget);
}, 'OffscreenCanvas');

test(function() {
  var t = new OffscreenCanvas(4, 4);
  assert_throws_dom('InvalidStateError', function() { t.transferToImageBitmap(); }, 'no context yet');
  var g = t.getContext('2d');
  g.fillStyle = '#010203';
  g.fillRect(0, 0, 4, 4);
  var b = t.transferToImageBitmap();
  assert_true(b instanceof ImageBitmap);
  assert_equals(b.width, 4);
  assert_equals(b.height, 4);
  assert_equals(px(g, 1, 1), CLEAR, 'transferToImageBitmap clears the canvas');
  var host = ctx(8, 8);
  host.drawImage(b, 2, 2);
  assert_equals(px(host, 3, 3), '1,2,3,255');
  b.close();
  assert_equals(b.width, 0);
  assert_equals(b.height, 0);
  assert_throws_dom('InvalidStateError', function() { host.drawImage(b, 0, 0); });
  assert_throws_dom('InvalidStateError', function() { host.createPattern(b, 'repeat'); });
  b.close();  // closing twice is fine
}, 'ImageBitmap from an OffscreenCanvas');

test(function() {
  var target = new OffscreenCanvas(3, 3);
  var r = target.getContext('bitmaprenderer');
  assert_true(r instanceof ImageBitmapRenderingContext);
  assert_equals(r.canvas, target);
  assert_equals(target.getContext('2d'), null);
  var src = new OffscreenCanvas(3, 3);
  var g = src.getContext('2d');
  g.fillStyle = '#0f0';
  g.fillRect(0, 0, 3, 3);
  var b = src.transferToImageBitmap();
  r.transferFromImageBitmap(b);
  assert_equals(b.width, 0, 'the bitmap is closed by the transfer');
  assert_throws_dom('InvalidStateError', function() { r.transferFromImageBitmap(b); });
  r.transferFromImageBitmap(null);
  assert_throws_js(TypeError, function() { r.transferFromImageBitmap({}); });
  var onPage = document.createElement('canvas');
  var rc = onPage.getContext('bitmaprenderer');
  assert_equals(rc.canvas, onPage);
}, 'ImageBitmapRenderingContext');

promise_test(function(t) {
  var src = solid(8, 4, '#f00');
  var g = src.getContext('2d');
  g.fillStyle = '#00f';
  g.fillRect(0, 2, 8, 2);
  return Promise.all([
    createImageBitmap(src).then(function(b) {
      assert_equals(b.width, 8);
      assert_equals(b.height, 4);
    }),
    createImageBitmap(src, 2, 1, 4, 2).then(function(b) {
      assert_equals(b.width, 4);
      assert_equals(b.height, 2);
      var h = ctx(4, 2);
      h.drawImage(b, 0, 0);
      assert_equals(px(h, 0, 0), RED);
      assert_equals(px(h, 0, 1), BLUE);
    }),
    createImageBitmap(src, { imageOrientation: 'flipY' }).then(function(b) {
      var h = ctx(8, 4);
      h.drawImage(b, 0, 0);
      assert_equals(px(h, 0, 0), BLUE);
    }),
    createImageBitmap(src, { resizeWidth: 4 }).then(function(b) {
      assert_equals(b.width, 4);
      assert_equals(b.height, 2);
    }),
    createImageBitmap(src, { resizeWidth: 4, resizeHeight: 8, resizeQuality: 'pixelated' }).then(function(b) {
      assert_equals(b.width, 4);
      assert_equals(b.height, 8);
    }),
    createImageBitmap(new ImageData(new Uint8ClampedArray([9, 8, 7, 255]), 1)).then(function(b) {
      var h = ctx(1, 1);
      h.drawImage(b, 0, 0);
      assert_equals(px(h, 0, 0), '9,8,7,255');
    }),
    promise_rejects_js(t, TypeError, createImageBitmap({})),
    promise_rejects_js(t, TypeError, createImageBitmap()),
    promise_rejects_js(t, RangeError, createImageBitmap(src, 0, 0, 0, 5)),
    promise_rejects_dom(t, 'InvalidStateError', createImageBitmap(src, { resizeWidth: 0 })),
    promise_rejects_js(t, TypeError, createImageBitmap(src, 0, 0, 5)),
  ]);
}, 'createImageBitmap');

promise_test(function(t) {
  var t1 = new OffscreenCanvas(3, 3);
  t1.getContext('2d').fillRect(0, 0, 3, 3);
  return t1.convertToBlob().then(function(blob) {
    assert_true(blob instanceof Blob);
    assert_equals(blob.type, 'image/png');
    assert_true(blob.size > 20);
    return createImageBitmap(blob);
  }).then(function(bitmap) {
    assert_equals(bitmap.width, 3);
    var h = ctx(3, 3);
    h.drawImage(bitmap, 0, 0);
    assert_equals(px(h, 1, 1), '0,0,0,255');
    var t2 = new OffscreenCanvas(3, 3);
    t2.getContext('2d');
    return t2.convertToBlob({ type: 'image/jpeg', quality: 0.5 });
  }).then(function(blob) {
    assert_equals(blob.type, 'image/jpeg');
    var empty = new OffscreenCanvas(0, 3);
    empty.getContext('2d');
    return promise_rejects_dom(t, 'IndexSizeError', empty.convertToBlob());
  });
}, 'convertToBlob and createImageBitmap(Blob)');

// Chrome does not antialias the edges of an image placed axis-aligned: tiles at fractional positions and scales leave no
// seams (tests/probes/canvas2d/review2.chrome.json "edges").
test(function() {
  var tile = solid(8, 8, '#f00');
  [0.3, 0.5, 0.7].forEach(function(offset) {
    [1, 1.3, 0.77].forEach(function(scale) {
      var c = ctx(48, 48);
      c.setTransform(scale, 0, 0, scale, offset, offset);
      for (var i = 0; i < 3; ++i)
        for (var j = 0; j < 3; ++j) c.drawImage(tile, i * 8, j * 8);
      var data = c.getImageData(0, 0, 48, 48).data;
      var end = Math.floor(offset + 24 * scale + 0.5), first = Math.floor(offset + 0.5);
      for (var y = 0; y < 48; ++y)
        for (var x = 0; x < 48; ++x) {
          var inside = x >= first && x < end && y >= first && y < end;
          if (data[(y * 48 + x) * 4 + 3] !== (inside ? 255 : 0))
            assert_unreached('offset ' + offset + ' scale ' + scale + ' alpha at ' + x + ',' + y + ': ' + data[(y * 48 + x) * 4 + 3]);
        }
    });
  });
}, 'drawImage does not antialias axis-aligned edges');

test(function() {
  var tile = solid(8, 8, '#f00');
  var c = ctx(20, 20);
  c.translate(10, 10);
  c.scale(-1, 1);
  c.drawImage(tile, 0.3, 0.3);
  assert_equals(px(c, 9, 10), RED);
  assert_equals(px(c, 1, 10), '0,0,0,0');
  var r = ctx(30, 30);
  r.translate(15, 2);
  r.rotate(0.3);
  r.drawImage(tile, 0, 0);
  var a = r.getImageData(0, 0, 30, 30).data, partial = 0;
  for (var i = 3; i < a.length; i += 4)
    if (a[i] > 0 && a[i] < 255) ++partial;
  assert_true(partial > 0, 'rotated edges stay antialiased');
  var thin = ctx(10, 4);
  thin.drawImage(tile, 3.25, 0, 0.5, 4);
  assert_equals(thin.getImageData(3, 1, 1, 1).data[3], 128, 'thinner than a pixel: antialiased');
}, 'drawImage flipped, rotated and thinner than a pixel');

// 'hard' when the drawn image has only fully covered and untouched pixels (review3.chrome.json "quarterTurns").
function edgesAfter(f) {
  var c = ctx(48, 48);
  c.translate(24.4, 24.4);
  f(c);
  c.drawImage(solid(8, 8, '#000'), 0, 0);
  var d = c.getImageData(0, 0, 48, 48).data, painted = 0, partial = 0;
  for (var i = 3; i < d.length; i += 4) {
    if (d[i]) ++painted;
    if (d[i] > 0 && d[i] < 255) ++partial;
  }
  return painted === 0 ? 'none' : partial ? 'aa' : 'hard';
}

test(function() {
  var P = Math.PI;
  var hard = {
    'rotate(PI/2)': function(c) { c.rotate(P / 2); }, 'rotate(-PI/2)': function(c) { c.rotate(-P / 2); },
    'rotate(PI)': function(c) { c.rotate(P); }, 'rotate(3PI/2)': function(c) { c.rotate(3 * P / 2); },
    'rotate(2PI)': function(c) { c.rotate(2 * P); }, 'rotate(90 PI/180)': function(c) { c.rotate(90 * P / 180); },
    'four quarter turns': function(c) { for (var i = 0; i < 4; ++i) c.rotate(P / 2); },
    'two eighth turns': function(c) { c.rotate(P / 4); c.rotate(P / 4); },
    'there and back': function(c) { c.rotate(0.3); c.rotate(-0.3); },
    'rotate(1e-5)': function(c) { c.rotate(1e-5); }, 'rotate(PI/2 + 1e-5)': function(c) { c.rotate(P / 2 + 1e-5); },
    'scale then quarter': function(c) { c.scale(1.3, 0.7); c.rotate(P / 2); },
    'quarter then scale': function(c) { c.rotate(P / 2); c.scale(1.3, 0.7); },
    'mirror and half turn': function(c) { c.scale(-1, 1); c.rotate(P); },
    'DOMMatrix rotate(90)': function(c) { c.setTransform(new DOMMatrix().translate(24.4, 24.4).rotate(90)); },
    'restore': function(c) { c.save(); c.rotate(0.3); c.restore(); c.rotate(P / 2); },
    'resetTransform': function(c) { c.rotate(0.3); c.resetTransform(); c.translate(24.4, 24.4); c.rotate(P / 2); }
  };
  for (var name in hard) assert_equals(edgesAfter(hard[name]), 'hard', name);
  var aa = {
    'rotate(2e-5)': function(c) { c.rotate(2e-5); }, 'rotate(PI/2 + 2e-5)': function(c) { c.rotate(P / 2 + 2e-5); },
    '90 steps of one degree': function(c) { for (var i = 0; i < 90; ++i) c.rotate(P / 180); },
    'setTransform 1e-7': function(c) { c.setTransform(1, 1e-7, -1e-7, 1, 24.4, 24.4); },
    'setTransform 1e-9 quarter': function(c) { c.setTransform(1e-9, 1, -1, 1e-9, 24.4, 24.4); },
    'transform 1e-7': function(c) { c.transform(1, 1e-7, -1e-7, 1, 0, 0); },
    'skew 1e-7': function(c) { c.transform(1, 0, 1e-7, 1, 0, 0); }
  };
  for (var other in aa) assert_equals(edgesAfter(aa[other]), 'aa', other);
}, 'drawImage edges under rotations by quarter turns');

// The finding's case: an 8x8 image turned by a quarter at a fractional offset, and tiles turned about their centres.
test(function() {
  var c = ctx(32, 16);
  c.translate(20.4, 2.4);
  c.rotate(Math.PI / 2);
  c.drawImage(solid(8, 8, '#000'), 0, 0);
  var row = [], x;
  for (x = 11; x <= 20; ++x) row.push(c.getImageData(x, 6, 1, 1).data[3]);
  assert_equals(row.join(), '0,255,255,255,255,255,255,255,255,0');
  [1.1, 1.3, 0.77].forEach(function(k) {
    var g = ctx(72, 72);
    g.scale(k, k);
    var tile = solid(16, 16, '#000');
    for (var i = 0; i < 3; ++i)
      for (var j = 0; j < 3; ++j) {
        g.save();
        g.translate(i * 16 + 8, j * 16 + 8);
        g.rotate(Math.PI / 2 * ((i + j) % 4));
        g.drawImage(tile, -8, -8);
        g.restore();
      }
    var side = Math.floor(48 * k), d = g.getImageData(0, 0, side, side).data;
    for (var n = 3; n < d.length; n += 4)
      if (d[n] !== 255) assert_unreached('seam at scale ' + k + ', pixel ' + (n - 3) / 4 + ': ' + d[n]);
  });
}, 'turned tiles leave no seams');

test(function() {
  // Snapped edges sample where the unrounded rectangle would, clamped to the bitmap's edge pixels.
  var two = document.createElement('canvas');
  two.width = 2;
  two.height = 1;
  var g = two.getContext('2d');
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 1, 1);
  g.fillStyle = '#00f';
  g.fillRect(1, 0, 1, 1);
  var c = ctx(20, 2);
  c.imageSmoothingEnabled = false;
  c.drawImage(two, 0.3, 0, 8.4, 2);
  assert_equals(px(c, 0, 0), RED);
  assert_equals(px(c, 3, 0), RED);
  assert_equals(px(c, 5, 0), BLUE);
  assert_equals(px(c, 8, 0), BLUE);
  assert_equals(px(c, 9, 0), '0,0,0,0');
}, 'drawImage nearest sampling at snapped edges');

promise_test(function() {
  function load(attrs) {
    var img = new Image();
    img.src = 'data:image/svg+xml,' + encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" ' + attrs + '><rect width="100%" height="100%" fill="red"/></svg>');
    return img.decode().then(function() { return img; });
  }
  function extent(c) {
    var w = c.canvas.width, h = c.canvas.height, d = c.getImageData(0, 0, w, h).data, x1 = 0, y1 = 0;
    for (var y = 0; y < h; ++y)
      for (var x = 0; x < w; ++x)
        if (d[(y * w + x) * 4 + 3]) { x1 = Math.max(x1, x + 1); y1 = Math.max(y1, y + 1); }
    return x1 + 'x' + y1;
  }
  var sizeless;
  return load('viewBox="0 0 10 20"').then(function(img) {
    sizeless = img;
    var c = ctx(300, 300);
    c.drawImage(img, 0, 0);
    assert_equals(extent(c), '150x300', 'contain fit of the canvas');
    var p = ctx(100, 100);
    p.fillStyle = p.createPattern(img, 'no-repeat');
    p.fillRect(0, 0, 100, 100);
    assert_equals(extent(p), '50x100', 'pattern');
    var d = ctx(100, 100);
    d.drawImage(img, 0, 0, 30, 40);
    assert_equals(extent(d), '25x40', 'destination size: the viewBox keeps its ratio');
    var s = ctx(100, 100);
    s.drawImage(img, 0, 0, 25, 50, 0, 0, 20, 20);
    assert_equals(extent(s), '20x20', 'source rectangle');
    return createImageBitmap(sizeless).then(function() { assert_unreached('resolved'); }, function(e) { assert_equals(e.name, 'InvalidStateError'); });
  }).then(function() {
    return createImageBitmap(sizeless, {resizeWidth: 10, resizeHeight: 20});
  }).then(function(b) {
    assert_equals(b.width + 'x' + b.height, '10x20');
  });
}, 'drawImage of an SVG image without a natural size');

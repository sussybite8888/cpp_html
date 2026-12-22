// Edge behaviour against Chrome 159 on macOS (tests/probes/canvas2d/behaviour.chrome.json); WPT html/canvas/element
// {path-objects, drawing-images-to-the-canvas, pixel-manipulation, compositing, fill-and-stroke-styles, text}.
function mk(w, h, o) {
  var c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  return c.getContext('2d', o);
}
function px(c, x, y) { return Array.from(c.getImageData(x, y, 1, 1).data).join(); }
function near(actual, expected, tolerance, what) {
  var a = String(actual).split(','), e = expected.split(',');
  assert_equals(a.length, e.length, what);
  for (var i = 0; i < e.length; ++i) assert_approx_equals(Number(a[i]), Number(e[i]), tolerance, what + ' (' + actual + ')');
}
var PI = Math.PI;

// Which quadrants (bottom right, bottom left, top left, top right of the centre) a filled sector covers.
function quadrants(c, rx, ry) {
  return [[1, 1], [-1, 1], [-1, -1], [1, -1]].map(function(s) {
    return c.getImageData(20 + s[0] * rx - (s[0] < 0), 20 + s[1] * ry - (s[1] < 0), 1, 1).data[3] > 127 ? 1 : 0;
  }).join('');
}

test(function() {
  [[0, 2 * PI, false, '1111'], [0, 2 * PI, true, '1111'], [2 * PI, 0, false, '1111'], [2 * PI, 0, true, '1111'],
   [-PI / 2, PI * 1.5, true, '1111'], [-PI / 2, PI * 1.5, false, '1111'], [0, 0, true, '0000'], [0, 0, false, '0000'],
   [1, 1 + 4 * PI, true, '1111'], [PI / 2, -PI, true, '1011'], [-3 * PI / 2, -PI, true, '1011'],
   [512.5 * PI, 1023 * PI, true, '1011'], [1023 * PI, 512.5 * PI, false, '1011'], [1023 * PI, 512.5 * PI, true, '1111'],
   [0, 2 * PI - 1e-4, true, '0000'], [0, 2 * PI + 1e-4, false, '1111'], [0, PI / 2, true, '0111'],
   [0, -PI / 2, false, '1110']].forEach(function(t) {
    var c = mk(40, 40);
    c.beginPath();
    c.moveTo(20, 20);
    c.arc(20, 20, 15, t[0], t[1], t[2]);
    c.fill();
    assert_equals(quadrants(c, 6, 6), t[3], 'arc ' + t.join());
    var e = mk(40, 40);
    e.beginPath();
    e.moveTo(20, 20);
    e.ellipse(20, 20, 15, 10, 0, t[0], t[1], t[2]);
    e.fill();
    assert_equals(quadrants(e, 6, 4), t[3], 'ellipse ' + t.join());
  });
  var c = mk(40, 40);
  c.beginPath();
  c.arc(20, 20, 15, 0, 2 * PI, false);
  c.arc(20, 20, 8, 0, 2 * PI, true);
  c.fill();
  assert_equals(px(c, 20, 20), '0,0,0,0', 'annulus hole');
  assert_equals(px(c, 20, 8), '0,0,0,255', 'annulus ring');
  var p = new Path2D();
  p.arc(20, 20, 10, 0, 2 * PI, true);
  assert_true(c.isPointInPath(p, 20, 20));
}, 'arc and ellipse sweeps, full circles in both directions (WPT 2d.path.arc.twopie, arc.angle)');

test(function() {
  var s = mk(20, 10);
  s.fillStyle = '#f00';
  s.fillRect(0, 0, 10, 10);
  s.fillStyle = '#00f';
  s.fillRect(10, 0, 10, 10);
  [[40, 40, -40, -40], [0, 0, 40, 40], [20, 0, -20, 10, 0, 0, 40, 40], [0, 0, 20, 10, 40, 40, -40, -40],
   [20, 10, -20, -10, 40, 40, -40, -40]].forEach(function(args) {
    var c = mk(40, 40);
    c.drawImage.apply(c, [s.canvas].concat(args));
    assert_equals(px(c, 8, 20) + '|' + px(c, 32, 20), '255,0,0,255|0,0,255,255', args.join());
  });
}, 'drawImage keeps the image direction for negative sizes (WPT 2d.drawImage.negative*)');

test(function() {
  [5, 0].forEach(function(size) {
    var c = mk(20, 20);
    c.beginPath();
    c.rect(0, 0, size, size);
    c.clip();
    var d = c.createImageData(10, 10);
    for (var i = 0; i < d.data.length; i += 4) {
      d.data[i] = 255;
      d.data[i + 3] = 128;
    }
    c.putImageData(d, 4, 4);
    near(px(c, 4, 4), '255,0,0,128', 1, 'clip ' + size);
    near(px(c, 12, 12), '255,0,0,128', 1, 'clip ' + size);
  });
}, 'putImageData ignores the clip (WPT 2d.imageData.put.clip)');

test(function() {
  [['source-over', '100,50,153,255', '200,100,50,255'], ['destination-out', '100,50,25,255', '200,100,50,255'],
   ['destination-in', '100,50,25,255', '0,0,0,255'], ['source-in', '0,0,128,255', '0,0,0,255'],
   ['source-out', '0,0,0,255', '0,0,0,255'], ['destination-atop', '100,50,25,255', '0,0,0,255'],
   ['xor', '100,50,25,255', '200,100,50,255'], ['copy', '0,0,128,255', '0,0,0,255'],
   ['destination-over', '200,100,50,255', '200,100,50,255'], ['source-atop', '100,50,153,255', '200,100,50,255'],
   ['multiply', '100,50,50,255', '200,100,50,255'], ['lighter', '200,100,178,255', '200,100,50,255']].forEach(function(t) {
    var c = mk(10, 10, {alpha: false});
    c.fillStyle = '#c86432';
    c.fillRect(0, 0, 10, 10);
    c.globalCompositeOperation = t[0];
    c.fillStyle = 'rgba(0, 0, 255, 0.5)';
    c.fillRect(0, 0, 5, 10);
    near(px(c, 2, 2), t[1], 2, t[0]);
    near(px(c, 7, 2), t[2], 2, t[0] + ' outside the shape');
  });
  var c = mk(10, 10, {alpha: false});
  c.fillStyle = '#fff';
  c.fillRect(0, 0, 10, 10);
  var s = mk(5, 10);
  s.fillStyle = 'rgba(0, 255, 0, 0.5)';
  s.fillRect(0, 0, 5, 10);
  c.globalCompositeOperation = 'copy';
  c.drawImage(s.canvas, 0, 0);
  near(px(c, 2, 2), '0,128,0,255', 2, 'copy of an image');
  near(px(c, 7, 2), '0,0,0,255', 0, 'copy outside the image');
}, 'an alpha: false canvas stays opaque under every compositing operator');

test(function() {
  ['fillRect', 'fill', 'stroke', 'strokeRect', 'fillText', 'strokeText'].forEach(function(f) {
    var c = mk(40, 40);
    var g = c.createLinearGradient(5, 5, 5, 5);
    g.addColorStop(0, '#f00');
    g.addColorStop(1, '#00f');
    c.fillStyle = g;
    c.strokeStyle = g;
    c.lineWidth = 6;
    c.font = '30px Helvetica';
    if (f === 'fillRect') c.fillRect(0, 0, 40, 40);
    else if (f === 'strokeRect') c.strokeRect(5, 5, 30, 30);
    else if (f === 'fillText' || f === 'strokeText') c[f]('WW', 0, 30);
    else {
      c.beginPath();
      c.rect(5, 5, 30, 30);
      c[f]();
    }
    assert_equals(c.getImageData(0, 0, 40, 40).data.reduce(function(a, v) { return a + v; }, 0), 0, f);
  });
}, 'a zero-length linear gradient paints nothing (WPT 2d.gradient.interpolate.zerosize)');

function filled(body) {
  var c = mk(30, 30);
  body(c);
  return (c.getImageData(6, 6, 1, 1).data[3] ? 'A' : '-') + (c.getImageData(20, 20, 1, 1).data[3] ? 'B' : '-');
}

test(function() {
  assert_equals(filled(function(c) { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(0, 0); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }), 'A-');
  assert_equals(filled(function(c) { c.beginPath(); c.rect(2, 2, 10, 10); c.save(); c.scale(1, 0); c.restore(); c.fill(); }), 'A-');
  assert_equals(filled(function(c) { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(0, 0); c.resetTransform(); c.fill(); }), 'A-');
  // Chrome leaves the path in the last invertible user space across setTransform.
  assert_equals(filled(function(c) { c.translate(10, 10); c.beginPath(); c.rect(-8, -8, 10, 10); c.scale(0, 1); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }), '--');
  assert_equals(filled(function(c) { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(1, 0); c.rect(15, 15, 10, 10); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }), 'A-',
                'segments added under a singular matrix are ignored');
  assert_equals(filled(function(c) { c.beginPath(); c.scale(1, 0); c.arc(20, 20, 8, 0, 7); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }), '--');
  assert_equals(filled(function(c) {
    c.beginPath();
    c.scale(0, 0);
    c.moveTo(2, 2);
    c.lineTo(28, 2);
    c.arcTo(28, 28, 2, 28, 3);
    c.quadraticCurveTo(1, 1, 2, 2);
    c.bezierCurveTo(1, 1, 2, 2, 3, 3);
    c.roundRect(1, 1, 28, 28, 3);
    c.setTransform(1, 0, 0, 1, 0, 0);
    c.fill();
  }), '--');
  var c = mk(30, 30);
  c.translate(10, 10);
  c.beginPath();
  c.rect(-8, -8, 10, 10);
  c.save();
  c.scale(0, 1);
  c.translate(5, 5);  // ignored while singular
  c.rotate(1);
  c.transform(2, 0, 0, 2, 1, 1);
  assert_equals([c.getTransform().a, c.getTransform().e].join(), '0,10');
  c.restore();
  c.fill();
  assert_equals(px(c, 0, 0), '0,0,0,255', 'restore reads the path as canvas coordinates, as Chrome does');
  assert_equals(px(c, 4, 4), '0,0,0,0');
  var d = mk(30, 30);
  d.beginPath();
  d.rect(2, 2, 10, 10);
  d.setTransform(1, 0, 0, 0, 0, 0);
  d.setTransform(2, 0, 0, 2, 0, 0);
  d.fill();
  assert_equals(px(d, 11, 11), '0,0,0,255', 'the path stays in canvas space');
  assert_equals(px(d, 13, 13), '0,0,0,0');
}, 'the current path survives a singular transform');

function ink(body) {
  var c = mk(40, 40);
  c.lineWidth = 10;
  body(c);
  var d = c.getImageData(0, 0, 40, 40).data, n = 0;
  for (var i = 3; i < d.length; i += 4)
    if (d[i] > 127) n++;
  return n;
}

test(function() {
  ['round', 'square'].forEach(function(cap) {
    [function(c) { c.moveTo(20, 20); c.lineTo(20, 20); },
     function(c) { c.moveTo(20, 20); c.lineTo(20, 20); c.closePath(); },
     function(c) { c.rect(20, 20, 0, 0); },
     function(c) { c.moveTo(20, 20); },
     function(c) { c.moveTo(20, 20); c.quadraticCurveTo(20, 20, 20, 20); },
     function(c) { c.arc(20, 20, 0, 0, 7); }].forEach(function(path, i) {
      assert_equals(ink(function(c) { c.lineCap = cap; c.beginPath(); path(c); c.stroke(); }), 0, cap + ' ' + i);
    });
    // A zero-length subpath beside another one keeps its cap (Chrome).
    var line = ink(function(c) { c.lineCap = cap; c.beginPath(); c.moveTo(10, 20); c.lineTo(30, 20); c.stroke(); });
    var both = ink(function(c) { c.lineCap = cap; c.beginPath(); c.moveTo(10, 20); c.lineTo(30, 20); c.moveTo(10, 5); c.lineTo(10, 5); c.stroke(); });
    assert_true(both > line + 50, cap);
  });
  ['miter', 'round', 'bevel'].forEach(function(join) {
    var expected = join === 'round' ? 276 : 200;
    assert_approx_equals(ink(function(c) { c.lineJoin = join; c.strokeRect(10, 20, 20, 0); }), expected, 8, join);
    assert_approx_equals(ink(function(c) { c.lineJoin = join; c.strokeRect(20, 10, 0, 20); }), expected, 8, join);
  });
  assert_equals(ink(function(c) { c.lineCap = 'round'; c.strokeRect(20, 20, 0, 0); }), 0);
}, 'zero-length subpaths and degenerate rectangles (WPT 2d.path.stroke.prune)');

test(function() {
  var c = mk(100, 100);
  c.rect(20, 0, 20, 20);
  var points = [[20, 0], [40, 0], [20, 20], [40, 20], [30, 0], [30, 20], [20, 10], [40, 10], [40.01, 10], [30, 20.01], [19.99, 10]];
  assert_equals(points.map(function(p) { return c.isPointInPath(p[0], p[1]) ? 1 : 0; }).join(''), '11111111000');
  c.beginPath();
  c.arc(50, 50, 10, 0, 7);
  assert_true(c.isPointInPath(60, 50) && c.isPointInPath(50, 60) && c.isPointInPath(40, 50));
  c.beginPath();
  c.moveTo(10, 10);
  c.lineTo(30, 30);
  assert_false(c.isPointInPath(20, 20), 'a lone line has no inside');
  c.beginPath();
  c.moveTo(10, 10);
  c.lineTo(10, 10);
  assert_false(c.isPointInPath(10, 10));
}, 'isPointInPath counts the outline as inside (WPT 2d.path.isPointInPath.edge)');

test(function() {
  var host = document.createElement('canvas');
  host.width = host.height = 20;
  document.body.appendChild(host);
  var c = host.getContext('2d');
  var outside = document.createElement('button');
  document.body.appendChild(outside);
  outside.focus();
  assert_true(document.activeElement === outside);
  c.rect(5, 5, 10, 10);
  c.drawFocusIfNeeded(outside);
  assert_equals(px(c, 5, 10), '0,0,0,0', 'not a descendant of the canvas');
  host.remove();
  outside.remove();
  // The page's focus management does not focus unrendered fallback content yet, so the positive case uses a document
  // without a browsing context.
  var doc = document.implementation.createHTMLDocument('');
  var canvas = doc.createElement('canvas');
  canvas.width = canvas.height = 20;
  doc.body.appendChild(canvas);
  var inside = doc.createElement('button');
  canvas.appendChild(inside);
  inside.focus();
  var g = canvas.getContext('2d');
  g.rect(5, 5, 10, 10);
  g.drawFocusIfNeeded(inside);
  assert_true(g.getImageData(5, 10, 1, 1).data[3] > 0, 'fallback content');
}, 'drawFocusIfNeeded only rings the canvas\'s own content');

test(function() {
  var buf = new ArrayBuffer(4 * 4 * 2 + 8);
  var a = new Uint8ClampedArray(buf, 8, 4 * 4 * 2);
  var d = new ImageData(a, 4, 2);
  assert_true(d.data === a, 'the array is used, not copied');
  assert_true(d.data.buffer === buf);
  assert_equals([d.data.byteOffset, d.width, d.height].join(), '8,4,2');
  a[0] = 200;
  a[3] = 255;
  var c = mk(10, 10);
  c.putImageData(d, 0, 0);
  assert_equals(px(c, 0, 0), '200,0,0,255');
  a[1] = 100;
  c.putImageData(d, 0, 0);
  assert_equals(px(c, 0, 0), '200,100,0,255', 'writes after construction are seen');
  structuredClone(buf, {transfer: [buf]});
  assert_true(d.data === a);
  assert_equals([d.data.length, d.width].join(), '0,4');
  assert_throws_dom('InvalidStateError', function() { c.putImageData(d, 0, 0); });
  var own = c.createImageData(2, 2);
  own.data.buffer.transfer();
  assert_throws_dom('InvalidStateError', function() { c.putImageData(own, 0, 0); });
  assert_throws_dom('InvalidStateError', function() { new ImageData(new Uint8ClampedArray(0), 1); });
  assert_throws_dom('InvalidStateError', function() { new ImageData(new Float16Array(8), 2); });
  assert_throws_dom('InvalidStateError', function() { new ImageData(new Uint8ClampedArray(8), 2, 1, {pixelFormat: 'rgba-float16'}); });
  assert_throws_dom('IndexSizeError', function() { new ImageData(new Uint8Array(8), 2); });
  assert_throws_js(TypeError, function() { ImageData(1, 1); });
  assert_equals(new ImageData(new Uint8ClampedArray(8), 2, undefined).height, 1);
}, 'ImageData over the caller\'s array');

promise_test(function(t) {
  var d = new ImageData(2, 2);
  d.data.buffer.transfer();
  return promise_rejects_dom(t, 'InvalidStateError', createImageBitmap(d));
}, 'createImageBitmap of detached ImageData');

promise_test(function() {
  var s = mk(4, 2);
  s.fillStyle = '#0f0';
  s.fillRect(0, 0, 4, 2);
  return Promise.all([createImageBitmap(s.canvas), createImageBitmap(s.canvas)]).then(function(bitmaps) {
    var b = bitmaps[0], listOnly = bitmaps[1];
    var moved = structuredClone({image: b}, {transfer: [b]}).image;
    assert_equals([b.width, b.height, moved.width, moved.height].join(), '0,0,4,2');
    assert_true(moved instanceof ImageBitmap);
    var c = mk(4, 4);
    c.drawImage(moved, 0, 0);
    assert_equals(px(c, 1, 1), '0,255,0,255');
    structuredClone(null, {transfer: [listOnly]});
    assert_equals(listOnly.width, 0, 'transferred although not in the value');
    assert_throws_dom('DataCloneError', function() { structuredClone(b, {transfer: [b]}); });
  });
}, 'structuredClone transfers an ImageBitmap');

test(function() {
  var o = new OffscreenCanvas(30, 20);
  var p = structuredClone(o, {transfer: [o]});
  assert_equals([o.width, o.height, p.width, p.height].join(), '0,0,30,20');
  assert_true(p instanceof OffscreenCanvas);
  assert_throws_dom('DataCloneError', function() { structuredClone(o, {transfer: [o]}); });
  assert_throws_dom('InvalidStateError', function() { o.getContext('2d'); });
  o.width = 5;
  assert_equals(o.width, 0);
  var q = new OffscreenCanvas(3, 3);
  q.getContext('2d');
  assert_throws_dom('InvalidStateError', function() { structuredClone(q, {transfer: [q]}); });
  assert_equals(q.width, 3);
  assert_throws_dom('DataCloneError', function() { structuredClone(new OffscreenCanvas(1, 1)); });
  var element = document.createElement('canvas');
  element.width = 7;
  element.height = 8;
  var off = element.transferControlToOffscreen();
  var moved = structuredClone(off, {transfer: [off]});
  assert_equals([off.width, moved.width, moved.height].join(), '0,7,8');
  var g = moved.getContext('2d');  // the placeholder now follows the new canvas
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 7, 8);
  var c = mk(10, 10);
  c.drawImage(element, 0, 0);
  assert_equals(px(c, 3, 3), '255,0,0,255');
}, 'structuredClone transfers an OffscreenCanvas');

promise_test(function(t) {
  return promise_rejects_dom(t, 'InvalidStateError', new OffscreenCanvas(3, 3).convertToBlob());
}, 'convertToBlob needs a context');

test(function() {
  // [fillStyle, its pixel as display-p3, the pixel read back as srgb]
  [['#f00', '234,51,35,255', '255,0,0,255'], ['#0f0', '117,251,76,255', '0,255,0,255'], ['#00f', '0,0,245,255', '0,0,255,255'],
   ['#808080', '128,128,128,255', '128,128,128,255'], ['rgb(200, 100, 50)', '187,105,62,255', '200,100,50,255']].forEach(function(t) {
    var c = mk(4, 4);
    c.fillStyle = t[0];
    c.fillRect(0, 0, 4, 4);
    var p3 = c.getImageData(0, 0, 1, 1, {colorSpace: 'display-p3'});
    assert_equals(p3.colorSpace, 'display-p3');
    near(p3.data.join(), t[1], 1, t[0] + ' as p3');
    var w = mk(4, 4, {colorSpace: 'display-p3'});
    w.fillStyle = t[0];
    w.fillRect(0, 0, 4, 4);
    var own = w.getImageData(0, 0, 1, 1);
    assert_equals(own.colorSpace, 'display-p3');
    near(own.data.join(), t[1], 1, t[0] + ' on a p3 canvas');
    near(w.getImageData(0, 0, 1, 1, {colorSpace: 'srgb'}).data.join(), t[2], 3, t[0] + ' back to srgb');
    c.putImageData(p3, 1, 1);
    near(px(c, 1, 1), t[2], 3, t[0] + ' put from p3');
  });
}, 'getImageData and putImageData convert between sRGB and display-p3');

test(function() {
  var d = new ImageData(2, 1, {pixelFormat: 'rgba-float16'});
  assert_true(d.data instanceof Float16Array);
  assert_equals([d.data.length, d.pixelFormat].join(), '8,rgba-float16');
  var c = mk(4, 4);
  c.fillStyle = 'rgb(255, 128, 0)';
  c.fillRect(0, 0, 4, 4);
  var g = c.getImageData(0, 0, 1, 1, {pixelFormat: 'rgba-float16'});
  assert_true(g.data instanceof Float16Array);
  assert_equals(Array.from(g.data).join(), '1,0.501953125,0,1');
  d.data.set([0.5, 1.5, -1, 1, 0, 0, 1, 0.5]);
  c.putImageData(d, 0, 0);
  assert_equals(px(c, 0, 0) + ' ' + px(c, 1, 0), '128,255,0,255 0,0,255,128');
  assert_true(c.createImageData(d).data instanceof Float16Array);
  var f = new ImageData(new Float16Array([1, 0, 0, 1]), 1, 1, {pixelFormat: 'rgba-float16'});
  var copy = structuredClone(f);
  assert_equals([copy.pixelFormat, Array.from(copy.data).join()].join(), 'rgba-float16,1,0,0,1');
}, 'rgba-float16 ImageData');

test(function() {
  // [text, font, width, left, right, ascent, descent]
  [['\u{1F600}', '40px sans-serif', 40, 1, 42, 37, 6], ['\u{1F600}', '16px Helvetica', 20, 1, 21, 17, 5],
   ['\u2764\uFE0F', '40px sans-serif', 40, 1, 42, 37, 6], ['\u{1F1FA}\u{1F1F8}', '40px sans-serif', 40, 1, 42, 37, 6],
   ['a\u{1F600}b', '40px Helvetica', 84.49, -1.6, 82.97, 37, 6],
   ['\u{1F468}\u200D\u{1F469}\u200D\u{1F467}', '40px sans-serif', 40, 1, 42, 37, 6]].forEach(function(t) {
    var c = mk(150, 80);
    c.font = t[1];
    var m = c.measureText(t[0]);
    assert_approx_equals(m.width, t[2], 0.05, t[0] + ' width');
    assert_approx_equals(m.actualBoundingBoxLeft, t[3], 0.05, t[0] + ' left');
    assert_approx_equals(m.actualBoundingBoxRight, t[4], 1, t[0] + ' right');
    assert_equals(m.actualBoundingBoxAscent, t[5], t[0] + ' ascent');
    assert_equals(m.actualBoundingBoxDescent, t[6], t[0] + ' descent');
    c.fillText(t[0], 5, 55);
    var d = c.getImageData(0, 0, 150, 80).data, coloured = 0;
    for (var i = 0; i < d.length; i += 4)
      if (d[i + 3] > 64 && (d[i] !== d[i + 1] || d[i + 1] !== d[i + 2])) coloured++;
    assert_true(coloured > 200, t[0] + ' is drawn in colour: ' + coloured);
  });
}, 'emoji are drawn and measured');

test(function() {
  function alphaAt(body) {
    var c = mk(60, 60);
    c.font = '40px sans-serif';
    body(c);
    var d = c.getImageData(0, 0, 60, 60).data, max = 0;
    for (var i = 3; i < d.length; i += 4) max = Math.max(max, d[i]);
    return max;
  }
  assert_equals(alphaAt(function(c) { c.strokeText('\u{1F600}', 5, 45); }), 255, 'stroked emoji show their image');
  assert_approx_equals(alphaAt(function(c) { c.globalAlpha = 0.5; c.fillText('\u{1F600}', 5, 45); }), 128, 2);
  assert_approx_equals(alphaAt(function(c) { c.fillStyle = 'rgba(0, 0, 0, 0.5)'; c.fillText('\u{1F600}', 5, 45); }), 128, 2);
  assert_equals(alphaAt(function(c) { c.fillStyle = 'transparent'; c.fillText('\u{1F600}', 5, 45); }), 0);
  var c = mk(60, 60);
  c.font = '20px sans-serif';
  c.shadowColor = '#00f';
  c.shadowOffsetX = 30;
  c.fillText('\u{1F600}', 2, 30);
  assert_equals(px(c, 42, 24), '0,0,255,255', 'the shadow is the silhouette');
}, 'colour glyphs follow alpha and shadows');

test(function() {
  [Infinity, -Infinity, NaN, 0, -1, 1e300].forEach(function(w) {
    var c = mk(100, 50);
    c.font = '30px Helvetica';
    c.fillText('WWW', 0, 30, w);
    c.strokeText('WWW', 0, 30, w);
    assert_equals(c.getImageData(0, 0, 100, 50).data.some(function(v) { return v !== 0; }), w === 1e300, String(w));
  });
}, 'maxWidth that is not a positive finite number draws nothing');

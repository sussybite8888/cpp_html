// The <canvas> element's bitmap APIs on top of the 2D context: toDataURL, toBlob, transferControlToOffscreen and the
// origin-clean flag (HTML §4.12.5; WPT html/canvas/element/{the-canvas-element,manual/security}).
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 10;
  c.height = h || 10;
  return c.getContext('2d');
}

test(function() {
  var c = ctx(4, 4);
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 4, 4);
  var url = c.canvas.toDataURL();
  assert_regexp_match(url, /^data:image\/png;base64,/);
  assert_equals(c.canvas.toDataURL('image/png', 0.5).slice(0, 22), 'data:image/png;base64,');
  assert_regexp_match(c.canvas.toDataURL('image/jpeg', 0.9), /^data:image\/jpeg;base64,/);
  assert_regexp_match(c.canvas.toDataURL('image/bogus'), /^data:image\/png;base64,/);
  var z = document.createElement('canvas');
  z.width = 0;
  assert_equals(z.toDataURL(), 'data:,');
}, 'toDataURL');

test(function() {
  var c = ctx(2, 2);
  c.fillRect(0, 0, 2, 2);
  var src = c.canvas.toDataURL();
  var img = new Image();
  var done = false;
  img.onload = function() { done = true; };
  img.src = src;
  assert_equals(img.src, src);
}, 'a data URL round trips through an image');

promise_test(function(t) {
  var c = ctx(3, 3);
  c.fillStyle = '#00f';
  c.fillRect(0, 0, 3, 3);
  return new Promise(function(resolve) { c.canvas.toBlob(resolve); }).then(function(blob) {
    assert_true(blob instanceof Blob);
    assert_equals(blob.type, 'image/png');
    return new Promise(function(resolve) { c.canvas.toBlob(resolve, 'image/jpeg', 0.8); });
  }).then(function(blob) {
    assert_equals(blob.type, 'image/jpeg');
    assert_throws_js(TypeError, function() { c.canvas.toBlob(); });
    assert_throws_js(TypeError, function() { c.canvas.toBlob(null); });
    assert_throws_js(TypeError, function() { c.canvas.toBlob(5); });
    var z = document.createElement('canvas');
    z.width = 0;
    return new Promise(function(resolve) { z.toBlob(resolve); });
  }).then(function(blob) {
    assert_equals(blob, null, 'an empty canvas yields null');
  });
}, 'toBlob');

test(function() {
  var canvas = document.createElement('canvas');
  canvas.width = 20;
  canvas.height = 10;
  var offscreen = canvas.transferControlToOffscreen();
  assert_true(offscreen instanceof OffscreenCanvas);
  assert_equals(offscreen.width, 20);
  assert_equals(offscreen.height, 10);
  assert_throws_dom('InvalidStateError', function() { canvas.getContext('2d'); });
  assert_throws_dom('InvalidStateError', function() { canvas.transferControlToOffscreen(); });
  assert_throws_dom('InvalidStateError', function() { canvas.width = 5; });
  var g = offscreen.getContext('2d');
  g.fillStyle = '#f00';
  g.fillRect(0, 0, 20, 10);
  assert_equals(Array.from(g.getImageData(1, 1, 1, 1).data).join(), '255,0,0,255');
  var used = document.createElement('canvas');
  used.getContext('2d');
  assert_throws_dom('InvalidStateError', function() { used.transferControlToOffscreen(); });
}, 'transferControlToOffscreen');

test(function() {
  var a = ctx(4, 4);
  var b = document.createElement('canvas');
  b.width = 4;
  b.height = 4;
  var g = b.getContext('2d');
  g.drawImage(a.canvas, 0, 0);
  assert_equals(g.canvas.toDataURL().slice(0, 9), 'data:imag', 'same-origin canvases do not taint');
  g.getImageData(0, 0, 1, 1);
  var img = new Image();  // not loaded: draws nothing and taints nothing
  g.drawImage(img, 0, 0);
  g.getImageData(0, 0, 1, 1);
}, 'origin-clean canvases stay readable');

function frame() { return new Promise(function(resolve) { requestAnimationFrame(function() { resolve(); }); }); }
function frames() { return frame().then(frame).then(frame); }
function placeholder() {
  var e = document.createElement('canvas');
  e.width = 20;
  e.height = 20;
  document.body.appendChild(e);
  return e;
}
function size(e) {
  var r = e.getBoundingClientRect();
  return [e.width, e.height, e.getAttribute('width'), e.getAttribute('height'), r.width, r.height].join();
}

promise_test(function() {
  var e = placeholder(), o = e.transferControlToOffscreen();
  o.getContext('2d');
  return frames().then(function() {
    o.width = 60;
    o.height = 50;
    assert_equals(size(e), '20,20,20,20,20,20', 'unchanged in the same task');
    return new Promise(function(resolve) { requestAnimationFrame(function() { assert_equals(e.width, 20, 'first frame'); resolve(); }); });
  }).then(frames).then(function() {
    assert_equals(size(e), '60,50,60,50,60,50');
    o.width = 70;
    o.width = 30;
    return frames();
  }).then(function() {
    assert_equals(size(e), '30,50,30,50,30,50', 'the last size wins');
    assert_throws_dom('InvalidStateError', function() { e.width = 3; });
    e.remove();
  });
}, 'resizing a transferred OffscreenCanvas resizes its placeholder canvas');

promise_test(function() {
  var none = placeholder(), withoutContext = none.transferControlToOffscreen();
  var e = placeholder(), o = e.transferControlToOffscreen();
  var b = o.getContext('bitmaprenderer');
  withoutContext.width = 45;
  return createImageBitmap(ctx(50, 40).canvas).then(function(bitmap) {
    b.transferFromImageBitmap(bitmap);
    return frames();
  }).then(function() {
    assert_equals(size(none), '20,20,20,20,20,20', 'no context, no frames');
    assert_equals(size(e), '50,40,50,40,50,40', 'the size of the transferred bitmap');
    o.width = 33;
    return frames();
  }).then(function() {
    assert_equals(e.width, 50);
    none.remove();
    e.remove();
  });
}, 'a placeholder canvas takes the size of the frames of its OffscreenCanvas');

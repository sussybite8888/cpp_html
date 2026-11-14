// HTMLCanvasElement.getContext (HTML §4.12.5.1) for the context ids this engine has no context for: null, as Chrome answers
// (tests/probes/github-hero/getcontext.chrome.json), except "webgpu", a GPUCanvasContext in Chrome and null here (no WebGPU,
// ARCHITECTURE.md §19). "2d" and "bitmaprenderer" still throw NotSupportedError until canvas2d binds
// CanvasRenderingContext2D and ImageBitmapRenderingContext.
test(function() {
  var ids = ['webgl', 'experimental-webgl', 'webgl2', 'webgpu', 'bogus', '', '2D', 'WebGL', 'webgl ', ' webgl', 'webgl3',
             'experimental-webgl2', 'moz-webgl', 'null', 'undefined', 'BitmapRenderer'];
  ids.forEach(function(id) {
    assert_equals(document.createElement('canvas').getContext(id), null, JSON.stringify(id));
  });
  var c = document.createElement('canvas');
  assert_equals(c.getContext(null), null, 'null converts to "null"');
  assert_equals(c.getContext(undefined), null, 'undefined converts to "undefined"');
  assert_equals(c.getContext(2), null, 'numbers convert to strings');
  assert_equals(c.getContext('webgl', {alpha: false}), null, 'options are not read for unsupported ids');
  assert_equals(c.getContext('x'), null, 'a failed call leaves the context mode unset');
  assert_equals(c.getContext('webgl'), null);
}, 'getContext returns null for unsupported context ids and failed WebGL/WebGPU creation');

test(function() {
  var c = document.createElement('canvas');
  assert_equals(HTMLCanvasElement.prototype.getContext.length, 1);
  assert_throws_js(TypeError, function() { c.getContext(); }, 'contextId is required');
  assert_throws_js(TypeError, function() { c.getContext(Symbol('webgl')); }, 'a Symbol does not convert to DOMString');
  assert_throws_js(TypeError, function() { HTMLCanvasElement.prototype.getContext.call(document.body, 'webgl'); },
                   'the receiver must be a canvas');
  var calls = 0;
  c.getContext({toString: function() { ++calls; return 'webgl'; }});
  assert_equals(calls, 1, 'contextId is converted once');
}, 'getContext argument conversion');

test(function() {
  // github.com's landing page, verbatim apart from names: run in a React passive effect, a throw here sent the page's error
  // boundary into a remount loop that hit the script time limit.
  var e = document.createElement('canvas');
  var t = e.getContext('webgl') || e.getContext('experimental-webgl');
  assert_false(!!(t && t instanceof WebGLRenderingContext));
}, 'the WebGL feature test does not throw');

test(function() {
  var c = document.createElement('canvas');
  assert_throws_dom('NotSupportedError', function() { c.getContext('2d'); });
  assert_throws_dom('NotSupportedError', function() { c.getContext('bitmaprenderer'); });
}, 'contexts without bindings yet still throw NotSupportedError');

// CanvasState, CanvasCompositing, CanvasPathDrawingStyles and the attribute grammar of the 2D context (HTML §4.12.5.1,
// WPT html/canvas/element/{state,line-styles,compositing,shadows}). Expected values are Chrome 157's
// (tests/probes/canvas2d/state.chrome.json).
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 20;
  c.height = h || 20;
  return c.getContext('2d');
}
function px(c, x, y) { return Array.from(c.getImageData(x, y, 1, 1).data).join(); }

test(function() {
  var c = ctx();
  assert_true(c instanceof CanvasRenderingContext2D);
  assert_equals(Object.prototype.toString.call(c), '[object CanvasRenderingContext2D]');
  assert_true(c.canvas instanceof HTMLCanvasElement);
  assert_equals(c.globalAlpha, 1);
  assert_equals(c.globalCompositeOperation, 'source-over');
  assert_equals(c.imageSmoothingEnabled, true);
  assert_equals(c.imageSmoothingQuality, 'low');
  assert_equals(c.fillStyle, '#000000');
  assert_equals(c.strokeStyle, '#000000');
  assert_equals(c.shadowColor, 'rgba(0, 0, 0, 0)');
  assert_equals(c.shadowBlur, 0);
  assert_equals(c.filter, 'none');
  assert_equals(c.lineWidth, 1);
  assert_equals(c.lineCap, 'butt');
  assert_equals(c.lineJoin, 'miter');
  assert_equals(c.miterLimit, 10);
  assert_equals(c.lineDashOffset, 0);
  assert_equals(c.font, '10px sans-serif');
  assert_equals(c.textAlign, 'start');
  assert_equals(c.textBaseline, 'alphabetic');
  assert_equals(c.direction, 'inherit');
  assert_equals(c.letterSpacing, '0px');
  assert_equals(c.wordSpacing, '0px');
  assert_equals(c.fontKerning, 'auto');
  assert_equals(c.fontStretch, 'normal');
  assert_equals(c.fontVariantCaps, 'normal');
  assert_equals(c.textRendering, 'auto');
  assert_equals(c.isContextLost(), false);
}, 'initial drawing state (state.initial)');

test(function() {
  assert_throws_js(TypeError, function() { new CanvasRenderingContext2D(); });
  assert_throws_js(TypeError, function() { new CanvasGradient(); });
  assert_throws_js(TypeError, function() { new TextMetrics(); });
  assert_throws_js(TypeError, function() { new ImageBitmap(); });
  var names = Object.getOwnPropertyNames(CanvasRenderingContext2D.prototype);
  ['arc', 'arcTo', 'beginPath', 'bezierCurveTo', 'clearRect', 'clip', 'closePath', 'createConicGradient', 'createImageData',
   'createLinearGradient', 'createPattern', 'createRadialGradient', 'drawFocusIfNeeded', 'drawImage', 'ellipse', 'fill', 'fillRect',
   'fillText', 'getContextAttributes', 'getImageData', 'getLineDash', 'getTransform', 'isContextLost', 'isPointInPath',
   'isPointInStroke', 'lineTo', 'measureText', 'moveTo', 'putImageData', 'quadraticCurveTo', 'rect', 'reset', 'resetTransform',
   'restore', 'rotate', 'roundRect', 'save', 'scale', 'setLineDash', 'setTransform', 'stroke', 'strokeRect', 'strokeText',
   'transform', 'translate', 'canvas', 'fillStyle', 'font', 'filter', 'lang', 'letterSpacing', 'wordSpacing'].forEach(function(n) {
    assert_in_array(n, names, n);
  });
}, 'interface members');

test(function() {
  var c = ctx();
  c.save();
  c.fillStyle = '#f00';
  c.lineWidth = 7;
  c.setLineDash([2, 3]);
  c.translate(3, 4);
  c.globalAlpha = 0.5;
  c.restore();
  assert_equals(c.fillStyle, '#000000');
  assert_equals(c.lineWidth, 1);
  assert_equals(c.getLineDash().length, 0);
  assert_equals(c.globalAlpha, 1);
  assert_equals(c.getTransform().e, 0);
  c.restore();  // restore() without save() does nothing
  c.fillStyle = 'blue';
  c.restore();
  assert_equals(c.fillStyle, '#0000ff');
}, 'save and restore (state.save.restore)');

test(function() {
  var c = ctx();
  c.fillStyle = '#123456';
  c.lineWidth = 3;
  c.save();
  c.translate(5, 5);
  c.fillRect(0, 0, 20, 20);
  c.reset();
  assert_equals(c.fillStyle, '#000000');
  assert_equals(c.lineWidth, 1);
  assert_equals(c.getTransform().e, 0);
  assert_equals(px(c, 10, 10), '0,0,0,0');
  c.restore();
  assert_equals(c.fillStyle, '#000000', 'reset empties the state stack');
}, 'reset() restores the initial state and clears the bitmap');

test(function() {
  var c = ctx();
  var cases = {
    'red': '#ff0000', '#f00': '#ff0000', '#ff000080': 'rgba(255, 0, 0, 0.5)', '#F0F': '#ff00ff', 'rgb(1,2,3)': '#010203',
    'rgba(1,2,3,0.5)': 'rgba(1, 2, 3, 0.5)', 'rgba(1,2,3,0.123)': 'rgba(1, 2, 3, 0.12)', 'rgba(1,2,3,1)': '#010203',
    'hsl(120 100% 30%)': '#009900', 'hsla(120,100%,30%,.5)': 'rgba(0, 153, 0, 0.5)', 'hwb(0 0% 0%)': '#ff0000',
    'transparent': 'rgba(0, 0, 0, 0)', 'currentcolor': '#000000', 'RED': '#ff0000', ' blue ': '#0000ff',
    'rgb(300,-5,2.5)': '#ff0003', 'rgb(10% 20% 30%)': '#1a334d', 'rgba(0,0,0,0.004)': 'rgba(0, 0, 0, 0.004)',
    'rgb(0 0 0 / 50%)': 'rgba(0, 0, 0, 0.5)', 'lab(50% 40 59)': 'lab(50 40 59)', 'oklch(0.7 0.1 120)': 'oklch(0.7 0.1 120)',
    'color(display-p3 1 0 0)': 'color(display-p3 1 0 0)', 'color-mix(in srgb, red, blue)': 'color(srgb 0.5 0 0.5)'
  };
  for (var input in cases) {
    c.fillStyle = '#123456';
    c.fillStyle = input;
    assert_equals(c.fillStyle, cases[input], input);
  }
  ['bogus', '', '#12', 'red blue', 'inherit', 'initial', 'var(--x)', 'light-dark(red, blue)'].forEach(function(bad) {
    c.fillStyle = '#123456';
    c.fillStyle = bad;
    assert_equals(c.fillStyle, '#123456', 'invalid ' + bad);
  });
  c.strokeStyle = 'rgba(255,255,255,.2)';
  assert_equals(c.strokeStyle, 'rgba(255, 255, 255, 0.2)');
  c.shadowColor = 'bogus';
  assert_equals(c.shadowColor, 'rgba(0, 0, 0, 0)');
  c.shadowColor = 'rgba(1,2,3,.5)';
  assert_equals(c.shadowColor, 'rgba(1, 2, 3, 0.5)');
}, 'colour grammar and serialization (fill-and-stroke-styles)');

test(function() {
  var c = ctx();
  c.fillStyle = 'currentcolor';
  assert_equals(c.fillStyle, '#000000');
  var canvas = document.createElement('canvas');
  canvas.style.color = 'rgb(0, 128, 0)';
  document.body.appendChild(canvas);
  var g = canvas.getContext('2d');
  g.fillStyle = 'currentcolor';
  assert_equals(g.fillStyle, '#008000', 'the canvas element\'s color');
  g.fillRect(0, 0, 4, 4);
  assert_equals(Array.from(g.getImageData(1, 1, 1, 1).data).join(), '0,128,0,255');
  canvas.remove();
}, 'currentcolor resolves against the canvas element');

// Chrome reads only the inline `color` declaration of a connected canvas (review3.chrome.json "currentColor").
test(function() {
  var sheet = document.createElement('style');
  sheet.textContent = 'body { color: #fff } .s { color: rgb(9, 8, 7) } .i { color: rgb(20, 30, 40) !important }';
  document.head.appendChild(sheet);
  function colors(setup, detached) {
    var e = document.createElement('canvas');
    setup(e);
    if (!detached) document.body.appendChild(e);
    var g = e.getContext('2d');
    g.fillStyle = '#123';
    g.fillStyle = 'currentcolor';
    g.shadowColor = '#123';
    g.shadowColor = ' CurrentColor ';
    g.strokeStyle = '#123';
    g.strokeStyle = 'color-mix(in srgb, currentcolor, currentcolor)';
    var out = [g.fillStyle, g.shadowColor, g.strokeStyle];
    e.remove();
    return out;
  }
  var black = ['#000000', '#000000', 'color(srgb 0 0 0)'].join();
  var none = {
    inherited: function() {}, sheet: function(e) { e.className = 's'; }, inherit: function(e) { e.style.color = 'inherit'; },
    'var()': function(e) { e.style.setProperty('--x', 'red'); e.style.color = 'var(--x)'; },
    currentcolor: function(e) { e.style.color = 'currentcolor'; }, system: function(e) { e.style.color = 'LinkText'; },
    'color-mix': function(e) { e.style.color = 'color-mix(in srgb, red, blue)'; },
    'light-dark': function(e) { e.style.color = 'light-dark(red, blue)'; }
  };
  for (var name in none) assert_equals(colors(none[name]).join(), black, name);
  assert_equals(colors(function(e) { e.style.color = 'rgb(1, 2, 3)'; }, true).join(), black, 'detached');
  assert_equals(colors(function(e) { e.className = 'i'; e.style.color = 'rgb(1, 2, 3)'; })[0], '#010203', 'inline, not computed');
  assert_equals(colors(function(e) { e.style.color = 'RebeccaPurple'; })[0], '#663399');
  assert_equals(colors(function(e) { e.style.display = 'none'; e.style.color = 'hsl(120 100% 25% / 0.5)'; })[1], 'rgba(0, 128, 0, 0.5)');
  assert_equals(colors(function(e) { e.style.color = 'oklch(0.5 0.1 40)'; })[0], 'oklch(0.5 0.1 40)');
  sheet.remove();
}, 'currentcolor reads the inline declaration only');

test(function() {
  var e = document.createElement('canvas');
  e.style.color = 'blue';
  document.body.appendChild(e);
  var c = e.getContext('2d');
  c.filter = 'drop-shadow(10px 0 0 currentcolor)';
  c.fillStyle = '#0f0';
  c.fillRect(0, 0, 5, 5);
  assert_equals(Array.from(c.getImageData(12, 2, 1, 1).data).join(), '0,0,0,255');
  e.remove();
}, 'currentcolor in a filter is black');

test(function() {
  var c = ctx();
  var cases = [['globalAlpha', [0.5, 2, -1, NaN, Infinity, '0.3'], [0.5, 0.5, 0.5, 0.5, 0.5, 0.3]],
               ['lineWidth', [0, -1, 5, NaN, Infinity, '2'], [1, 1, 5, 5, 5, 2]],
               ['miterLimit', [0, -2, 3], [10, 10, 3]],
               ['shadowBlur', [-1, 5, NaN], [0, 5, 5]],
               ['shadowOffsetX', [3, Infinity, -2], [3, 3, -2]],
               ['lineDashOffset', [4, NaN], [4, 4]]];
  cases.forEach(function(row) {
    var got = row[1].map(function(v) { c[row[0]] = v; return c[row[0]]; });
    assert_array_equals(got, row[2], row[0]);
  });
}, 'invalid numeric assignments are ignored');

test(function() {
  var c = ctx();
  var cases = [['textAlign', ['left', 'bogus', 'center', 'end', 'LEFT'], ['left', 'left', 'center', 'end', 'end']],
               ['textBaseline', ['top', 'bogus', 'hanging'], ['top', 'top', 'hanging']],
               ['lineCap', ['round', 'bogus', 'square'], ['round', 'round', 'square']],
               ['lineJoin', ['bevel', 'bogus'], ['bevel', 'bevel']],
               ['direction', ['rtl', 'bogus', 'ltr'], ['rtl', 'rtl', 'ltr']],
               ['imageSmoothingQuality', ['high', 'bogus', 'medium'], ['high', 'high', 'medium']],
               ['fontKerning', ['none', 'bogus'], ['none', 'none']],
               ['fontStretch', ['ultra-condensed', 'bogus'], ['ultra-condensed', 'ultra-condensed']],
               ['fontVariantCaps', ['small-caps', 'bogus'], ['small-caps', 'small-caps']],
               ['textRendering', ['optimizeLegibility', 'bogus'], ['optimizeLegibility', 'optimizeLegibility']],
               ['globalCompositeOperation', ['xor', 'bogus', 'XOR', 'plus-lighter', 'lighter'], ['xor', 'xor', 'xor', 'xor', 'lighter']]];
  cases.forEach(function(row) {
    var got = row[1].map(function(v) { c[row[0]] = v; return c[row[0]]; });
    assert_array_equals(got, row[2], row[0]);
  });
}, 'enumerated attributes ignore invalid values');

test(function() {
  var c = ctx();
  c.setLineDash([1, 2, 3]);
  assert_array_equals(c.getLineDash(), [1, 2, 3, 1, 2, 3], 'odd lists repeat');
  c.setLineDash([1, -2]);
  assert_array_equals(c.getLineDash(), [1, 2, 3, 1, 2, 3], 'negative values are ignored');
  c.setLineDash([1, NaN]);
  assert_array_equals(c.getLineDash(), [1, 2, 3, 1, 2, 3]);
  c.setLineDash([]);
  assert_array_equals(c.getLineDash(), []);
  c.setLineDash([4, 2]);
  var d = c.getLineDash();
  d[0] = 99;
  assert_array_equals(c.getLineDash(), [4, 2], 'a copy');
  c.lineWidth = 2;
  c.setLineDash([4, 4]);
  c.lineDashOffset = 0;
  c.strokeStyle = '#00f';
  c.beginPath();
  c.moveTo(0, 10);
  c.lineTo(20, 10);
  c.stroke();
  assert_equals(px(c, 2, 10), '0,0,255,255');
  assert_equals(px(c, 6, 10), '0,0,0,0');
  assert_equals(px(c, 10, 10), '0,0,255,255');
}, 'line dashes');

test(function() {
  var c = ctx();
  c.lineWidth = 6;
  c.strokeStyle = '#000';
  c.beginPath();
  c.moveTo(5, 10);
  c.lineTo(15, 10);
  c.stroke();
  assert_equals(px(c, 3, 10), '0,0,0,0', 'butt cap');
  c.clearRect(0, 0, 20, 20);
  c.lineCap = 'square';
  c.stroke();
  assert_equals(px(c, 3, 10), '0,0,0,255', 'square cap');
  c.clearRect(0, 0, 20, 20);
  c.lineCap = 'round';
  c.stroke();
  assert_equals(px(c, 3, 10), '0,0,0,255', 'round cap');
  assert_true(c.getImageData(2, 7, 1, 1).data[3] < 40, 'round cap corner');
}, 'line caps');

test(function() {
  var c = ctx();
  c.font = '12px serif';
  assert_equals(c.font, '12px serif');
  var cases = {
    'bold 20px Arial': 'bold 20px Arial', '12pt Helvetica': '16px Helvetica',
    'italic small-caps 700 12px/20px "Times New Roman", serif': 'italic bold small-caps 12px "Times New Roman", serif',
    '2em serif': '20px serif', '120% sans-serif': '12px sans-serif', 'larger serif': '12px serif', 'normal normal normal 10px sans-serif': '10px sans-serif',
    '0px serif': '0px serif', 'xx-large serif': '32px serif', 'caption': '16px Arial', '300 14px serif': '300 14px serif',
    'bold italic 14px Helvetica Neue': 'italic bold 14px "Helvetica Neue"', '14px "Foo"': '14px Foo',
    '600 16px/1.5 sans-serif': '600 16px sans-serif', 'oblique 10deg 14px monospace': '14px monospace'
  };
  for (var input in cases) {
    c.font = '12px serif';
    c.font = input;
    assert_equals(c.font, cases[input], input);
  }
  ['16px', 'bogus', 'inherit', '-5px serif', '1001 14px serif', '14px serif !important', '12px Arial;', 'bold', '12px var(--x)'].forEach(function(bad) {
    c.font = '12px serif';
    c.font = bad;
    assert_equals(c.font, '12px serif', 'invalid ' + bad);
  });
}, 'font shorthand parsing and serialization');

test(function() {
  var c = ctx();
  ['2px', '1em', '-3px', '1.5px', '0.5em'].forEach(function(v) {
    c.letterSpacing = '0px';
    c.letterSpacing = v;
    assert_equals(c.letterSpacing, v, v);
  });
  ['0', '-0', '5', 'bogus', '10%', ' 4px ', '3.px', 'calc(1px + 1px)', '1px/**/', '1deg'].forEach(function(v) {
    c.letterSpacing = '3px';
    c.letterSpacing = v;
    assert_equals(c.letterSpacing, '3px', v);
    c.wordSpacing = '3px';
    c.wordSpacing = v;
    assert_equals(c.wordSpacing, '3px', v);
  });
  [['1e1px', '10px'], ['.5px', '0.5px'], ['+3px', '3px'], ['1.5Em', '1.5em'], ['1PX', '1px'], ['1vh', '1vh'], ['2rem', '2rem']].forEach(function(e) {
    c.letterSpacing = e[0];
    assert_equals(c.letterSpacing, e[1], e[0]);
  });
}, 'letterSpacing and wordSpacing take one CSS length dimension');

test(function() {
  var c = ctx();
  var cases = {
    'none': 'none', 'blur(5px)': 'blur(5px)', 'url(#a)': 'url(#a)', 'bogus': 'none', 'blur(2px) brightness(0.5)': 'blur(2px) brightness(0.5)',
    'drop-shadow(2px 2px 2px red)': 'drop-shadow(2px 2px 2px red)', 'grayscale(50%)': 'grayscale(50%)',
    'hue-rotate(90deg)': 'hue-rotate(90deg)', 'blur(-1px)': 'none', 'opacity(0.5) invert(1)': 'opacity(0.5) invert(1)'
  };
  for (var input in cases) {
    c.filter = 'none';
    c.filter = input;
    assert_equals(c.filter, cases[input], input);
  }
}, 'filter attribute');

test(function() {
  var c = ctx();
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 20, 20);
  c.filter = 'invert(1)';
  c.fillRect(0, 0, 10, 10);
  assert_equals(px(c, 5, 5), '0,255,255,255');
  assert_equals(px(c, 15, 15), '255,0,0,255');
  c.filter = 'none';
  c.clearRect(0, 0, 20, 20);
  c.filter = 'blur(3px)';
  c.fillStyle = '#000';
  c.fillRect(8, 8, 4, 4);
  var edge = c.getImageData(5, 10, 1, 1).data[3];
  assert_true(edge > 0 && edge < 255, 'blurred beyond the rectangle: ' + edge);
}, 'filters are applied to drawing');

test(function() {
  var c = ctx(30, 30);
  c.fillStyle = '#f00';
  c.shadowColor = '#000';
  c.shadowOffsetX = 6;
  c.shadowOffsetY = 6;
  c.fillRect(4, 4, 8, 8);
  assert_equals(px(c, 6, 6), '255,0,0,255');
  assert_equals(px(c, 14, 14), '0,0,0,255', 'shadow');
  assert_equals(px(c, 20, 20), '0,0,0,0');
  c.clearRect(0, 0, 30, 30);
  c.shadowOffsetX = c.shadowOffsetY = 0;
  c.shadowBlur = 0;
  c.fillRect(4, 4, 8, 8);
  assert_equals(px(c, 14, 14), '0,0,0,0', 'no offset or blur: no shadow');
  c.clearRect(0, 0, 30, 30);
  c.shadowColor = 'rgba(0,0,0,0)';
  c.shadowOffsetX = 5;
  c.fillRect(4, 4, 8, 8);
  assert_equals(px(c, 14, 6), '0,0,0,0', 'transparent shadow colour: no shadow');
}, 'shadows');

test(function() {
  var c = ctx();
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 20, 20);
  c.globalCompositeOperation = 'destination-out';
  c.fillRect(0, 0, 10, 20);
  assert_equals(px(c, 5, 5), '0,0,0,0');
  assert_equals(px(c, 15, 5), '255,0,0,255');
  c.globalCompositeOperation = 'source-in';
  c.fillStyle = '#0f0';
  c.fillRect(12, 0, 4, 20);
  assert_equals(px(c, 13, 5), '0,255,0,255');
  assert_equals(px(c, 18, 5), '0,0,0,0', 'source-in clears everything outside the shape');
  c.globalCompositeOperation = 'copy';
  c.fillStyle = '#00f';
  c.fillRect(0, 0, 2, 2);
  assert_equals(px(c, 1, 1), '0,0,255,255');
  assert_equals(px(c, 13, 5), '0,0,0,0', 'copy clears the rest');
}, 'compositing operators act on the whole canvas where the operator says so');

test(function() {
  var c = ctx();
  c.fillStyle = '#fff';
  c.fillRect(0, 0, 20, 20);
  c.globalCompositeOperation = 'multiply';
  c.fillStyle = '#808080';
  c.fillRect(0, 0, 10, 10);
  var p = c.getImageData(5, 5, 1, 1).data;
  assert_approx_equals(p[0], 128, 2);
  assert_equals(p[3], 255);
  c.globalCompositeOperation = 'lighter';
  c.fillStyle = 'rgb(200,200,200)';
  c.fillRect(10, 10, 5, 5);
  assert_equals(px(c, 12, 12), '255,255,255,255');
  c.globalCompositeOperation = 'source-over';
  c.globalAlpha = 0.5;
  c.fillStyle = '#000';
  c.fillRect(15, 0, 5, 5);
  assert_approx_equals(c.getImageData(17, 2, 1, 1).data[0], 128, 2);
}, 'blend modes and globalAlpha');

test(function() {
  var c = ctx();
  var attrs = c.getContextAttributes();
  assert_equals(attrs.alpha, true);
  assert_equals(attrs.colorSpace, 'srgb');
  assert_equals(attrs.colorType, 'unorm8');
  assert_equals(attrs.desynchronized, false);
  assert_equals(attrs.willReadFrequently, false);
  var o = document.createElement('canvas').getContext('2d', { alpha: false, willReadFrequently: true, colorSpace: 'display-p3' });
  attrs = o.getContextAttributes();
  assert_equals(attrs.alpha, false);
  assert_equals(attrs.willReadFrequently, true);
  assert_equals(attrs.colorSpace, 'display-p3');
  o.fillRect(0, 0, 1, 1);
  assert_equals(px(o, 0, 0), '0,0,0,255', 'an opaque canvas starts black');
  assert_throws_js(TypeError, function() { document.createElement('canvas').getContext('2d', 5); });
}, 'getContextAttributes and the creation dictionary');

test(function() {
  var canvas = document.createElement('canvas');
  var c = canvas.getContext('2d');
  assert_equals(canvas.getContext('2d'), c, 'the same object');
  assert_equals(canvas.getContext('bitmaprenderer'), null, 'the context mode is fixed');
  assert_equals(document.createElement('canvas').getContext('webgl'), null);
  assert_equals(document.createElement('canvas').getContext('webgl2'), null);
  assert_equals(document.createElement('canvas').getContext('bogus'), null);
  assert_equals(c.canvas, canvas);
  canvas.width = 50;
  assert_equals(c.canvas.width, 50);
  c.fillStyle = '#f00';
  c.fillRect(0, 0, 50, 5);
  canvas.width = 50;  // setting the width resets the bitmap and the state
  assert_equals(px(c, 1, 1), '0,0,0,0');
  assert_equals(c.fillStyle, '#000000');
}, 'getContext and canvas resets');

test(function() {
  var c = ctx();
  c.shadowColor = 'red';
  assert_equals(c.shadowColor, '#ff0000');
  c.shadowColor = 'color(srgb 1 0 0)';
  assert_equals(c.shadowColor, 'color(srgb 1 0 0)');
  c.shadowColor = 'bogus';
  assert_equals(c.shadowColor, 'color(srgb 1 0 0)');
}, 'shadowColor serializes as fillStyle does');

test(function() {
  var c = ctx(10, 4);
  function at(x) { return Array.from(c.getImageData(x, 2, 1, 1).data).join(); }
  function fresh() {
    c.globalCompositeOperation = 'source-over';
    c.globalAlpha = 1;
    c.fillStyle = '#f00';
    c.fillRect(0, 0, 10, 4);
    c.globalCompositeOperation = 'clear';
  }
  fresh();
  assert_equals(c.globalCompositeOperation, 'clear');
  c.globalAlpha = 0.5;
  c.fillStyle = 'transparent';
  c.fillRect(0, 0, 4, 4);
  assert_equals(at(1), '0,0,0,0', 'the paint does not matter');
  assert_equals(at(8), '255,0,0,255', 'outside the shape');
  fresh();
  var g = c.createLinearGradient(0, 0, 10, 0);
  g.addColorStop(0, 'transparent');
  c.fillStyle = g;
  c.fillRect(0, 0, 4, 4);
  assert_equals(at(1), '0,0,0,0', 'gradient');
  fresh();
  c.drawImage(ctx(4, 4).canvas, 0, 0, 4, 4);
  assert_equals(at(1), '0,0,0,0', 'transparent image');
  assert_equals(at(8), '255,0,0,255');
  c.globalCompositeOperation = 'source-over';
  assert_equals(c.globalCompositeOperation, 'source-over');
}, 'globalCompositeOperation clear');

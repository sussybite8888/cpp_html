// canvas2d: serialization and defaults of the 2D context state in Chrome (Chrome 157): colour parsing and
// serialization, the font/filter/letterSpacing getters, invalid assignments, defaults.
const out = {};
const c = document.createElement('canvas').getContext('2d');
const rec = (name, fn) => { try { out[name] = fn(); } catch (e) { out[name] = 'THROW ' + e.name; } };
const colors = ['red', '#f00', '#ff000080', '#F0F', 'rgb(1,2,3)', 'rgba(1,2,3,0.5)', 'rgba(1,2,3,0.123)', 'rgba(1,2,3,1)',
  'hsl(120 100% 30%)', 'hsla(120,100%,30%,.5)', 'hwb(0 0% 0%)', 'lab(50% 40 59)', 'oklch(0.7 0.1 120)',
  'color(display-p3 1 0 0)', 'color(srgb 1 0 0 / .5)', 'transparent', 'currentcolor', 'currentColor', 'CanvasText',
  'color-mix(in srgb, red, blue)', 'rgb(from red r g b)', 'rgb(0 0 0 / 50%)', 'bogus', '', '#12', 'red blue',
  'rgb(300,-5,2.5)', 'rgb(10% 20% 30%)', 'RED', ' blue ', 'rgba(0,0,0,0.5)', 'rgba(0,0,0,0.004)', 'rgba(0,0,0,0.996)',
  'rgba(255,255,255,.2)', 'rgba(1,2,3,0.2)', 'light-dark(red, blue)', 'inherit', 'initial', 'var(--x)'];
out.fill = {};
for (const col of colors) { c.fillStyle = '#123456'; c.fillStyle = col; out.fill[col] = c.fillStyle; }
out.shadow = {};
for (const col of ['red', 'rgba(1,2,3,.5)', 'bogus', 'currentcolor']) { c.shadowColor = 'rgba(0,0,0,0)'; c.shadowColor = col; out.shadow[col] = c.shadowColor; }
out.defaults = {};
for (const k of ['globalAlpha', 'globalCompositeOperation', 'imageSmoothingEnabled', 'imageSmoothingQuality', 'fillStyle', 'strokeStyle',
  'shadowOffsetX', 'shadowOffsetY', 'shadowBlur', 'shadowColor', 'filter', 'lineWidth', 'lineCap', 'lineJoin', 'miterLimit', 'lineDashOffset',
  'font', 'textAlign', 'textBaseline', 'direction', 'letterSpacing', 'wordSpacing', 'fontKerning', 'fontStretch', 'fontVariantCaps', 'textRendering', 'lang'])
  out.defaults[k] = c[k];
out.defaults.keys = Object.getOwnPropertyNames(Object.getPrototypeOf(c)).sort();
out.font = {};
for (const f of ['bold 20px Arial', '12pt Helvetica', 'italic small-caps 700 12px/20px "Times New Roman", serif', '2em serif', '120% sans-serif',
  'larger serif', 'normal normal normal 10px sans-serif', 'oblique 10deg 14px monospace', 'condensed 16px Arial', '16px', 'bogus', 'inherit',
  '0px serif', '-5px serif', 'xx-large serif', 'caption', 'menu', '12px system-ui', '12px "a b", c', '1e1px serif', '10px/1 serif',
  'bold italic 14px Helvetica Neue', 'ultra-condensed 14px serif', '300 14px serif', '1000 14px serif', '1001 14px serif', '700 italic 14px serif',
  '14px serif !important', '12px Arial;', 'bold', '600 16px/1.5 sans-serif', '14px "Foo"', 'x-small cursive', '12px var(--x)']) {
  c.font = '10px sans-serif'; c.font = f; out.font[f] = c.font;
}
out.filter = {};
for (const f of ['none', 'blur(5px)', 'url(#a)', 'bogus', 'blur(2px) brightness(0.5)', 'drop-shadow(2px 2px 2px red)', 'grayscale(50%)', 'hue-rotate(90deg)', 'blur(-1px)', 'opacity(0.5) invert(1)']) {
  c.filter = 'none'; c.filter = f; out.filter[f] = c.filter;
}
out.spacing = {};
for (const f of ['2px', '1em', '-3px', '0', '5', 'bogus', '10%', ' 4px ', '1.5px', '0.5em']) {
  c.letterSpacing = '0px'; c.letterSpacing = f; out.spacing[f] = c.letterSpacing;
}
out.enums = {};
for (const [k, vals] of [['textAlign', ['left', 'LEFT', 'bogus', 'center', 'end']], ['textBaseline', ['top', 'bogus', 'hanging']], ['lineCap', ['round', 'bogus']],
  ['direction', ['rtl', 'bogus']], ['imageSmoothingQuality', ['high', 'bogus']], ['globalCompositeOperation', ['xor', 'bogus', 'XOR', 'plus-lighter', 'plus-darker']],
  ['fontKerning', ['none', 'bogus']], ['fontStretch', ['ultra-condensed', 'bogus']], ['fontVariantCaps', ['small-caps', 'bogus']], ['textRendering', ['optimizeLegibility', 'bogus']]]) {
  out.enums[k] = vals.map(v => { const before = c[k]; try { c[k] = v; } catch (e) { return 'THROW ' + e.name; } return c[k]; });
}
out.numbers = {};
for (const [k, vals] of [['globalAlpha', [0.5, 2, -1, NaN, Infinity, '0.3']], ['lineWidth', [0, -1, 5, NaN, Infinity, '2']], ['miterLimit', [0, -2, 3]],
  ['shadowBlur', [-1, 5, NaN]], ['shadowOffsetX', [3, Infinity, -2]], ['lineDashOffset', [4, NaN]]]) {
  out.numbers[k] = vals.map(v => { c[k] = v; return c[k]; });
}
out.dash = {};
c.setLineDash([1, 2, 3]); out.dash.odd = c.getLineDash();
c.setLineDash([1, -2]); out.dash.neg = c.getLineDash();
c.setLineDash([1, NaN]); out.dash.nan = c.getLineDash();
c.setLineDash([]); out.dash.empty = c.getLineDash();
out.transform = {};
c.setTransform(1, 2, 3, 4, 5, 6); const m = c.getTransform(); out.transform.m = [m.a, m.b, m.c, m.d, m.e, m.f, m.is2D];
c.resetTransform();
out.errors = {};
rec('gradStop', () => { const g = c.createLinearGradient(0, 0, 1, 1); g.addColorStop(2, 'red'); });
rec('gradColor', () => { const g = c.createLinearGradient(0, 0, 1, 1); g.addColorStop(0.5, 'bogus'); });
rec('radialNeg', () => c.createRadialGradient(0, 0, -1, 0, 0, 1));
rec('radialInf', () => c.createRadialGradient(0, 0, Infinity, 0, 0, 1));
rec('linearNaN', () => !!c.createLinearGradient(NaN, 0, 1, 1));
rec('patternBad', () => c.createPattern(document.createElement('canvas'), 'bogus'));
rec('patternEmpty', () => { const o = document.createElement('canvas'); o.width = 0; return String(c.createPattern(o, 'repeat')); });
rec('patternNull', () => String(c.createPattern(document.createElement('canvas'), null)));
rec('arcNeg', () => c.arc(0, 0, -1, 0, 1));
rec('arcToNeg', () => c.arcTo(0, 0, 1, 1, -1));
rec('ellipseNeg', () => c.ellipse(0, 0, -1, 1, 0, 0, 1));
rec('roundRectNeg', () => c.roundRect(0, 0, 10, 10, -1));
rec('roundRect5', () => c.roundRect(0, 0, 10, 10, [1, 2, 3, 4, 5]));
rec('roundRectEmpty', () => c.roundRect(0, 0, 10, 10, []));
rec('getImageData0', () => c.getImageData(0, 0, 0, 5));
rec('getImageDataNaN', () => c.getImageData(NaN, 0, 5, 5).width);
rec('getImageDataNeg', () => { const d = c.getImageData(5, 5, -3, -2); return [d.width, d.height]; });
rec('createImageData0', () => c.createImageData(0, 5));
rec('createImageDataNeg', () => { const d = c.createImageData(-3, 2); return [d.width, d.height]; });
rec('createImageDataHuge', () => c.createImageData(1e9, 1e9));
rec('putNull', () => c.putImageData(null, 0, 0));
rec('drawImageNull', () => c.drawImage(null, 0, 0));
rec('drawImageBad', () => c.drawImage({}, 0, 0));
rec('drawImageArgs', () => c.drawImage(document.createElement('canvas'), 0, 0, 1));
rec('endLayer', () => c.endLayer());
rec('imageDataCtor', () => { const d = new ImageData(new Uint8ClampedArray(8), 2); return [d.width, d.height, d.colorSpace, d.pixelFormat]; });
rec('imageDataCtor2', () => new ImageData(new Uint8ClampedArray(7), 2));
rec('imageDataCtor3', () => new ImageData(new Uint8ClampedArray(8), 3));
rec('imageDataCtor4', () => new ImageData(new Uint8ClampedArray(8), 2, 3));
rec('imageDataCtor5', () => new ImageData(0, 1));
rec('imageDataCtor6', () => new ImageData(new Uint8ClampedArray(4), 1, 1, { colorSpace: 'display-p3' }).colorSpace);
rec('imageDataCtor7', () => new ImageData(1, 1, { colorSpace: 'bogus' }));
rec('imageDataF16', () => { const d = new ImageData(2, 2, { pixelFormat: 'rgba-float16' }); return [d.pixelFormat, d.data.constructor.name, d.data.length]; });
rec('imageDataDataSame', () => { const d = new ImageData(2, 2); return d.data === d.data; });
rec('imageDataFrozen', () => { const d = new ImageData(2, 2); d.data[0] = 300; return d.data[0]; });
rec('path2d', () => { const p = new Path2D('M0 0 L10 10 bogus'); return c.isPointInStroke(p, 5, 5); });
rec('getContextAttributes', () => JSON.stringify(c.getContextAttributes()));
rec('ctxAttrs2', () => { const x = document.createElement('canvas').getContext('2d', { alpha: false, willReadFrequently: true, colorSpace: 'display-p3' }); return JSON.stringify(x.getContextAttributes()); });
rec('ctxAttrs3', () => { const x = document.createElement('canvas').getContext('2d', { colorType: 'float16' }); return JSON.stringify(x.getContextAttributes()); });
rec('isContextLost', () => c.isContextLost());
rec('canvasProp', () => c.canvas instanceof HTMLCanvasElement);
rec('offscreen', () => { const o = new OffscreenCanvas(10, 20); const x = o.getContext('2d'); return [o.width, o.height, x.canvas === o, String(o.getContext('bitmaprenderer')), Object.prototype.toString.call(x)]; });
rec('offscreenBad', () => new OffscreenCanvas(10, 20).getContext('bogus'));
rec('offscreenWebgl', () => String(new OffscreenCanvas(10, 20).getContext('webgl')));
rec('offscreenTransfer', () => { const o = new OffscreenCanvas(10, 20); return o.transferToImageBitmap(); });
rec('offscreenTransfer2', () => { const o = new OffscreenCanvas(10, 20); o.getContext('2d'); const b = o.transferToImageBitmap(); return [b.width, b.height]; });
rec('offscreenCtor', () => new OffscreenCanvas(-1, 5));
rec('offscreenSize', () => { const o = new OffscreenCanvas(0, 0); return [o.width, o.height]; });
rec('bitmapClose', () => { const o = new OffscreenCanvas(10, 20); o.getContext('2d'); const b = o.transferToImageBitmap(); b.close(); return [b.width, b.height]; });
rec('bitmapDrawClosed', () => { const o = new OffscreenCanvas(10, 20); o.getContext('2d'); const b = o.transferToImageBitmap(); b.close(); return c.drawImage(b, 0, 0); });
rec('bitmapCtor', () => new ImageBitmap());
rec('textMetricsCtor', () => new TextMetrics());
rec('gradientCtor', () => new CanvasGradient());
rec('ctx2dCtor', () => new CanvasRenderingContext2D());
rec('protoToString', () => [Object.prototype.toString.call(c), Object.prototype.toString.call(c.createLinearGradient(0, 0, 1, 1)), Object.prototype.toString.call(new Path2D()), Object.prototype.toString.call(c.measureText('x'))]);
rec('textMetricsKeys', () => Object.getOwnPropertyNames(TextMetrics.prototype).sort());
rec('ctxProtoNames', () => Object.getOwnPropertyNames(CanvasRenderingContext2D.prototype).sort());
rec('offProtoNames', () => Object.getOwnPropertyNames(OffscreenCanvasRenderingContext2D.prototype).sort());
rec('offscreenProto', () => Object.getOwnPropertyNames(OffscreenCanvas.prototype).sort());
rec('imageDataProto', () => Object.getOwnPropertyNames(ImageData.prototype).sort());
rec('bitmapProto', () => Object.getOwnPropertyNames(ImageBitmap.prototype).sort());
rec('path2dProto', () => Object.getOwnPropertyNames(Path2D.prototype).sort());
rec('bmrProto', () => Object.getOwnPropertyNames(ImageBitmapRenderingContext.prototype).sort());
// One JSON string: the reference stays one line (the test parses it again).
return JSON.stringify(out);

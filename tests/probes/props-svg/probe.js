// props-svg: Chrome's parse, serialize and computed values for the SVG presentation / geometry properties (WORKPLAN §7
// props-svg). One row per (property, value), tab-separated: property, value, CSS.supports(property, value),
// el.style.getPropertyValue(property) after setProperty, getComputedStyle(holder).getPropertyValue(property) of an
// element in a display:none subtree. A row whose value is invalid has "" for the last two. The result is one string.
// The C++ test (src/style/test/props_svg_test.cpp) recomputes every cell.
const el = document.getElementById('target');
const holder = document.getElementById('c');
const base = document.baseURI.replace(/[^/]*$/, '');
const S = (p, ...vs) => vs.map(v => [p, v]);
const colors = ['red', '#f00', '#ff000080', 'rgb(1, 2, 3)', 'rgba(1,2,3,.5)', 'hsl(120 100% 25%)', 'transparent', 'currentcolor', 'CurrentColor',
  'color-mix(in srgb, red, blue)', 'oklch(0.5 0.1 120)', 'color(display-p3 1 0 0)', 'light-dark(red, blue)', 'Canvas', 'bogus', '#12', '10px', 'none', 'url(#a)', 'context-fill', 'context-stroke'];
const paints = ['none', 'red', '#00f', 'rgb(1 2 3 / 50%)', 'currentcolor', 'transparent', 'url(#g)', 'url(#g) red', 'url(#g) none', 'url(#g) currentcolor', 'url("a.svg#g")', 'url(#g) url(#h)',
  'url(#g) #123', 'url(a.svg#g) blue', 'context-fill', 'context-stroke', 'CONTEXT-FILL', 'url(#g) context-fill', 'red url(#g)', 'none red', 'bogus', '10px', 'url(', 'url()', 'color-mix(in srgb, red 30%, blue)', 'color(srgb 1 0 0)',
  'inherit', 'initial', 'unset', 'revert', 'var(--x)', 'url(#g) var(--x)', '#abc', 'lab(50% 10 10)', 'light-dark(red, blue)', 'ActiveText', 'rgb(0 0 0 / 0)', 'RED', 'url(  #g  )', 'url(#g)red', 'child(#g)', 'icon-color'];
const lens = ['0', '1', '1px', '2.5px', '10%', '1em', '2ex', '1rem', '1in', '1cm', '1mm', '1pt', '1pc', '1vw', '-1px', '-5%', 'calc(1px + 2px)', 'calc(10% + 5px)', 'calc(50% * 2)', 'calc(1em + 1px)', 'calc(-1px)', '1e1px', '.5px', '+3px', 'auto', 'none', '1deg', 'bogus', '1 2', '10', '1.5', 'min(1px, 2px)', 'max(10%, 5px)', 'clamp(1px, 2em, 3px)', 'calc(1px - 100%)', 'inherit', 'initial', '0px', '0%', '100%', 'calc(10px * 2)', '1Q', '1ch', '1vh', '1vmin', 'infinity', 'calc(infinity * 1px)', 'calc(NaN * 1px)', '-0', '-0px'];
const nums = ['0', '1', '0.5', '50%', '.25', '1.5', '-1', '200%', 'calc(0.5 + 0.25)', 'calc(50% + 25%)', '0.123456789', 'auto', '1px', '1e-3', '10', '-0.5', 'calc(2)', 'none', '0%', '100%', '1e3', 'calc(-1)', 'infinity', 'calc(1 / 3)', 'NaN', '+.5', '5e-1', 'bogus', '1 2', 'inherit', 'initial'];
const cases = [].concat(
  S('fill', ...paints), S('stroke', ...paints),
  S('fill-opacity', ...nums), S('stroke-opacity', ...nums), S('stop-opacity', ...nums), S('flood-opacity', ...nums),
  S('fill-rule', 'nonzero', 'evenodd', 'NONZERO', 'EvenOdd', 'auto', 'bogus', 'inherit', 'initial', 'nonzero evenodd', ''),
  S('clip-rule', 'nonzero', 'evenodd', 'EVENODD', 'auto', 'bogus', 'inherit', 'revert'),
  S('stroke-width', ...lens), S('stroke-dashoffset', ...lens),
  S('stroke-dasharray', 'none', '1', '1px', '1 2', '1px 2px', '1, 2', '1px, 2px, 3px', '1 2 3', '10%', '1em 2em', '0', '0 0', '0 1', '1 0', '-1', '-1 2', '1 -2', '1,', ',1', '1,,2', 'auto', '1 auto', 'calc(1px + 2px)',
    'calc(10% + 1px) 2px', '1px 2%', 'bogus', '1 2 3 4 5', '5, 5', '3 4,5', 'none 1', '1 none', 'inherit', 'initial', 'unset', '1e1', '.5 .25', '2.50px', '1in 1cm', 'calc(-1px)', 'calc(1px - 5px) 3px', 'var(--x)', '0px', '0%', '4 8 4', '1deg'),
  S('stroke-linecap', 'butt', 'round', 'square', 'ROUND', 'auto', 'bogus', 'inherit', 'butt round'),
  S('stroke-linejoin', 'miter', 'round', 'bevel', 'miter-clip', 'arcs', 'SQUARE', 'auto', 'bogus', 'inherit', 'MITER-CLIP'),
  S('stroke-miterlimit', '4', '1', '0.5', '0', '-1', '10', '1.5', '1e1', 'calc(2 + 3)', '50%', '1px', 'auto', 'none', 'bogus', 'calc(0.5)', 'calc(1)', '100000', '2 3', 'inherit'),
  S('marker', 'none', 'url(#m)', 'url("a.svg#m")', 'url(#m) url(#n)', 'bogus', 'red', 'inherit', 'url(#m) none', 'URL(#m)', 'url()', 'initial'),
  S('marker-start', 'none', 'url(#m)', 'url("a.svg#m")', 'bogus', 'red', 'inherit', 'url(#m) url(#n)', 'url(  #m  )', 'url(a.svg)', 'url(http://x.test/y.svg#z)'),
  S('marker-mid', 'none', 'url(#m)', 'bogus', 'inherit'), S('marker-end', 'none', 'url(#m)', 'bogus', 'inherit'),
  S('paint-order', 'normal', 'fill', 'stroke', 'markers', 'fill stroke', 'fill stroke markers', 'fill markers stroke', 'stroke fill', 'stroke fill markers', 'stroke markers fill', 'markers fill stroke', 'markers stroke fill',
    'markers', 'markers stroke', 'stroke markers', 'fill markers', 'markers fill', 'fill fill', 'fill stroke fill', 'normal fill', 'fill normal', 'bogus', 'fill bogus', 'FILL STROKE', 'fill stroke markers stroke', 'inherit', 'stroke fill markers fill', 'fill, stroke'),
  S('vector-effect', 'none', 'non-scaling-stroke', 'non-scaling-size', 'non-rotation', 'fixed-position', 'bogus', 'inherit', 'non-scaling-stroke non-rotation', 'NON-SCALING-STROKE', 'auto'),
  S('stop-color', ...colors), S('flood-color', ...colors), S('lighting-color', ...colors),
  S('mask-type', 'luminance', 'alpha', 'auto', 'bogus', 'ALPHA', 'inherit', 'luminance alpha'),
  S('color-interpolation', 'auto', 'sRGB', 'linearRGB', 'srgb', 'linearrgb', 'bogus', 'inherit', 'LINEARRGB'),
  S('color-interpolation-filters', 'auto', 'sRGB', 'linearRGB', 'srgb', 'linearrgb', 'bogus', 'inherit', 'LINEARRGB'),
  S('shape-rendering', 'auto', 'optimizeSpeed', 'crispEdges', 'geometricPrecision', 'optimizespeed', 'crispedges', 'GEOMETRICPRECISION', 'bogus', 'inherit', 'smooth', 'optimizeQuality'),
  S('color-rendering', 'auto', 'optimizeSpeed', 'optimizeQuality', 'optimizespeed', 'bogus', 'inherit'),
  S('buffered-rendering', 'auto', 'dynamic', 'static', 'bogus', 'inherit'),
  S('text-anchor', 'start', 'middle', 'end', 'MIDDLE', 'auto', 'bogus', 'inherit', 'start end', 'left'),
  S('cx', ...lens), S('cy', ...lens), S('x', ...lens), S('y', ...lens),
  S('r', ...lens), S('rx', ...lens), S('ry', ...lens),
  S('d', 'none', 'path("M 0 0 L 10 10")', 'path("M0 0h10v10z")', "path('M0,0 L10,10')", 'path("")', 'path("bogus")', 'path("M 0 0 L")', 'path(evenodd, "M 0 0 L 10 10")', 'path(nonzero, "M 0 0")', 'path("M 10 10 m 5 5 z")',
    'path("M1e1 2E1 L-1.5.5")', 'path("m 0 0 a 5 5 0 1 1 10 0")', 'path("M 0 0 C 1 2 3 4 5 6 S 7 8 9 10 Q 1 1 2 2 T 3 3")', 'path("M 0 0 H 5 V 5 Z")', 'path("L 0 0")', 'path("M 0 0 X 1 1")', 'path("M 0,0,1,1")',
    'path(M 0 0)', 'M 0 0', 'path("M 0 0") path("M 1 1")', 'PATH("M 0 0 L 1 1")', 'path( "M 0 0" )', 'path("  M  0  0  l 1 1  ")', 'url(#p)', 'inherit', 'initial', 'bogus', 'path("M 0 0 L 10 10", evenodd)', "path(\"M0 0L1 1\n\")",
    'path("M 0 0 A 1 1 0 2 0 5 5")', 'path("M 0 0 L 1 1 Z Z")', 'path("M 0 0 L 1e400 1")', 'path("M .5.5L1 1")'),
);

const rows = [];
const supportsOf = (p, v) => { try { return CSS.supports(p, v); } catch (e) { return false; } };
for (const [p, v] of cases) {
  const ok = supportsOf(p, v);
  let ser = '', comp = '';
  el.style.cssText = '';
  el.style.setProperty(p, v);
  ser = el.style.getPropertyValue(p);
  el.style.cssText = '';
  if (ser !== '' || ok) {
    holder.style.cssText = '';
    holder.style.setProperty(p, v);
    comp = getComputedStyle(holder).getPropertyValue(p).split(base).join('http://probe.test/');
    holder.style.cssText = '';
  }
  rows.push([p, v, ok, ser, comp].join('\t'));
}
return rows.join('\n');

// props-box-display: Chrome's behaviour for the box property group. One row per (property, value, context):
//   property, value, context, pcontext, CSS.supports(property, value), el.style.getPropertyValue(property) after setProperty,
//   el.style.cssText after setProperty (the longhands a shorthand expands to), getComputedStyle(#target)
//   .getPropertyValue(property) (the element sits in a display:none subtree: computed values, CSSOM §9),
//   getComputedStyle(#rtarget).getPropertyValue(property) (resolved values: #rtarget is a rendered child of a
//   400x200px box with font-size 20px; empty for properties whose resolved value equals the computed one).
// `context` is a declaration list applied to the element before the property (writing mode, display, position...);
// `pcontext` one applied to its parent (#mid, between the display:none host and the target).
// The result is one JSON string, one row per line, cells separated by tabs.
const el = document.getElementById('target');
const mid = document.getElementById('mid');
const rel = document.getElementById('rtarget');
const cases = [];
const add = (p, vals, ctx = '', pctx = '') => { for (const v of vals) cases.push([p, v, ctx, pctx]); };
const CSSWIDE = ['initial', 'inherit', 'unset', 'revert', 'revert-layer'];

// ---- display (CSS Display 3 §2; Chrome serializes the legacy single keywords) ----
add('display', ['inline', 'block', 'list-item', 'inline-block', 'table', 'inline-table', 'table-row-group',
  'table-header-group', 'table-footer-group', 'table-row', 'table-column-group', 'table-column', 'table-cell',
  'table-caption', '-webkit-box', '-webkit-inline-box', 'flex', 'inline-flex', 'grid', 'inline-grid', 'contents',
  'flow-root', 'none', 'math', 'ruby', 'ruby-text', 'ruby-base', 'run-in', 'masonry', 'inline-masonry',
  '-webkit-flex', '-webkit-inline-flex', 'block flow', 'inline flow', 'block flow-root', 'inline flow-root',
  'block flex', 'inline flex', 'block grid', 'inline grid', 'block table', 'inline table', 'block ruby',
  'inline ruby', 'block math', 'inline math', 'flow', 'flow-root', 'block list-item', 'list-item block',
  'list-item inline', 'inline list-item', 'list-item flow', 'flow list-item', 'flow-root list-item',
  'list-item flow-root', 'block flow list-item', 'list-item block flow', 'list-item flow block',
  'inline flow list-item', 'list-item inline flow', 'inline flow-root list-item', 'list-item flex',
  'flex list-item', 'list-item grid', 'list-item table', 'list-item ruby', 'list-item math', 'list-item contents',
  'inline run-in', 'run-in flow', 'run-in flow-root', 'run-in flex', 'block contents', 'contents block',
  'inline none', 'none inline', 'none none', 'block block', 'inline inline', 'flex flex', 'flex grid',
  'flow flow', 'flow-root flow', 'table-cell block', 'table-row inline', 'block table-cell', 'ruby-text inline',
  'BLOCK', 'Inline-Flex', 'INLINE FLEX', 'block  flex', 'inline,flex', 'block;', 'flex !important', '',
  'auto', 'normal', 'block list-item list-item', 'list-item list-item', 'inline-grid flow', 'block inline',
  'inline block', 'block math flow', 'ruby flow', 'flow ruby', 'ruby block', 'ruby inline', 'math flow',
  'math inline', 'math block', 'flow-root inline', 'flow-root block', 'table block', 'table inline',
  'grid inline', 'flex inline', 'flex block', 'grid block', ...CSSWIDE, 'var(--x)', 'inherit inherit']);
for (const ctx of ['position: absolute', 'position: fixed', 'float: left', 'float: right', 'float: inline-start',
    'position: absolute; float: left', 'position: relative', 'position: sticky', 'writing-mode: vertical-rl']) {
  add('display', ['inline', 'inline-block', 'inline-flex', 'inline-grid', 'inline-table', 'table-cell', 'table-row',
    'table-caption', 'list-item', 'contents', 'none', 'block', 'flex', 'ruby', 'ruby-text', '-webkit-inline-box'], ctx);
}

// ---- position, float, clear, box-sizing ----
add('position', ['static', 'relative', 'absolute', 'fixed', 'sticky', '-webkit-sticky', 'center', 'STATIC', 'inherit',
  'static relative', 'fixed !important', ...CSSWIDE, '']);
add('float', ['none', 'left', 'right', 'inline-start', 'inline-end', 'both', 'start', 'end', 'top', 'footnote',
  'LEFT', ...CSSWIDE, 'left right', '']);
for (const ctx of ['direction: rtl', 'writing-mode: vertical-rl', 'writing-mode: vertical-lr; direction: rtl',
    'writing-mode: sideways-lr', 'writing-mode: horizontal-tb; direction: ltr']) add('float', ['inline-start', 'inline-end', 'left'], ctx);
add('clear', ['none', 'left', 'right', 'both', 'inline-start', 'inline-end', 'all', 'start', 'end', 'top', 'BOTH',
  'left right', ...CSSWIDE, '']);
for (const ctx of ['direction: rtl', 'writing-mode: vertical-rl']) add('clear', ['inline-start', 'inline-end'], ctx);
add('box-sizing', ['content-box', 'border-box', 'padding-box', 'BORDER-BOX', 'border-box content-box',
  ...CSSWIDE, '']);
add('-webkit-box-sizing', ['border-box']);

// ---- sizing ----
const SIZE_VALUES = ['auto', '0', '0px', '10px', '-10px', '10', '10%', '-5%', '1.5em', '2rem', '10vw', '10vh', '10vmin',
  '5dvh', '3svw', '4lvh', '2ch', '3ex', '1in', '1cm', '1mm', '1q', '1pt', '1pc', '10Px', '10PX', 'calc(10px + 5%)',
  'calc(100% - 20px)', 'calc(10px + 5px)', 'calc(-10px)', 'calc(2 * 5em)', 'min(10px, 20%)', 'max(1em, 5%)',
  'clamp(1px, 10%, 5em)', 'min-content', 'max-content', 'fit-content', 'fit-content(20px)', 'fit-content(30%)',
  'fit-content(calc(10px + 1em))', 'fit-content()', 'fit-content(auto)', 'stretch', '-webkit-fill-available',
  '-moz-available', '-webkit-min-content', '-webkit-max-content', '-webkit-fit-content', 'none', 'normal',
  'calc-size(auto, size)', 'calc-size(min-content, size + 10px)', 'calc-size(fit-content, size * 2)',
  'calc-size(max-content, 10px)', 'calc-size(10px, size)', 'calc-size(50%, size + 1px)', 'calc-size(any, 10px)',
  'anchor-size(width)', 'anchor-size(--a height)', 'anchor-size(self-inline 10px)', 'calc(anchor-size(width) + 5px)',
  'contain-inline-size', 'content', 'red', '10px 20px', '1e2px', '.5px', '+5px', '1.0px', '0.0px', '-0px', '-0',
  '100000000px', '1e10px', 'calc(1e10px)', 'calc(-1px)', 'calc(0px)', 'calc(50%)', 'calc(infinity * 1px)',
  'calc(NaN * 1px)', 'calc(1px / 0)', '50.5%', '33.333333%', '1.123456789px', '0.0001px', '10px !important',
  ...CSSWIDE, 'var(--x)', 'attr(data-w px)', 'env(safe-area-inset-top)', '', ' 10px ', '10 px', '10px;'];
for (const p of ['width', 'height', 'min-width', 'min-height', 'max-width', 'max-height', 'inline-size', 'block-size',
    'min-inline-size', 'min-block-size', 'max-inline-size', 'max-block-size']) add(p, SIZE_VALUES);
for (const ctx of ['writing-mode: vertical-rl', 'writing-mode: vertical-lr', 'writing-mode: sideways-rl',
    'writing-mode: sideways-lr']) {
  for (const p of ['inline-size', 'block-size', 'min-inline-size', 'min-block-size', 'max-inline-size', 'max-block-size'])
    add(p, ['10px', '20%', 'auto', 'none', 'fit-content(10px)', 'min-content'], ctx);
}
for (const p of ['min-width', 'min-height', 'min-inline-size', 'min-block-size'])
  add(p, ['auto'], 'display: flex'), add(p, ['auto'], 'display: grid'), add(p, ['auto'], 'display: inline-flex');
// Computed `auto` min sizes of flex/grid items depend on the parent; the host's display:none keeps them `auto`.

// ---- margin / padding / inset ----
const LEN_VALUES = ['0', '0px', '10px', '-10px', '10%', '-10%', '1.5em', '2rem', '10vw', 'calc(10px + 5%)',
  'calc(100% - 20px)', 'calc(5px * 2)', 'min(10px, 5%)', 'auto', 'min-content', 'fit-content', 'stretch', 'none',
  'anchor(left)', 'anchor(--a top, 5px)', 'anchor-size(width)', 'calc(anchor(left) + 5px)', '10', 'red', '10px 20px',
  '-0px', '+3px', '.5em', '1e1px', ...CSSWIDE, 'var(--y)', ''];
for (const p of ['margin-top', 'margin-right', 'margin-bottom', 'margin-left', 'margin-block-start', 'margin-block-end',
    'margin-inline-start', 'margin-inline-end', 'top', 'right', 'bottom', 'left', 'inset-block-start',
    'inset-block-end', 'inset-inline-start', 'inset-inline-end']) add(p, LEN_VALUES);
for (const p of ['padding-top', 'padding-right', 'padding-bottom', 'padding-left', 'padding-block-start',
    'padding-block-end', 'padding-inline-start', 'padding-inline-end'])
  add(p, ['0', '0px', '10px', '-10px', '10%', '1.5em', 'calc(10px + 5%)', 'calc(-5px)', 'min(10px, 5%)', 'auto',
    'min-content', 'none', '10', 'red', '-0px', ...CSSWIDE, 'var(--y)', 'anchor(left)']);
const BOX_SHORT = ['0', '10px', '10px 20px', '10px 20px 30px', '10px 20px 30px 40px', '10px 20px 30px 40px 50px',
  'auto', 'auto auto', 'auto 10px', '10px auto 5px', '10px auto 5px auto', '1px 1px', '1px 1px 1px', '1px 1px 1px 1px',
  '1px 2px 1px 2px', '1px 2px 1px', '1px 2px 3px 2px', '1px 2px 3px 4px', '10%', '10% 20%', 'calc(1px + 2%) 3px',
  'inherit', 'initial', 'unset', 'revert', '10px inherit', '10px, 20px', 'red', '', '10px 20px 30px 40px !important',
  'var(--z)', '1px var(--z)', '0 0 0 0', '0px 0', '-1px -1px', 'anchor(left) 1px', 'none', 'min-content'];
for (const p of ['margin', 'padding', 'inset', 'margin-block', 'margin-inline', 'padding-block', 'padding-inline',
    'inset-block', 'inset-inline', 'scroll-margin', 'scroll-padding']) add(p, BOX_SHORT);
for (const ctx of ['direction: rtl', 'writing-mode: vertical-rl', 'writing-mode: vertical-lr',
    'writing-mode: vertical-rl; direction: rtl', 'writing-mode: sideways-lr', 'writing-mode: sideways-rl; direction: rtl']) {
  for (const p of ['margin-block-start', 'margin-block-end', 'margin-inline-start', 'margin-inline-end',
      'padding-block-start', 'padding-inline-end', 'inset-block-start', 'inset-inline-start', 'inset-inline-end',
      'inset-block-end', 'border-block-start-width', 'border-inline-end-style', 'border-inline-start-color'])
    add(p, p.includes('style') ? ['solid'] : p.includes('color') ? ['red'] : ['7px'], ctx);
  for (const [p, v] of [['margin-block', '1px 2px'], ['margin-inline', '1px 2px'], ['padding-block', '1px 2px'],
      ['padding-inline', '1px 2px'], ['inset-block', '1px 2px'], ['inset-inline', '1px 2px'], ['inset', '1px 2px 3px 4px'],
      ['border-block-width', '1px 2px'], ['border-inline-style', 'solid dashed'], ['border-inline-color', 'red blue'],
      ['border-block', '2px dotted green'], ['border-inline-start', '3px solid blue']])
    add(p, [v], ctx);
}
add('margin-trim', ['none', 'block', 'inline', 'block-start', 'block-end', 'inline-start', 'inline-end',
  'block inline', 'block-start inline-end', 'inline block', 'block-start block-end', 'block-start block', 'block block',
  'block-end block-start', 'block-start inline-start block-end inline-end', 'inline-end inline-start',
  'none block', 'all', 'top', 'auto', 'BLOCK', 'block-start inline-start inline-end', ...CSSWIDE, '']);

// ---- borders ----
const BW = ['thin', 'medium', 'thick', '0', '0px', '1px', '2px', '3px', '10px', '-1px', '0.5px', '0.4px', '1.5px',
  '2.5px', '2.9px', '0.001px', '1em', '2rem', '1vw', '5%', 'calc(1px + 2px)', 'calc(3px * 2)', 'calc(1px + 1%)',
  'min(2px, 5px)', 'auto', 'none', 'red', 'THICK', '1e1px', '100000px', '1.2345px', ...CSSWIDE, 'var(--w)', ''];
const BS = ['none', 'hidden', 'dotted', 'dashed', 'solid', 'double', 'groove', 'ridge', 'inset', 'outset', 'auto',
  'thin', 'red', 'SOLID', 'solid dashed', ...CSSWIDE, ''];
const BC = ['red', 'currentcolor', 'currentColor', '#f00', '#ff000080', 'rgb(1 2 3 / 50%)', 'transparent', 'hsl(120 50% 50%)',
  'color-mix(in srgb, red, blue)', 'color-mix(in srgb, currentcolor, blue)', 'lab(50 10 10)', 'oklch(0.5 0.1 100)',
  'light-dark(red, blue)', 'canvastext', 'Canvas', 'ButtonText', 'solid', '10px', '-internal-quirk-inherit',
  ...CSSWIDE, 'var(--c)', ''];
for (const side of ['top', 'right', 'bottom', 'left', 'block-start', 'block-end', 'inline-start', 'inline-end']) {
  add('border-' + side + '-width', BW);
  add('border-' + side + '-style', BS);
  add('border-' + side + '-color', BC);
}
const BSHORT_W = ['thin', '1px', '1px 2px', '1px 2px 3px', '1px 2px 3px 4px', '1px 2px 3px 4px 5px', 'thin medium thick',
  'inherit', 'red', '', '1px 1px', '1px 1px 1px 1px', '1px 2px 1px 2px', '0', 'medium', '3px', 'var(--w)'];
const BSHORT_S = ['solid', 'solid dashed', 'solid dashed dotted', 'none hidden dotted dashed', 'none none', 'solid solid',
  'solid solid solid solid', 'solid dashed solid', 'solid dashed solid dashed', 'inherit', 'red', '', 'auto'];
const BSHORT_C = ['red', 'red blue', 'red blue green', 'red blue green black', 'red red', 'red red red red', 'red blue red',
  'red blue red blue', 'currentcolor', 'currentcolor red', 'inherit', '10px', '', 'transparent #fff'];
for (const p of ['border-width', 'border-block-width', 'border-inline-width']) add(p, BSHORT_W);
for (const p of ['border-style', 'border-block-style', 'border-inline-style']) add(p, BSHORT_S);
for (const p of ['border-color', 'border-block-color', 'border-inline-color']) add(p, BSHORT_C);
const BORDER = ['none', '1px', 'solid', 'red', '1px solid', '1px solid red', 'solid 1px red', 'red solid 1px',
  'red 1px solid', 'solid red 1px', 'thin dotted', 'medium none transparent', '2px dashed currentcolor', '0 none',
  '0', 'inherit', 'initial', 'unset', '1px 2px', '1px solid red blue', 'solid solid', '1px 1px solid', 'red red',
  '1px solid red !important', 'var(--b)', '1px var(--b)', '1px solid var(--c)', '', 'hidden', 'groove 3px',
  'calc(1px + 1px) solid', '5px double rgb(1 2 3)', 'auto', 'thick inset #00f', 'none red', 'none 5px', 'image'];
for (const p of ['border', 'border-top', 'border-right', 'border-bottom', 'border-left', 'border-block', 'border-inline',
    'border-block-start', 'border-block-end', 'border-inline-start', 'border-inline-end']) add(p, BORDER);

// ---- overflow ----
const OV = ['visible', 'hidden', 'clip', 'scroll', 'auto', 'overlay', '-webkit-paged-x', '-webkit-paged-y',
  'visible hidden', 'hidden scroll', 'auto clip', 'clip visible', 'scroll scroll', 'hidden hidden hidden', 'none',
  'HIDDEN', ...CSSWIDE, ''];
for (const p of ['overflow', 'overflow-x', 'overflow-y', 'overflow-inline', 'overflow-block']) add(p, OV);
for (const p of ['overflow-x', 'overflow-y', 'overflow-inline', 'overflow-block', 'overflow'])
  for (const ctx of ['writing-mode: vertical-rl', 'writing-mode: vertical-lr; direction: rtl'])
    add(p, ['hidden', 'scroll', 'clip'], ctx);
for (const ctx of ['overflow-x: hidden', 'overflow-y: hidden', 'overflow-x: clip', 'overflow-y: clip',
    'overflow-x: auto', 'overflow-y: scroll', 'overflow-x: scroll; overflow-y: clip', 'overflow-x: clip; overflow-y: auto'])
  add('overflow-x', ['visible', 'clip'], ctx), add('overflow-y', ['visible', 'clip'], ctx), add('overflow', ['visible', 'clip'], ctx);
add('overflow-clip-margin', ['0px', '10px', '-10px', '1em', 'border-box', 'content-box', 'padding-box', 'margin-box',
  'padding-box 10px', '10px padding-box', 'content-box 5px', 'visual-box 5px', 'visual-box', '10px 20px',
  'border-box border-box', 'calc(1px + 2px)', '10%', 'none', 'auto', 'content-box calc(5px + 1em)', ...CSSWIDE, '']);
for (const side of ['top', 'right', 'bottom', 'left', 'inline-start', 'inline-end', 'block-start', 'block-end']) {
  add('overflow-clip-margin-' + side, ['10px', 'border-box', 'padding-box 5px', '-1px', '1em']);
}
add('overflow-anchor', ['auto', 'none', 'visible', 'AUTO', ...CSSWIDE, '']);
for (const ctx of ['overflow: hidden', 'overflow: clip', 'overflow: auto', 'overflow: visible hidden'])
  add('overflow-clip-margin', ['10px', 'padding-box 5px'], ctx);

// ---- visibility, z-index, writing modes, direction ----
add('visibility', ['visible', 'hidden', 'collapse', 'VISIBLE', 'none', ...CSSWIDE, '']);
add('z-index', ['auto', '0', '1', '-1', '+3', '2147483647', '2147483648', '-2147483648', '-2147483649', '99999999999',
  '1.5', '1.0', '1e1', '1e0', 'calc(1)', 'calc(1.5)', 'calc(2 * 3)', 'calc(1 + 1.4)', 'calc(1px)', '10px', '10%', 'red',
  '-0', '+0', '1 2', 'AUTO', ...CSSWIDE, 'var(--z)', '']);
for (const ctx of ['position: relative', 'position: absolute', 'display: flex', 'position: static']) add('z-index', ['3', 'auto', '-1'], ctx);
add('writing-mode', ['horizontal-tb', 'vertical-rl', 'vertical-lr', 'sideways-rl', 'sideways-lr', 'lr', 'lr-tb',
  'rl', 'rl-tb', 'tb', 'tb-rl', 'tb-lr', 'bt-rl', 'bt-lr', 'lr-bt', 'rl-bt', 'HORIZONTAL-TB', ...CSSWIDE, '']);
add('-webkit-writing-mode', ['vertical-rl', 'horizontal-tb', 'lr-tb', 'tb-rl']);
add('direction', ['ltr', 'rtl', 'LTR', 'auto', ...CSSWIDE, '']);
add('unicode-bidi', ['normal', 'embed', 'isolate', 'bidi-override', 'isolate-override', 'plaintext', '-webkit-isolate',
  '-webkit-isolate-override', '-webkit-plaintext', 'isolate bidi-override', 'bidi-override isolate', 'embed isolate',
  'plaintext bidi-override', 'PLAINTEXT', ...CSSWIDE, '']);
add('text-orientation', ['mixed', 'upright', 'sideways', 'sideways-right', 'use-glyph-orientation', 'MIXED',
  ...CSSWIDE, '']);
add('-webkit-text-orientation', ['upright']);
add('text-orientation', ['upright', 'mixed'], 'writing-mode: vertical-rl');
add('text-combine-upright', ['none']);

// ---- zoom ----
add('zoom', ['1', '2', '0.5', '0', '-1', '1.5', '200%', '50%', '0%', '-50%', 'normal', 'reset', 'calc(1 + 1)',
  'calc(50% * 2)', '1e1', '1e-1', '3.14159', '10px', 'red', 'auto', 'RESET', '1 2', ...CSSWIDE, 'var(--zz)', '']);
for (const z of ['2', '0.5', '150%'])
  for (const [p, v] of [['width', '10px'], ['height', '1em'], ['margin-left', '5px'], ['padding-top', '3px'],
      ['border-top-width', '2px'], ['border-top-width', 'thick'], ['top', '4px'], ['min-width', '7px'],
      ['max-height', 'calc(10px + 5%)'], ['width', 'calc(10px + 2em)'], ['font-size', '10px'], ['letter-spacing', '1px'],
      ['outline-width', '3px'], ['border-top-width', '0.4px'], ['border-top-width', '1px'], ['inset', '2px'],
      ['margin-block-start', '4px'], ['line-height', '20px'], ['width', '10vw'], ['width', '3rem'], ['width', '4ch']])
    add(p, [v], 'zoom: ' + z + '; border-top-style: solid; border-left-style: solid; outline-style: solid');

// ---- contain, content-visibility, contain-intrinsic-* ----
add('contain', ['none', 'strict', 'content', 'size', 'layout', 'style', 'paint', 'inline-size', 'size layout',
  'layout size', 'layout paint', 'layout style paint', 'size layout style paint', 'size layout paint style',
  'paint layout', 'inline-size layout', 'layout inline-size', 'size inline-size', 'strict layout', 'content paint',
  'layout layout', 'none layout', 'strict content', 'STRICT', 'style layout paint size', 'layout style', 'style paint',
  'size style', 'inline-size style paint layout', 'auto', 'normal', ...CSSWIDE, '']);
add('content-visibility', ['visible', 'auto', 'hidden', 'AUTO', 'visible auto', 'none', ...CSSWIDE, '']);
const CI = ['none', 'auto', '10px', 'auto 10px', '10px auto', 'auto none', 'none auto', 'auto auto', '0', '0px', '-1px',
  '1em', '10%', 'calc(10px + 1em)', 'calc(10px + 5%)', 'auto calc(5px)', 'auto 1em', '10', 'red', '10px 20px', 'AUTO 5px',
  'auto  5px', ...CSSWIDE, 'var(--q)', ''];
for (const p of ['contain-intrinsic-width', 'contain-intrinsic-height', 'contain-intrinsic-inline-size',
    'contain-intrinsic-block-size']) add(p, CI);
add('contain-intrinsic-size', ['none', 'auto', '10px', '10px 20px', 'auto 10px', 'auto 10px auto 20px', '10px auto 20px',
  'auto 10px 20px', 'auto none', 'none none', 'none 10px', '10px none', 'auto 10px auto', 'auto none auto 10px', '1em 2em',
  '10px, 20px', 'red', '-1px', '10%', '0', 'auto auto', 'auto 10px 20px 30px', ...CSSWIDE, '']);
for (const p of ['contain-intrinsic-inline-size', 'contain-intrinsic-block-size', 'contain-intrinsic-width'])
  add(p, ['auto 10px', '5px', 'none'], 'writing-mode: vertical-rl');
add('contain-intrinsic-size', ['10px 20px', 'auto 10px auto 20px'], 'writing-mode: vertical-rl');
for (const ctx of ['content-visibility: auto', 'content-visibility: hidden', 'content-visibility: visible'])
  for (const p of ['contain-intrinsic-width', 'contain-intrinsic-height', 'contain-intrinsic-size'])
    add(p, ['10px', 'none', 'auto 10px'], ctx);
for (const ctx of ['content-visibility: auto', 'content-visibility: hidden']) {
  add('contain', ['none', 'layout', 'size'], ctx);
  add('content-visibility', ['auto', 'hidden'], ctx);
}
add('contain', ['none', 'layout', 'size', 'paint', 'style'], 'container-type: size');
add('container-type', ['normal', 'size', 'inline-size', 'scroll-state', 'size scroll-state'], '');

// ---- aspect-ratio and friends ----
add('aspect-ratio', ['auto', '1', '1 / 1', '16/9', '16 / 9', '16 /9', '16/ 9', '1.5', '0', '0 / 1', '1 / 0', '0 / 0',
  'auto 1', 'auto 16 / 9', '16 / 9 auto', '1 / 2 / 3', '-1', '-1 / 2', '1 / -2', '2 / 1', '1.5 / 2.5', '1e1 / 2',
  '4 / 3', 'calc(1 + 1) / 2', 'calc(16 / 9)', 'calc(16) / calc(9)', '100000 / 1', '1 / 100000', '1', '16px / 9px',
  'infinity', 'calc(infinity)', 'calc(infinity) / 1', '1 / calc(infinity)', '1 auto', 'auto auto', 'AUTO', '1 /', '/ 2',
  '16 / 9 16 / 9', '0.5 / 0.25', '3 / 2.0', ...CSSWIDE, 'var(--ar)', '']);
add('box-decoration-break', ['slice', 'clone', 'SLICE', 'slice clone', ...CSSWIDE, '']);
add('-webkit-box-decoration-break', ['clone', 'slice']);
add('field-sizing', ['fixed', 'content', 'FIXED', 'fixed content', ...CSSWIDE, '']);
add('interpolate-size', ['numeric-only', 'allow-keywords', 'NUMERIC-ONLY', 'numeric-only allow-keywords', ...CSSWIDE, '']);
add('reading-flow', ['normal', 'flex-visual', 'flex-flow', 'grid-rows', 'grid-columns', 'grid-order', 'source-order',
  'FLEX-VISUAL', 'visual', ...CSSWIDE, '']);
add('reading-order', ['0', '1', '-1', '10', '1.5', '+3', 'calc(1)', 'calc(1.5)', 'auto', 'none', '2147483648',
  '-2147483649', '1 2', ...CSSWIDE, '']);

// ---- computed-value interactions of the box group ----
for (const [p, v, ctx] of [
  ['float', 'left', 'display: inline'], ['float', 'left', 'display: inline-block'], ['float', 'left', 'display: inline-flex'],
  ['float', 'left', 'display: table-cell'], ['float', 'left', 'display: list-item'], ['float', 'left', 'display: contents'],
  ['float', 'left', 'display: none'], ['float', 'left', 'display: ruby'], ['float', 'left', 'display: flex'],
  ['position', 'absolute', 'display: inline'], ['position', 'absolute', 'display: table-row'],
  ['position', 'fixed', 'display: inline-grid'], ['position', 'absolute', 'display: contents'],
  ['position', 'absolute', 'float: left'], ['position', 'fixed', 'float: right'], ['position', 'relative', 'float: left'],
  ['position', 'absolute', 'float: left; display: inline'],
  ['overflow', 'hidden', 'display: inline'], ['overflow', 'visible', 'overflow-x: hidden'],
  ['visibility', 'collapse', ''], ['width', '50%', 'display: table'], ['display', 'block', 'overflow-x: visible; overflow-y: hidden'],
  ['display', 'inline', 'overflow: hidden'], ['display', 'inline', 'contain: layout'], ['display', 'inline', 'contain: paint'],
  ['display', 'inline', 'contain: size'], ['display', 'inline', 'contain: strict'],
  ['display', 'table-cell', 'contain: layout'], ['display', 'ruby', 'contain: layout'], ['display', 'inline', 'content-visibility: auto'],
  ['display', 'inline', 'content-visibility: hidden'], ['display', 'inline', 'container-type: size'],
  ['display', 'inline', 'container-type: inline-size'], ['display', 'inline-block', 'content-visibility: auto'],
  ['contain', 'none', 'content-visibility: auto'], ['contain', 'strict', 'content-visibility: hidden'],
  ['writing-mode', 'vertical-rl', 'display: ruby'], ['writing-mode', 'sideways-rl', ''],
  ['text-orientation', 'upright', 'writing-mode: sideways-rl'],
  ['writing-mode', 'sideways-lr', 'text-orientation: upright'],
  ['unicode-bidi', 'plaintext', 'display: inline'], ['direction', 'rtl', 'unicode-bidi: bidi-override'],
  ['display', 'block', 'position: absolute'], ['display', 'inline-table', 'position: absolute'],
  ['display', 'contents', 'position: absolute'], ['display', 'none', 'position: absolute'],
  ['display', 'inline', 'zoom: 2'], ['width', '1px', 'zoom: 2'], ['aspect-ratio', '2', 'zoom: 2'],
]) add(p, [v], ctx);

// ---- rendered context: resolved values (CSSOM §9 "resolved value"; empty for non-layout properties) ----
const resolvedCases = [];
const addR = (ctx, ...props) => { for (const p of props) resolvedCases.push([p, ctx, '']); };
const addRP = (pctx, ctx, ...props) => { for (const p of props) resolvedCases.push([p, ctx, pctx]); };
const RP = ['width', 'height', 'margin-top', 'margin-right', 'margin-bottom', 'margin-left', 'padding-top', 'padding-right',
  'padding-bottom', 'padding-left', 'top', 'right', 'bottom', 'left', 'min-width', 'max-width', 'min-height', 'max-height',
  'inline-size', 'block-size', 'margin-inline-start', 'padding-block-end', 'inset-inline-start', 'border-top-width',
  'display', 'position', 'float', 'overflow-x', 'z-index', 'zoom', 'aspect-ratio', 'contain', 'visibility',
  'margin-block-end', 'margin-inline-end', 'inset-block-start', 'inset-inline-end', 'inset-block-end'];
for (const ctx of ['', 'width: 50%; height: 25%; margin: 5%; padding: 2%', 'width: 10em; height: auto; margin: 1em auto',
    'position: relative; top: 10%; left: auto; right: 5px; bottom: 3em',
    'position: absolute; top: 10px; left: 20px; width: auto; height: auto',
    'position: absolute; top: 10px; bottom: 20px; left: 10%; right: 5%; width: auto; height: auto',
    'position: absolute; top: auto; left: auto; width: 30%; height: 40%',
    'position: fixed; top: 0; width: 20%',
    'position: sticky; top: 5px; left: 7px', 'width: calc(50% - 10px); height: calc(10px + 1em)',
    'width: 100px; height: 50px; margin: auto', 'display: inline; width: 100px; margin: 10px',
    'display: inline-block; margin: 10%; padding: 10%', 'display: none; width: 30%', 'display: contents; width: 10px',
    'visibility: hidden; width: 5px', 'box-sizing: border-box; width: 100px; padding: 10px; border: 5px solid',
    'width: min-content; height: max-content', 'width: fit-content', 'width: stretch', 'aspect-ratio: 2; width: 100px',
    'aspect-ratio: 2; height: 40px; width: auto', 'zoom: 2; width: 50px; margin: 3px', 'zoom: 0.5; width: 100px; padding: 8px',
    'writing-mode: vertical-rl; width: 30%; height: 40%; margin: 1% 2% 3% 4%', 'direction: rtl; margin: 1px 2px 3px 4px',
    'writing-mode: vertical-rl; direction: rtl; inline-size: 25%; padding-inline-start: 10%',
    'min-width: 300px; max-width: 200px', 'max-height: 20%; min-height: 10%', 'display: flex; width: 50%',
    'display: grid; height: 10em', 'display: table; width: 60%', 'float: left; width: 25%', 'overflow: hidden; width: 70%',
    'border-top-width: 0.5px; border-top-style: solid', 'border-left: thick solid; border-top: 2.5px solid',
    'content-visibility: hidden; contain-intrinsic-size: 50px 60px', 'contain: size; contain-intrinsic-size: 30px 20px',
    'contain: size; width: 10px', 'z-index: 4; position: relative', 'z-index: 4', 'width: 10px; margin-left: -5px; margin-right: -5%'])
  addR(ctx, ...RP);

// ---- parent interactions: flex/grid items, inheritance, nested zoom ----
for (const parent of ['display: flex', 'display: inline-flex', 'display: grid', 'display: inline-grid', 'display: -webkit-box',
    'display: -webkit-inline-box', 'display: block', 'display: contents', 'display: table', 'display: ruby', 'display: none'])
  for (const p of ['min-width', 'min-height', 'min-inline-size', 'min-block-size'])
    add(p, ['auto', '10px', '0'], '', parent), add(p, ['auto'], 'overflow: hidden', parent), add(p, ['auto'], 'overflow: clip', parent),
    add(p, ['auto'], 'display: none', parent), add(p, ['auto'], 'position: absolute', parent), add(p, ['auto'], 'writing-mode: vertical-rl', parent);
for (const parent of ['display: flex', 'display: grid', 'display: -webkit-box', 'display: inline-flex', 'display: block'])
  for (const v of ['inline', 'inline-block', 'table-cell', 'list-item', 'ruby', 'ruby-text', 'inline-flex', 'inline-grid',
      'inline-table', 'table-row', 'contents', 'none', 'math', '-webkit-inline-box', 'flow-root', 'block ruby'])
    add('display', [v], '', parent);
for (const parent of ['display: flex', 'display: grid'])
  for (const [p, v] of [['float', 'left'], ['position', 'absolute'], ['position', 'relative'], ['overflow', 'hidden'], ['z-index', '3'],
      ['margin-left', 'auto'], ['width', 'auto']])
    add(p, [v], 'display: inline', parent);
for (const [pp, pv] of [['visibility', 'hidden'], ['visibility', 'collapse'], ['direction', 'rtl'], ['writing-mode', 'vertical-rl'],
    ['writing-mode', 'sideways-lr'], ['text-orientation', 'upright'], ['unicode-bidi', 'isolate'], ['box-sizing', 'border-box'],
    ['display', 'flex'], ['position', 'absolute'], ['float', 'left'], ['overflow', 'hidden'], ['z-index', '5'], ['width', '30px'],
    ['margin-left', '9px'], ['zoom', '2'], ['contain', 'strict'], ['content-visibility', 'hidden'], ['aspect-ratio', '2'],
    ['overflow-anchor', 'none'], ['box-decoration-break', 'clone'], ['field-sizing', 'content'], ['interpolate-size', 'allow-keywords'],
    ['reading-flow', 'flex-visual'], ['margin-trim', 'block'], ['border-top-style', 'solid'], ['clear', 'both']])
  for (const p of [pp, 'visibility', 'direction', 'writing-mode', 'text-orientation', 'unicode-bidi', 'box-sizing', 'display',
      'position', 'float', 'overflow-x', 'z-index', 'width', 'margin-left', 'zoom', 'contain', 'content-visibility', 'aspect-ratio',
      'overflow-anchor', 'box-decoration-break', 'field-sizing', 'interpolate-size', 'reading-flow', 'margin-trim', 'border-top-style', 'clear'])
    if (p === pp || ['visibility', 'direction', 'writing-mode', 'text-orientation', 'zoom'].includes(pp) || p === 'display')
      add(p, ['inherit', 'unset', ''], '', pp + ': ' + pv);
for (const [pz, z, p, v] of [['2', '3', 'zoom', ''], ['2', '3', 'width', '10px'], ['2', '1', 'width', '10px'], ['2', 'normal', 'zoom', ''],
    ['0.5', '4', 'zoom', ''], ['150%', '2', 'zoom', ''], ['2', '50%', 'zoom', ''], ['2', '0', 'zoom', '']])
  add(p, v ? [v] : ['inherit', 'initial', 'unset', ''], 'zoom: ' + z, 'zoom: ' + pz);
add('zoom', ['inherit', 'unset', 'initial'], 'zoom: 3', 'zoom: 2');

for (const pctx of ['display: flex', 'display: inline-flex', 'display: grid', 'display: inline-grid', 'display: -webkit-box',
    'display: block', 'display: contents', 'display: table', 'display: flex; flex-direction: column'])
  for (const ctx of ['', 'overflow: hidden', 'overflow: clip', 'position: absolute', 'display: none', 'writing-mode: vertical-rl',
      'display: inline', 'float: left', 'min-width: 10px', 'height: 30px'])
    addRP(pctx, ctx, 'min-width', 'min-height', 'min-inline-size', 'min-block-size', 'display', 'width', 'height', 'position', 'float');

const rows = [];
const clean = (s) => String(s).replace(/[\t\n]/g, ' ');
for (const [p, v, ctx, pctx] of cases) {
  mid.style.cssText = pctx || '';
  el.style.cssText = ctx;
  el.style.setProperty(p, v);
  const style = el.style.getPropertyValue(p);
  const text = el.style.cssText.slice(ctx ? ctx.length : 0);
  const cs = getComputedStyle(el);
  rows.push([p, v, ctx, pctx || '', String(CSS.supports(p, v)), style, clean(el.style.cssText), cs.getPropertyValue(p)].map(clean).join('\t'));
}
el.style.cssText = '';
mid.style.cssText = '';
// Resolved rows: kind "R": property, context, resolved value in the rendered box.
const rmid = document.getElementById('rhost');
const rhostBase = 'position: absolute; left: 0; top: 0; width: 400px; height: 200px; font-size: 20px';
for (const [p, ctx, pctx] of resolvedCases) {
  rmid.style.cssText = pctx ? rhostBase + '; ' + pctx : '';
  rel.style.cssText = ctx;
  rows.push(['@resolved', p, ctx, pctx, '', '', '', getComputedStyle(rel).getPropertyValue(p)].map(clean).join('\t'));
}
rel.style.cssText = '';
rmid.style.cssText = '';
return rows.join('\n');

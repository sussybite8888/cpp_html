// props-backgrounds-borders: Chrome's acceptance (CSS.supports), specified-value serialization
// (el.style.getPropertyValue after setProperty) and computed value (getComputedStyle(el).getPropertyValue) of
// every property this package owns (WORKPLAN §1.2, §6): background*, border* (physical, logical, radius,
// image), box-shadow, outline*, object-*, image-rendering/-orientation, corner-*-shape, border-shape and
// -webkit-mask-box-image*. One row per case, tab-separated:
//   property, value, prelude (cssText set on the element first), supports, specified, computed
// returned as one string (one row per line) so the reference stays reviewable. URLs are absolute so the result
// does not depend on the page's location. The C++ test (src/style/test/props_backgrounds_test.cpp) builds the
// same element and compares the three columns.
const el = document.getElementById('t');
const U = 'http://x.test/';
const cases = [];
const add = (p, values, pre = '') => { for (const v of values) cases.push([p, v, pre]); };
const wide = ['inherit', 'initial', 'unset', 'revert'];
const color = ['red', '#f00', '#ff000080', 'rgba(1, 2, 3, 0.5)', 'currentcolor', 'transparent', 'hsl(120 100% 50% / .5)',
  'color-mix(in srgb, red, blue)', 'color-mix(in srgb, currentcolor, blue)', 'lab(50% 20 30)', 'oklch(60% 0.2 120)',
  'color(display-p3 1 0 0)', 'light-dark(red, blue)', 'Canvas', 'red blue', '#12', 'rgb(1 2)', 'none', '10px'];

// --- background longhands ---
add('background-color', [...color, ...wide]);
add('background-color', ['currentcolor', 'color-mix(in srgb, currentcolor 50%, blue)'], 'color: rgb(10, 20, 30)');
const images = ['none', `url(${U}a.png)`, `url('${U}a b.png')`, `url("${U}a.png")`, `url(${U}a.png), none`, `none, url(${U}b.png)`,
  `url(${U}a.png), url(${U}b.png), url(${U}c.png)`,
  'linear-gradient(red, blue)', 'linear-gradient(to right, red 10%, blue 90%)', 'linear-gradient(45deg, red, 20%, blue)',
  'linear-gradient(to top left, red, blue)', 'linear-gradient(0.5turn, red, blue)', 'linear-gradient(1rad, red, blue)',
  'linear-gradient(red 10px 20px, blue)', 'linear-gradient(red, 50%, blue)', 'linear-gradient(red 50%, blue 40%)',
  'linear-gradient(currentcolor, rgb(0 0 0 / .5))', 'linear-gradient(in oklch, red, blue)', 'linear-gradient(in hsl longer hue, red, blue)',
  'linear-gradient(to right in srgb-linear, red, blue)', 'linear-gradient(red)', 'linear-gradient()', 'linear-gradient(to, red, blue)',
  'linear-gradient(red, blue,)', 'linear-gradient(red calc(1px + 2px), blue calc(50% - 1px))', 'linear-gradient(red 1em, blue 3em)',
  'repeating-linear-gradient(red 0, blue 10px)', 'repeating-linear-gradient(45deg, red, blue 20%)',
  'radial-gradient(red, blue)', 'radial-gradient(circle at 10px 20px, red, blue)', 'radial-gradient(closest-side ellipse at center, red, blue)',
  'radial-gradient(circle 10px, red, blue)', 'radial-gradient(10px 20px at left top, red, blue)', 'radial-gradient(farthest-corner at 25% 75%, red, blue)',
  'radial-gradient(ellipse 50% 50% at right 10px bottom 5px, red, blue)', 'radial-gradient(circle 50%, red, blue)',
  'repeating-radial-gradient(circle, red, blue 10px)', 'radial-gradient(in oklab, red, blue)',
  'conic-gradient(red, blue)', 'conic-gradient(from 90deg at 10% 20%, red, blue)', 'conic-gradient(in oklch, red 0deg, blue 90deg)',
  'conic-gradient(from 0.25turn, red, blue 50%)', 'repeating-conic-gradient(red 0 10deg, blue 10deg 20deg)',
  '-webkit-linear-gradient(top, red, blue)', '-webkit-linear-gradient(left, red, blue)', '-webkit-linear-gradient(45deg, red, blue)',
  '-webkit-radial-gradient(circle, red, blue)', '-webkit-repeating-linear-gradient(top, red, blue 10px)',
  '-webkit-gradient(linear, left top, right bottom, from(red), to(blue))',
  '-webkit-gradient(radial, 50% 50%, 0, 50% 50%, 100, from(red), to(blue))',
  '-webkit-gradient(linear, 0 0, 0 100%, color-stop(0.5, red), to(blue))',
  `image-set(url(${U}a.png) 1x, url(${U}b.png) 2x)`, `image-set("${U}a.png" 1x, "${U}b.png" 2x)`, `image-set("${U}a.png" 2x)`,
  `-webkit-image-set(url(${U}a.png) 1x, url(${U}b.png) 2x)`, `image-set(url(${U}a.png) 96dpi)`, `image-set(url(${U}a.png) type("image/png"))`,
  `image-set("${U}a.png" 1x type("image/webp"), "${U}b.png" 2x)`, `image-set(linear-gradient(red, blue) 1x)`, 'image-set()',
  `-webkit-cross-fade(url(${U}a.png), url(${U}b.png), 50%)`, `-webkit-cross-fade(url(${U}a.png), url(${U}b.png), 0.25)`,
  `cross-fade(url(${U}a.png), url(${U}b.png))`, `cross-fade(url(${U}a.png) 25%, url(${U}b.png))`, `element(#a)`,
  `light-dark(url(${U}a.png), none)`, `url(${U}a.png) 1x`, 'url()', 'url( )', `url(${U}a.png`, 'red', '10px', 'foo(1)',
  `url(${U}a.png crossorigin(anonymous))`, `src(${U}a.png)`, 'linear-gradient(red 0%, blue 100%) linear-gradient(red, blue)'];
add('background-image', [...images, ...wide]);
add('background-image', ['linear-gradient(red 1em, blue 3em)', 'radial-gradient(circle 2em at 1em 1em, red, blue)', 'linear-gradient(currentcolor, blue)',
  'linear-gradient(red calc(1em + 2px), blue)'], 'font-size: 20px; color: rgb(10, 20, 30)');
add('background-image', ['linear-gradient(red 10%, blue)', 'linear-gradient(red, blue)'], 'zoom: 2');
const posKw = ['left', 'right', 'center', 'top', 'bottom'];
const posX = ['0', '10px', '25%', 'left', 'right', 'center', 'top', 'left 10px', 'right 10px', 'right 25%', 'center 10px', 'x-start', 'x-end 10px',
  'calc(10px + 5%)', 'calc(100% - 10px)', '1em', '-10px', '10px, 20px', 'left, right, center', 'right 10px, left 5px', 'left right', '10px 20px', 'bottom', 'inherit',
  'initial', 'unset', '1', '1px 2px 3px', 'left 10px 20px', 'left top'];
add('background-position-x', posX);
add('background-position-x', ['1em', 'right 1em'], 'font-size: 20px');
add('background-position-x', ['10px, 20px', 'left, center, right'], `background-image: url(${U}a.png), none`);
add('background-position-x', ['10px, 20px', 'left, center'], `background-image: url(${U}a.png), none, url(${U}b.png)`);
const posY = ['0', '10px', '25%', 'top', 'bottom', 'center', 'left', 'top 10px', 'bottom 10px', 'bottom 25%', 'center 10px', 'y-start', 'y-end 10px',
  'calc(10px + 5%)', 'calc(100% - 10px)', '-10px', '10px, 20px', 'top, bottom', 'top bottom', '10px 20px'];
add('background-position-y', posY);
const pos = ['0 0', '10px', '10px 20px', 'left', 'top', 'center', 'right bottom', 'bottom right', 'left top', 'center center', 'top left', 'top center',
  'left center', '25% 75%', 'left 10px top 20px', 'right 10px bottom 20px', 'right 10px top', 'left bottom 20px', 'center top 10px', 'top 10px center',
  'top 10px left 20px', 'center 10px', 'left 10px top', '10px top', 'left 10px', 'bottom 10px right', 'calc(10px + 5%) 5px', '10px 20px 30px',
  'left top 10px 20px', 'right 10% bottom 10%', 'top top', 'left left', '10px, 20px 30px', 'left top, right bottom', 'center, top 10px right 5px',
  'x-start y-end', 'inherit', '10px 20px, 30px', 'left 10px bottom 20px, center'];
add('background-position', pos);
add('background-position', ['left 10px top 20px', 'right bottom', '10px 20px, 30px 40px'], `background-image: url(${U}a.png), url(${U}b.png)`);
const sizes = ['auto', 'cover', 'contain', '10px', '10px 20px', '50%', '50% 25%', 'auto 10px', '10px auto', 'auto auto', 'calc(10px + 5%)', '1em', '-10px', '10px, auto 5px',
  'cover, contain', '10px 20px 30px', 'cover contain', 'cover 10px', '0', '0 0', 'inherit', 'calc(1px + 2px) auto', 'auto, auto, 10px', '10%, 20%'];
add('background-size', sizes);
add('background-size', ['1em', '1em 2em'], 'font-size: 20px');
add('background-size', ['10px, auto 5px', 'cover'], `background-image: url(${U}a.png), url(${U}b.png)`);
const repeat = ['repeat', 'repeat-x', 'repeat-y', 'no-repeat', 'space', 'round', 'repeat repeat', 'repeat no-repeat', 'no-repeat repeat', 'space round', 'round space',
  'no-repeat no-repeat', 'space space', 'repeat-x repeat-y', 'repeat-x, repeat-y', 'no-repeat, repeat', 'repeat repeat repeat', 'inherit', 'repeat-x no-repeat', 'repeat, space round', 'round round'];
add('background-repeat', repeat);
add('background-repeat', ['no-repeat', 'repeat-x, space'], `background-image: url(${U}a.png), url(${U}b.png), url(${U}c.png)`);
add('background-attachment', ['scroll', 'fixed', 'local', 'scroll, fixed', 'fixed, local, scroll', 'auto', 'inherit', 'scroll fixed', 'initial']);
add('background-origin', ['border-box', 'padding-box', 'content-box', 'padding-box, content-box', 'text', 'margin-box', 'fill-box', 'inherit', 'border-box content-box']);
add('background-clip', ['border-box', 'padding-box', 'content-box', 'text', 'padding-box, text', 'border-area', 'margin-box', 'inherit', 'text text', 'border-box padding-box', 'border-box, border-box, content-box']);
add('-webkit-background-clip', ['text', 'border-box', 'content-box', 'padding-box']);
add('-webkit-background-origin', ['content-box', 'text']);
add('-webkit-background-size', ['10px 20px', 'cover']);
add('background-blend-mode', ['normal', 'multiply', 'screen', 'overlay', 'darken', 'lighten', 'color-dodge', 'color-burn', 'hard-light', 'soft-light', 'difference',
  'exclusion', 'hue', 'saturation', 'color', 'luminosity', 'plus-lighter', 'plus-darker', 'multiply, screen', 'multiply screen', 'foo', 'inherit', 'normal, normal, multiply']);

// --- background shorthand ---
const bg = ['none', 'red', `url(${U}a.png)`, `url(${U}a.png) red`, `red url(${U}a.png)`, `url(${U}a.png) no-repeat`, `url(${U}a.png) repeat-x fixed`,
  `url(${U}a.png) 10px 20px`, `url(${U}a.png) 10px 20px / cover`, `url(${U}a.png) 10px 20px / 50% auto`, `url(${U}a.png) center / contain no-repeat`,
  `url(${U}a.png) left top / 10px 20px repeat-x padding-box content-box blue`, `url(${U}a.png) border-box`, `url(${U}a.png) padding-box padding-box`,
  `url(${U}a.png) content-box`, `url(${U}a.png) text`, `url(${U}a.png) border-box text`, `url(${U}a.png), red`, `url(${U}a.png) red, url(${U}b.png)`,
  `url(${U}a.png), url(${U}b.png) blue`, `none, url(${U}a.png) repeat-x`, `linear-gradient(red, blue) no-repeat`, `linear-gradient(red, blue), url(${U}a.png) 10px 20px / 5px red`,
  'fixed', 'local', 'scroll', 'no-repeat', 'repeat-x', 'space round', 'center', 'left top', 'right 10px bottom 5px', '10px 20px', '10px / 20px', '/ 20px',
  'center / cover', 'left / cover', '0 0 / auto', 'top 10px right 5px / 1em', 'content-box', 'border-box padding-box', 'padding-box border-box', 'border-box border-box',
  'content-box content-box', 'text content-box', 'red red', 'red blue', `url(${U}a.png) url(${U}b.png)`, 'none none', 'none red', 'red none', 'transparent',
  'currentcolor', '#ff0000', 'rgb(1, 2, 3) url(' + U + 'a.png)', 'color-mix(in srgb, red, blue)', 'inherit', 'initial', 'unset', 'red,', ', red', 'red, red',
  'repeat-x repeat-y', 'repeat repeat', 'no-repeat repeat', 'url(' + U + 'a.png) space', `image-set(url(${U}a.png) 1x) center`, 'linear-gradient(red, blue)',
  'center center / 10px 20px', '50% 50% / cover', 'left 10px top 20px / 100% 100%', 'top / cover no-repeat', '1px 2px 3px', 'cover', 'auto', '10px', 'auto auto',
  'text', 'padding-box, content-box', 'url(' + U + 'a.png) 0 0 / 100px, red', 'red url(' + U + 'a.png) no-repeat 10px 10px / 20px'];
add('background', bg);
add('background', ['red', `url(${U}a.png) 10px 20px / cover no-repeat`], 'font-size: 20px');
add('background', ['url(' + U + 'a.png) 1em 2em / 3em, blue'], 'font-size: 20px');
add('-webkit-background-composite', ['border']);

// --- border widths/styles/colors ---
const bwidth = ['thin', 'medium', 'thick', '0', '0px', '1px', '1.5px', '0.5px', '0.4px', '2.7px', '10px', '1em', '0.5em', '-1px', '1%', 'calc(1px + 2px)', 'calc(1px + 1em)', 'calc(-1px)', '1e1px', 'auto',
  'none', 'solid', 'red', '1px 2px', '99999px', '1.99px', '0.01px', 'calc(0.4px)', 'min(1px, 2px)', 'inherit', 'initial', 'unset'];
const sides = ['top', 'right', 'bottom', 'left'];
const logicalSides = ['block-start', 'block-end', 'inline-start', 'inline-end'];
for (const s of [...sides, ...logicalSides]) {
  add(`border-${s}-width`, bwidth, 'border-style: solid');
}
add('border-top-width', ['5px', 'thick', '0.5px'], 'border-top-style: none');
add('border-top-width', ['5px', 'thick'], 'border-top-style: hidden');
add('border-top-width', ['5px', '1em', '0.4px'], 'font-size: 20px; border-top-style: solid');
add('border-top-width', ['5px', '1px', '0.5px'], 'zoom: 2; border-top-style: solid');
add('border-left-width', ['5px'], 'border-left-style: double');
const bstyle = ['none', 'hidden', 'dotted', 'dashed', 'solid', 'double', 'groove', 'ridge', 'inset', 'outset', 'auto', 'thin', 'solid solid', 'DASHED', 'inherit', 'initial', 'unset'];
for (const s of [...sides, ...logicalSides]) add(`border-${s}-style`, bstyle);
for (const s of [...sides, ...logicalSides]) add(`border-${s}-color`, [...color.slice(0, 12), 'red blue', '10px', 'inherit'], 'border-style: solid');
add('border-top-color', ['currentcolor', 'color-mix(in srgb, currentcolor, blue)'], 'color: rgb(10, 20, 30)');
// border-width/style/color shorthands
add('border-width', ['1px', '1px 2px', '1px 2px 3px', '1px 2px 3px 4px', '1px 2px 3px 4px 5px', 'thin thick', 'medium', 'thin medium thick 2px', '0', '1px 2px 1px 2px', '1px 1px 1px 1px',
  '1px 2px 1px', '1px 2px 3px 2px', '1px 2px 3px 4px', 'auto', '-1px', '1px,2px', 'inherit', '1em 2em'], 'border-style: solid');
add('border-style', ['solid', 'solid dashed', 'solid dashed dotted', 'solid dashed dotted double', 'none', 'none none none none', 'solid solid solid solid', 'solid dashed solid', 'solid dashed solid dashed',
  'solid dashed solid dashed solid', 'inherit', 'foo', 'hidden none', 'inset outset groove ridge']);
add('border-color', ['red', 'red blue', 'red blue green', 'red blue green yellow', 'red red red red', 'red blue red', 'red blue red blue', 'red blue green blue', 'currentcolor', 'transparent', 'inherit',
  'red blue green yellow pink', '#f00 #00f', 'rgb(1, 2, 3) rgba(1, 2, 3, 0.5)', 'color-mix(in srgb, red, blue) red', '10px', 'red,blue']);
add('border-block-width', ['1px', '1px 2px', 'thin thick', '1px 2px 3px', 'inherit'], 'border-style: solid');
add('border-inline-width', ['1px', '1px 2px', 'medium thick'], 'border-style: solid');
add('border-block-style', ['solid', 'solid dashed', 'none dotted', 'solid dashed dotted']);
add('border-inline-style', ['solid', 'solid dashed', 'double']);
add('border-block-color', ['red', 'red blue', 'currentcolor transparent', 'red blue green']);
add('border-inline-color', ['red', 'red blue', 'red red']);
const bshort = ['none', '0', '1px', 'solid', 'red', '1px solid', '1px solid red', 'solid red', 'red solid 1px', 'solid 1px red', 'thin solid red', 'thick dashed', 'medium none',
  'hidden', '1px solid currentcolor', '1px solid transparent', '2px double rgb(1, 2, 3)', '1px dotted #f00', 'inherit', 'initial', 'unset', '1px 2px', '1px solid red solid', 'red blue', 'solid solid',
  '1px 1px', 'auto', 'foo', '1em solid', 'calc(1px + 2px) solid red', '-1px solid', 'none none', '1px solid red 2px', 'inset 2px', 'outset thick blue', 'solid transparent', '0.5px solid', '5 solid',
  'color-mix(in srgb, red, blue) solid', '1px solid color-mix(in srgb, currentcolor, blue)', 'ridge'];
for (const s of ['border', 'border-top', 'border-right', 'border-bottom', 'border-left', 'border-block', 'border-inline', 'border-block-start', 'border-block-end', 'border-inline-start', 'border-inline-end'])
  add(s, bshort);
add('border', ['1px solid red', 'solid', 'thick double blue'], 'border-image: url(' + U + 'a.png) 10 / 5px / 2px round; font-size: 20px');
add('border', ['1px solid red'], 'border-image-source: url(' + U + 'a.png)');
add('border', ['1em solid'], 'font-size: 20px');
add('border-top', ['2px dashed blue'], 'border-bottom: 5px solid green');
add('border-color', ['red'], 'border-style: solid; color: blue');
// the shorthands' computed values read back through longhands
add('border-top-width', ['2px'], 'border: 4px solid red');
// --- radius ---
const rad = ['0', '10px', '10px 20px', '50%', '50% 25%', '5px 10%', 'calc(10px + 5%)', 'calc(5px)', '1em', '-1px', '-5%', '10px 20px 30px', 'inherit', 'initial', '1e2px', '0.5px',
  'calc(100% - 10px) 5px', '99999px', '10px / 20px', 'infinity', 'min(10px, 5%)', 'auto', 'round', '1px 2px / 3px', '0 0', '0%', '10% 10%'];
for (const c of ['top-left', 'top-right', 'bottom-right', 'bottom-left', 'start-start', 'start-end', 'end-start', 'end-end']) add(`border-${c}-radius`, rad);
add('border-top-left-radius', ['1em', '10%'], 'font-size: 20px');
add('border-top-left-radius', ['10px 20px'], 'zoom: 2');
add('-webkit-border-top-left-radius', ['10px 20px']);
add('-webkit-border-bottom-right-radius', ['5px']);
const radii = ['0', '10px', '10px 20px', '10px 20px 30px', '10px 20px 30px 40px', '10px 20px 30px 40px 50px', '10px / 20px', '10px 20px / 30px 40px', '5px 10px / 1px 2px 3px', '5px 10px 15px / 1px 2px 3px 4px',
  '50%', '50% / 25%', '10px 10px 10px 10px', '10px 20px 10px 20px', '10px 20px 30px 20px', '10px 20px 10px', '1em / 2em', 'calc(5px + 10%) / 3px', '10px /', '/ 10px', '10px / 20px / 30px', '-1px', 'inherit', 'initial', 'unset',
  '1px 2px 3px 4px / 4px 3px 2px 1px', '1px 1px / 1px 1px', '0 0 0 0', '10px, 20px', '1px 2px 3px 4px / 1px 2px 3px', '10% 20% / 30% 40%', 'auto'];
add('border-radius', radii);
add('-webkit-border-radius', ['5px', '5px / 10px']);
add('border-radius', ['1em', '1em / 2em'], 'font-size: 20px');
// --- border-image ---
add('border-image-source', ['none', `url(${U}a.png)`, 'linear-gradient(red, blue)', `image-set(url(${U}a.png) 1x)`, 'red', 'url()', 'inherit', `url(${U}a.png), none`, 'radial-gradient(red, blue)']);
const bslice = ['100%', '0', '10', '10%', '10 20', '10 20 30', '10 20 30 40', '10 20 30 40 50', 'fill', '10 fill', 'fill 10', '10 20 fill', 'fill 10 20 30 40', '1.5', '25.5%', '-1', '-10%', '10px', 'calc(10% + 5%)', 'calc(5 + 5)',
  '10 fill fill', 'fill fill', '10% 20', 'inherit', '0 fill', '100% 100% 100% 100%', '1 2 1 2', '1 1 1 1', '1 2 3 2', '1e1', 'auto', 'calc(1 + 2) fill'];
add('border-image-slice', bslice);
const bimgw = ['1', 'auto', '10px', '10%', '2', '0', '1px 2px', '1 2 3', '1 2 3 4', '1 2 3 4 5', '1px 2% 3 auto', 'auto auto', '1em', '-1', '-1px', 'calc(1px + 2px)', 'calc(1 + 2)', 'calc(10% + 5px)', '1.5', 'inherit', '1 1 1 1', '1 2 1', '1px 1px', '0.5', '1e1', 'foo'];
add('border-image-width', bimgw);
add('border-image-width', ['1em', '1em 2'], 'font-size: 20px');
const bimgo = ['0', '10px', '1', '2.5', '1px 2px', '1 2 3', '1 2 3 4', '1px 2 3px 4', '1 2 3 4 5', '-1', '-1px', '10%', 'calc(1px + 2px)', 'calc(1 + 2)', '1em', 'auto', 'inherit', '0 0', '1px 1px 1px 1px', '1 2 1'];
add('border-image-outset', bimgo);
add('border-image-outset', ['1em', '1em 2'], 'font-size: 20px');
add('border-image-repeat', ['stretch', 'repeat', 'round', 'space', 'stretch repeat', 'repeat round', 'space space', 'round round', 'repeat repeat', 'stretch stretch', 'foo', 'repeat stretch round', 'inherit', 'repeat-x', 'stretch, repeat']);
const bimg = ['none', `url(${U}a.png)`, `url(${U}a.png) 10`, `url(${U}a.png) 10 20 30 40`, `url(${U}a.png) 10 fill`, `url(${U}a.png) 10 / 5px`, `url(${U}a.png) 10 / 5px / 2px`, `url(${U}a.png) 10 / / 2px`,
  `url(${U}a.png) 10 / 1 2 3 4`, `url(${U}a.png) 10 round`, `url(${U}a.png) 10 repeat space`, `url(${U}a.png) round`, `url(${U}a.png) 30% / 10px / 5px stretch`, `url(${U}a.png) 10 / 5px / 2px round fill`,
  `linear-gradient(red, blue) 1`, `linear-gradient(red, blue) 1 / 10px`, `linear-gradient(red, blue) 1 / 10px round`, 'linear-gradient(red, blue) fill 1', `url(${U}a.png) fill`, 'round', '10', '10 / 5px', '/ 5px', 'none 10',
  `url(${U}a.png) / 5px`, `url(${U}a.png) 10 / auto`, `url(${U}a.png) 10 / auto / 1`, `url(${U}a.png) 10 / 5px 6px / 2px 3px space round`, 'inherit', 'initial', `url(${U}a.png) 10 10 / / 0`, `url(${U}a.png) repeat repeat`,
  `url(${U}a.png) round fill 10`, `url(${U}a.png) 10 / 5px round 2`, `url(${U}a.png) stretch 10`, `image-set(url(${U}a.png) 1x) 10`, `url(${U}a.png) 10px`, `url(${U}a.png) 10 / 1e1`];
add('border-image', bimg);
add('border-image', [`url(${U}a.png) 10 / 1em / 2em`], 'font-size: 20px');
// -webkit-mask-box-image (shares the border-image converters)
add('-webkit-mask-box-image-source', ['none', `url(${U}a.png)`, 'linear-gradient(red, blue)', 'inherit']);
add('-webkit-mask-box-image-slice', ['0 fill', '10', '10 fill', 'fill', '10% 20%', '100%', 'foo']);
add('-webkit-mask-box-image-width', ['auto', '1', '10px', '10% 2', '1 2 3 4']);
add('-webkit-mask-box-image-outset', ['0', '1', '10px', '1 2']);
add('-webkit-mask-box-image-repeat', ['stretch', 'repeat', 'round space', 'foo']);
add('mask-border', ['none', `url(${U}a.png) 10`]);
add('mask-border-source', ['none']);
// --- box-shadow ---
const shadow = ['none', '1px 2px', '1px 2px red', 'red 1px 2px', '1px 2px 3px', '1px 2px 3px 4px', '1px 2px 3px 4px red', 'inset 1px 2px', '1px 2px inset', 'inset 1px 2px red', 'red inset 1px 2px', '1px 2px red inset',
  '1px 2px 3px 4px red inset', '0 0 0 0', '0 0', '1px', '1px 2px 3px 4px 5px', '1px 2px -3px', '1px 2px 3px -4px', '-1px -2px', '1px 2px, 3px 4px blue', 'red 1px 2px, inset blue 3px 4px 5px', '1px 2px red, none', 'none, 1px 2px',
  '1px 2px currentcolor', 'currentcolor 1px 2px', '1px 2px color-mix(in srgb, red, blue)', '1px 2px color-mix(in srgb, currentcolor, blue)', '1em 2em', '1px 2px calc(1px + 2px)', 'calc(1px + 2px) 3px', 'red', 'inset', 'inset inset 1px 2px',
  '1px red 2px', 'red 1px 2px red', '1px 2px #f00', '1px 2px rgba(0, 0, 0, 0.5)', '1px 2px 3px transparent', '0 0 5px 1px rgba(0,0,0,.3), inset 0 0 2px #fff', 'inherit', 'initial', '1px 2px 3px 4px 5px red',
  '10% 20%', '1px 2px 3%', 'inset 1px 2px 3px 4px red, 5px 6px blue', '0.5px 0.5px 0.5px', '1px 2px lab(50% 20 30)', 'calc(1px) calc(2px)', '1px 2px 0', 'auto', '1px 2px light-dark(red, blue)'];
add('box-shadow', shadow);
add('box-shadow', ['1em 2em 3em 4em red', '1px 2px currentcolor', 'currentcolor 1px 1px, color-mix(in srgb, currentcolor 50%, blue) 1px 1px'], 'font-size: 20px; color: rgb(10, 20, 30)');
add('box-shadow', ['1px 2px 3px'], 'zoom: 2');
add('-webkit-box-shadow', ['1px 2px 3px red', 'inset 1px 1px']);
// --- outline ---
const owidth = ['thin', 'medium', 'thick', '0', '1px', '1.5px', '0.5px', '2.7px', '1em', '-1px', 'calc(1px + 2px)', '1%', 'auto', 'inherit', 'initial'];
add('outline-width', owidth, 'outline-style: solid');
add('outline-width', ['5px', 'thick'], 'outline-style: none');
add('outline-width', ['5px', '1em'], 'outline-style: solid; font-size: 20px');
add('outline-width', ['5px', '0.5px'], 'outline-style: solid; zoom: 2');
add('outline-style', ['none', 'auto', 'hidden', 'dotted', 'dashed', 'solid', 'double', 'groove', 'ridge', 'inset', 'outset', 'solid dashed', 'inherit', 'foo']);
add('outline-color', [...color.slice(0, 12), 'invert', 'auto', 'red blue', 'inherit'], 'outline-style: solid');
add('outline-offset', ['0', '5px', '-5px', '1em', '2.5px', '1%', 'calc(1px + 2px)', 'auto', 'thin', 'inherit', 'initial', '0.5px', '1e1px', '-0.5px', 'calc(-1px)', 'min(1px, 2px)'], 'outline-style: solid');
add('outline-offset', ['1em'], 'font-size: 20px');
add('outline-offset', ['5px'], 'zoom: 2');
const oshort = ['none', '0', '1px', 'solid', 'red', 'auto', '1px solid', '1px solid red', 'solid red', 'red solid 1px', 'solid 1px red', 'thin dashed', 'thick double blue', 'invert', '1px solid invert', 'auto red',
  'auto 2px', '2px auto red', 'inherit', 'initial', 'unset', '1px 2px', 'red blue', 'solid solid', 'foo', '1px solid red 2px', 'hidden', '-1px solid', '1em solid', 'currentcolor', '1px dotted #f00', 'medium', 'calc(1px + 1px) solid',
  'outset 3px', 'auto 5px red'];
add('outline', oshort);
add('outline', ['1em solid'], 'font-size: 20px');
// --- object-* ---
add('object-fit', ['fill', 'contain', 'cover', 'none', 'scale-down', 'contain scale-down', 'auto', 'foo', 'inherit', 'initial', 'cover none']);
add('object-position', ['50% 50%', '0 0', 'left', 'top', 'center', 'right bottom', 'left top', 'bottom right', '10px 20px', '10px', '25% 75%', 'left 10px top 20px', 'right 10px bottom 5px', 'center 10px', 'top 10px center', 'calc(10px + 5%) 5px',
  '1em 2em', '10px 20px 30px', 'left right', 'top top', 'inherit', 'initial', 'left 10px', 'center top 10px', 'x-start y-end', '-10px -20px', 'left 10px top', 'bottom 10px right', '10px, 20px']);
add('object-position', ['1em 2em', 'left 1em top 2em'], 'font-size: 20px');
add('object-view-box', ['none', 'inset(10px)', 'inset(10%)', 'inset(1em)', 'inset(10px round 5px)', 'circle(10px)', 'inset()', 'inset(10px) border-box', 'foo', 'inherit', 'inset(10px 20px 30px 40px 50px)', 'inset(calc(1px + 2px))', 'inset(-10px)']);
add('object-view-box', ['inset(1em)'], 'font-size: 20px');
add('image-rendering', ['auto', 'smooth', 'high-quality', 'crisp-edges', 'pixelated', '-webkit-optimize-contrast', 'optimizeSpeed', 'optimizequality', 'foo', 'inherit', 'initial', 'smooth smooth']);
add('image-orientation', ['from-image', 'none', 'flip', 'from-image flip', '90deg', 'inherit', 'initial', 'foo', 'none flip', 'from-image none']);
add('image-resolution', ['1dppx', 'from-image', '2x']);
add('image-animation', ['normal', 'paused']);
// --- corner-shape ---
const cshape = ['round', 'square', 'bevel', 'scoop', 'notch', 'squircle', 'superellipse(2)', 'superellipse(-1.5)', 'superellipse(0)', 'superellipse(infinity)', 'superellipse(-infinity)', 'superellipse(calc(1 + 1))', 'superellipse(1)', 'superellipse(0.5)',
  'superellipse()', 'superellipse(1px)', 'foo', 'round round', 'inherit', 'initial', 'superellipse(3.14159265)', 'superellipse(100)', 'superellipse(-100)', 'superellipse(1e10)', 'superellipse(2) round', 'superellipse(-0.5)'];
for (const c of ['top-left', 'top-right', 'bottom-right', 'bottom-left', 'start-start', 'start-end', 'end-start', 'end-end']) add(`corner-${c}-shape`, cshape);
add('corner-shape', ['round', 'bevel', 'bevel scoop', 'bevel scoop notch', 'bevel scoop notch square', 'superellipse(2) squircle', 'round round round round round', 'inherit', 'notch notch', 'bevel scoop bevel', 'bevel bevel bevel bevel']);
for (const c of ['top', 'right', 'bottom', 'left', 'block-start', 'block-end', 'inline-start', 'inline-end']) add(`corner-${c}-shape`, ['bevel', 'bevel scoop', 'scoop notch squircle', 'round']);
// --- border-shape ---
add('border-shape', ['none', 'circle(50%)', 'inset(10px)', 'circle(50%) circle(40%)', 'inset(10px) border-box', 'polygon(0 0, 100% 0, 100% 100%)', 'foo', 'inherit', `url(${U}a.png)`, 'circle(10px) circle(5px) circle(1px)', 'ellipse(10px 20px at 5px 5px) padding-box']);
// --- real-world declarations ---
add('background', [`url(${U}sprite.png) no-repeat 0 -20px`, `#fff url(${U}bg.png) repeat-x left top`, `transparent url(${U}a.png) no-repeat center center / 100% 100%`,
  `url(${U}a.png) no-repeat right 8px center / 16px 16px, linear-gradient(#fff, #eee) repeat-x`, `linear-gradient(to bottom, #fff 0%, #eee 100%)`,
  `rgba(0,0,0,.5) url(${U}a.png) fixed`, `#333 none`, `url(${U}a.png) center/cover`, `0 0 / 50px 50px`, `radial-gradient(circle at 50% 50%, rgba(255,255,255,.8), transparent 70%) no-repeat`,
  `url("${U}a.png") 50% 50% no-repeat padding-box border-box`, `no-repeat url(${U}a.png) 10% 10%`, `url(${U}a.png), url(${U}b.png), url(${U}c.png) repeat-y #eee`,
  `#fff linear-gradient(135deg, #f00 0%, #00f 100%) no-repeat`, `url(${U}a.png) 0 0 / contain`, `url(${U}a.png) -10px -10px / 2em 2em no-repeat`]);
add('background-image', ['linear-gradient(to bottom right, rgba(0,0,0,.1) 0 50%, transparent 50%)', 'linear-gradient(90deg, #000 1px, transparent 1px), linear-gradient(#000 1px, transparent 1px)',
  'repeating-linear-gradient(45deg, #fff, #fff 10px, #000 10px, #000 20px)', 'radial-gradient(ellipse at top, #e66465, transparent)', 'conic-gradient(red, yellow, lime, aqua, blue, magenta, red)',
  'linear-gradient(to right, red 0 20%, blue 20% 80%, green 80%)', 'linear-gradient(red, blue 50%, green)', 'linear-gradient(45deg, hsl(0 100% 50% / .5), hsla(120, 100%, 50%, .5))',
  'radial-gradient(circle farthest-side at 100% 0, red, blue)', 'linear-gradient(to left top, red, blue)', 'linear-gradient(red calc(10% + 5px), blue)', 'linear-gradient(0deg, red, blue)',
  'linear-gradient(200deg, red, blue)', 'linear-gradient(-45deg, red, blue)', 'linear-gradient(red, blue 0%)', 'radial-gradient(100px at center, red, blue)', 'radial-gradient(at 20px 30px, red, blue)',
  'radial-gradient(farthest-side circle at left, red, blue)', 'radial-gradient(circle at top left, red, blue)', 'conic-gradient(at 50% 50%, red, blue)', 'conic-gradient(from 45deg, red 25%, blue 75%)']);
add('box-shadow', ['0 1px 2px rgba(0,0,0,.2)', '0 1px 3px rgba(0,0,0,0.12), 0 1px 2px rgba(0,0,0,0.24)', '0 0 0 1px #ccc inset', 'inset 0 1px 0 rgba(255,255,255,.5), 0 1px 2px #000', '0 0 0 3px rgba(0,123,255,.25)',
  '0 10px 20px -5px rgba(0,0,0,.3)', '2px 2px 0 #000', '0 0 10px #fff, 0 0 20px #fff, 0 0 30px #fff', '0 .5em 1em -.125em rgba(10,10,10,.1), 0 0 0 1px rgba(10,10,10,.02)', 'inset 0 0 0 1px currentColor']);
add('border', ['1px solid rgba(0,0,0,.1)', '0', '0 none', '2px dashed currentColor', 'medium none', '.5em solid #ccc', '1px solid #DDD', '1px solid transparent', 'thin dotted', '5px double rgb(1 2 3 / .5)']);
add('border-radius', ['50%', '4px', '.25rem', '4px 4px 0 0', '0 0 4px 4px', '999px', '50% / 10%', '10px 5px', '100% 0 0 100%', 'inherit', '0 0 0 0', '2px 2px 2px 2px / 2px 2px 2px 2px']);
add('outline', ['0', 'none', '1px dotted #000', '2px solid -webkit-focus-ring-color', 'auto 5px -webkit-focus-ring-color', '2px solid Highlight', '1px solid rgba(0,0,0,.5)', 'thin dashed red']);
add('border-bottom', ['1px solid #ddd', 'none', '0', '2px solid transparent', '1px dotted']);
add('border-color', ['#ccc #ddd', 'transparent', 'red transparent', 'currentColor']);
add('border-width', ['0 0 1px', '1px 0', '0 1px 0 0', '2px 2px 2px 2px', 'thin thick']);
add('object-fit', ['cover', 'contain', 'none', 'scale-down']);
add('object-position', ['center top', '50% 0', 'left bottom', '10% 20%', 'center', '0 0']);
add('background-position', ['0 0', '0 -20px', 'center top', '50% 50%', 'right 8px center', 'left 0 top 0', '100% 0', 'bottom', '10% bottom', 'center bottom 10px', '-10px 0', 'left 10px top 20px, right bottom']);
add('background-size', ['100%', '100% 100%', 'auto 100%', '50px', 'cover', '.5em', '16px 16px', '100% auto', '50%, 25%']);
add('background-repeat', ['no-repeat no-repeat', 'repeat-x', 'repeat no-repeat', 'space space', 'round', 'no-repeat, repeat-y']);
// --- wide keywords for shorthands ---
for (const s of ['background', 'border', 'border-radius', 'border-image', 'outline', 'border-width', 'border-style', 'border-color', 'border-top', 'border-block', 'corner-shape'])
  add(s, ['inherit', 'initial', 'unset', 'revert', 'revert-layer', 'var(--x)', 'var(--x, red)']);
add('background-color', ['var(--x)', 'var(--x, red)']);
add('box-shadow', ['var(--x)', '1px var(--x)']);
add('object-position', ['var(--x)']);

const out0 = [];
// Longhand read-back of shorthand declarations (rows named "@expand:<shorthand>"): every longhand's specified value after
// the declaration, "name=value" joined with ";", so the implicit `initial` longhands and the layer lists are compared too.
const expandCases = [
  ['background', 'red'], ['background', `url(${U}a.png) no-repeat`], ['background', `url(${U}a.png) 10px 20px / cover repeat-x fixed border-box content-box blue`],
  ['background', `url(${U}a.png), url(${U}b.png) space round`], ['background', 'padding-box, content-box'], ['background', 'text'], ['background', 'none'],
  ['background', `linear-gradient(red, blue) center / 50% auto`], ['background', 'left 10px top 20px'], ['background', 'inherit'],
  ['background-position', '10px 20px, left bottom'], ['background-position', 'right 10px bottom 5px'],
  ['border', '1px solid red'], ['border', 'none'], ['border', 'dashed'], ['border-top', '2px dotted blue'], ['border-width', '1px 2px'], ['border-style', 'solid none'],
  ['border-color', 'red green blue'], ['border-block', '3px double'], ['border-inline-start', 'red'], ['border-radius', '10px 20px / 5px'],
  ['border-radius', '1px 2px 3px 4px / 4px 3px 2px 1px'], ['border-image', `url(${U}a.png) 30 fill / 5px / 2px round`], ['border-image', `url(${U}a.png)`],
  ['border-image', 'repeat'], ['border-image', 'none'], ['-webkit-mask-box-image', `url(${U}a.png) 10 / 5px space`], ['outline', '2px dashed red'], ['outline', 'auto'],
  ['outline', 'blue'], ['corner-shape', 'bevel scoop'], ['corner-shape', 'notch square squircle'],
];
for (const [p, v] of expandCases) {
  el.style.cssText = '';
  el.style.setProperty(p, v);
  const longhands = [];
  for (let i = 0; i < el.style.length; i++) { const name = el.style.item(i); longhands.push(name + '=' + el.style.getPropertyValue(name)); }
  out0.push(['@expand:' + p, v, '', String(CSS.supports(p, v)), longhands.join(';'), longhands.join(';')].join('\t'));
}
const out = out0;
for (const [p, v, pre] of cases) {
  el.style.cssText = pre;
  const before = el.style.cssText;
  let supports;
  try { supports = CSS.supports(p, v); } catch (e) { supports = 'throws'; }
  el.style.setProperty(p, v);
  const specified = el.style.getPropertyValue(p);
  const computed = getComputedStyle(el).getPropertyValue(p);
  out.push([p, v, pre, String(supports), specified, computed].join('\t'));
}
el.style.cssText = '';
return out.join('\n');

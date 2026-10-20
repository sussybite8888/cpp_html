// css-color: Chrome's accepted <color> syntax and serialization (rows are tab-separated strings to keep the reference
// file one line per input). For each input: the specified serialization
// (element.style.color after assignment, "" when rejected), the computed color (currentcolor = rgb(1, 2, 3) via the
// parent's color, light scheme), and the dark-scheme computed color.
const host = document.createElement('div');
host.style.color = 'rgb(1, 2, 3)';
document.body.appendChild(host);
const el = document.createElement('div');
host.appendChild(el);
const inputs = [
  'red', 'RED', 'rebeccapurple', 'transparent', 'currentcolor', 'CurrentColor', 'canvas', 'CanvasText', 'LinkText', 'ButtonFace',
  'Highlight', 'AccentColor', 'Mark', 'GrayText', 'ActiveText', 'Field', 'FieldText', 'SelectedItem', 'ThreeDFace',
  '#f00', '#F00A', '#ff0000', '#ff000080', '#1c61c631', '#abcd', '#abcde', '#abcdefg', '#ff00', '#12', 'ff0000',
  'rgb(255, 0, 0)', 'rgb(255 0 0)', 'rgb(255 0 0 / 50%)', 'rgb(255, 0, 0, 0.5)', 'rgba(255, 0, 0, 0.5)', 'rgba(255 0 0)',
  'rgb(100%, 0%, 0%)', 'rgb(100% 0% 0% / 0.25)', 'rgb(100%, 0, 0)', 'rgb(1.5, 2.5, 3.5)', 'rgb(300 -5 0)', 'rgb(0.5 127.5 254.5)',
  'rgb(none 0 0)', 'rgb(none none none / none)', 'rgb(255, none, 0)', 'rgb(255, 0, 0 / 0.5)', 'rgb(255 0, 0)', 'rgb(255,0,0,)',
  'rgb(calc(100 + 155) 0 0)', 'rgb(calc(50% * 2) 0 0)', 'rgb(0 0 0 / calc(0.25 * 2))', 'rgb(min(300, 255) 0 0)',
  'rgb(1 2 3 / 0.1234567)', 'rgb(1 2 3 / 0.2)', 'rgb(1 2 3 / 0.501)', 'rgb(1 2 3 / 0.005)', 'rgb(1 2 3 / 0.999)', 'rgb(1 2 3 / 1.5)',
  'rgb(1 2 3 / -1)', 'rgb(1 2 3 / 0.12)', 'rgb(1 2 3 / 0.13)', 'rgba(1, 2, 3, 0.3)', 'rgba(1, 2, 3, 30%)', 'rgb(1 2 3 / 99.9%)',
  'hsl(120, 100%, 50%)', 'hsl(120 100% 50%)', 'hsl(120deg 100% 50% / 0.5)', 'hsl(0.5turn 100% 50%)', 'hsl(2rad 50% 50%)', 'hsl(200grad 50% 50%)',
  'hsl(120, 100, 50)', 'hsl(120 100 50)', 'hsl(none 100 50)', 'hsl(120 none 50)', 'hsl(120 50% none)', 'hsl(-120 100% 50%)',
  'hsl(480 100% 50%)', 'hsl(120 150% 50%)', 'hsl(120 -50% 50%)', 'hsl(120 50% 150%)', 'hsla(120, 100%, 50%, 0.3)', 'hsl(120 100% 50% / 50%)',
  'hsl(120, 100%, 50%, 0.3)', 'hsl(33.3 66.6% 44.4%)', 'hsl(calc(60 * 2) 100% 50%)', 'hsl(120 calc(50% + 50%) 50%)',
  'hwb(120 0% 0%)', 'hwb(120 10% 20%)', 'hwb(120 50% 50%)', 'hwb(120 80% 80%)', 'hwb(120 0 0 / 0.5)', 'hwb(none 0% 0%)', 'hwb(120, 0%, 0%)',
  'hwb(0 100% 100%)', 'hwb(190.7 0 0)',
  'lab(50% 40 59.5)', 'lab(50 40 59.5)', 'lab(50% 100% -100%)', 'lab(50% 40 59.5 / 0.5)', 'lab(none 40 59.5)', 'lab(110 0 0)', 'lab(-10 0 0)',
  'lab(29.2345% 39.3825 20.0664)', 'lab(50% 0.123456789 0.5)', 'lab(50 40)', 'lab(50, 40, 59.5)', 'lab(calc(25 * 2) 0 0)',
  'lch(50% 80 30)', 'lch(50% 80 30deg)', 'lch(50% 80 0.5turn)', 'lch(50% 80 -30)', 'lch(50% 80 390)', 'lch(50% 100% 30)', 'lch(50% -10 30)',
  'lch(none none none)', 'lch(50% 80 none / 0.5)', 'lch(29.2345% 44.2 27)', 'lch(50% 0 30)',
  'oklab(50% 0.1 0.1)', 'oklab(0.5 0.1 0.1)', 'oklab(50% 100% -100%)', 'oklab(0.5 0.1 0.1 / 0.5)', 'oklab(none none none)', 'oklab(1.5 0 0)',
  'oklab(0.62796 0.22486 0.12585)', 'oklab(0.123456789 0.0123456789 -0.0123456789)',
  'oklch(50% 0.2 30)', 'oklch(0.5 0.2 30deg)', 'oklch(50% 50% 30)', 'oklch(50% 0.2 -30)', 'oklch(0.62796 0.25768 29.2339)', 'oklch(0.5 0 none)',
  'oklch(70% 0.1 120 / 20%)', 'oklch(1 0 0)', 'oklch(0 0 0)',
  'color(srgb 1 0 0)', 'color(srgb 100% 0% 0%)', 'color(srgb 1 0 0 / 0.5)', 'color(srgb 1.5 -0.5 0)', 'color(srgb none 0 0)',
  'color(srgb-linear 0.5 0.5 0.5)', 'color(display-p3 1 0 0)', 'color(display-p3 0.5 0.25 0.125 / 0.5)', 'color(a98-rgb 0.5 0.25 0.125)',
  'color(prophoto-rgb 0.5 0.25 0.125)', 'color(rec2020 0.5 0.25 0.125)', 'color(xyz 0.5 0.25 0.125)', 'color(xyz-d65 0.5 0.25 0.125)',
  'color(xyz-d50 0.5 0.25 0.125)', 'color(srgb 0.1234567 0.7654321 0.5)', 'color(srgb 1 0)', 'color(srgb 1 0 0 0)', 'color(foo 1 0 0)',
  'color(srgb, 1, 0, 0)', 'color(srgb)', 'color(SRGB 1 0 0)', 'color(srgb calc(0.5 * 2) 0 0)', 'color(display-p3 calc(50%) 0 0)',
  'color(--custom 1 0 0)', 'device-cmyk(0 0 0 0)', 'color(from red srgb r g b)',
  'color-mix(in srgb, red, blue)', 'color-mix(in srgb, red 25%, blue)', 'color-mix(in srgb, red 25%, blue 25%)', 'color-mix(in srgb, red 60%, blue 60%)',
  'color-mix(in srgb, red 0%, blue 0%)', 'color-mix(in srgb, red, blue 0%)', 'color-mix(in srgb, red 150%, blue)', 'color-mix(in srgb, red -10%, blue)',
  'color-mix(in srgb, red)', 'color-mix(in srgb red, blue)', 'color-mix(red, blue)', 'color-mix(in foo, red, blue)',
  'color-mix(in srgb-linear, red, blue)', 'color-mix(in lab, red, blue)', 'color-mix(in oklab, red, blue)', 'color-mix(in xyz, red, blue)',
  'color-mix(in xyz-d50, red, blue)', 'color-mix(in xyz-d65, red, blue)', 'color-mix(in display-p3, red, blue)', 'color-mix(in a98-rgb, red, blue)',
  'color-mix(in prophoto-rgb, red, blue)', 'color-mix(in rec2020, red, blue)',
  'color-mix(in hsl, red, blue)', 'color-mix(in hwb, red, blue)', 'color-mix(in lch, red, blue)', 'color-mix(in oklch, red, blue)',
  'color-mix(in hsl shorter hue, red, blue)', 'color-mix(in hsl longer hue, red, blue)', 'color-mix(in hsl increasing hue, red, blue)',
  'color-mix(in hsl decreasing hue, red, blue)', 'color-mix(in oklch longer hue, red, lime)', 'color-mix(in srgb shorter hue, red, blue)',
  'color-mix(in oklch, oklch(0.5 0.2 350), oklch(0.5 0.2 10))', 'color-mix(in oklch longer hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))',
  'color-mix(in oklch increasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))', 'color-mix(in oklch decreasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))',
  'color-mix(in lch, lch(50 50 none), lch(50 50 100))', 'color-mix(in srgb, rgb(none 0 0), rgb(0 255 0))',
  'color-mix(in srgb, transparent, red)', 'color-mix(in srgb, rgba(255,0,0,0.5), rgba(0,0,255,0.5))', 'color-mix(in srgb, rgba(255,0,0,0.2), blue 50%)',
  'color-mix(in srgb, red, currentcolor)', 'color-mix(in oklab, currentcolor 30%, white)', 'color-mix(in srgb, canvas, red)',
  'color-mix(in srgb, red, color-mix(in srgb, blue, lime))', 'color-mix(in srgb, color(display-p3 1 0 0), blue)',
  'color-mix(in lab, lab(50 40 20 / 0.5), lab(30 -40 20))', 'color-mix(in srgb, red calc(30% + 20%), blue)',
  'color-mix(in srgb , red , blue)', 'color-mix(in  oklab,red,blue)', 'color-mix(in srgb, red 30%, 70% blue)',
  'light-dark(red, blue)', 'light-dark(rgb(1 2 3), #fff)', 'light-dark(red)', 'light-dark(red, blue, green)', 'light-dark(currentcolor, canvas)',
  'light-dark(light-dark(red, blue), green)', 'light-dark(1, 2)',
  'contrast-color(white)', 'contrast-color(black)', 'contrast-color(#777)', 'contrast-color(yellow)', 'contrast-color(blue)', 'contrast-color(currentcolor)',
  'rgb(from red r g b)', 'rgb(from red r g b / alpha)', 'rgb(from rgb(10 20 30 / 0.5) calc(r + 10) g b / alpha)', 'rgb(from red 0 g b)',
  'rgb(from #123456 r g 255)', 'rgb(from red calc(r / 2) calc(g + 100) b)', 'rgb(from hsl(120 100% 50%) r g b)', 'rgb(from red h s l)',
  'rgb(from currentcolor r g b)', 'rgb(from red r g b / 50%)', 'rgb(from red r g b / calc(alpha / 2))', 'rgb(from red none g b)',
  'rgb(from red r r r)', 'rgb(from red calc(r * 2) g b)', 'rgb(from var(--x) r g b)', 'rgb(from red)', 'rgb(from red r g)',
  'hsl(from red h s l)', 'hsl(from red calc(h + 120) s l)', 'hsl(from red h calc(s / 2) l)', 'hsl(from red h s l / 0.5)', 'hsl(from blue h 50 50)',
  'hsl(from rgb(0 128 255) h s l)', 'hsl(from red r g b)',
  'hwb(from red h w b)', 'hwb(from red calc(h + 120) w b)', 'lab(from red l a b)', 'lab(from red calc(l / 2) a b)', 'lab(from red l calc(a * 0.5) b / alpha)',
  'lch(from red l c h)', 'lch(from red l c calc(h + 90))', 'lch(from red 50 c h)', 'oklab(from red l a b)', 'oklab(from red 0.5 a b)', 'oklab(from red calc(l * 0.5) a b)',
  'oklch(from red l c h)', 'oklch(from red l c calc(h + 180))', 'oklch(from red calc(l - 0.1) c h)', 'oklch(from #0000ff l c h / 0.5)',
  'color(from red srgb r g b)', 'color(from red srgb calc(r / 2) g b)', 'color(from red display-p3 r g b)', 'color(from red xyz x y z)', 'color(from red xyz-d50 x y z)',
  'color(from red srgb-linear r g b)', 'color(from red a98-rgb r g b)', 'color(from red rec2020 r g b)', 'color(from red prophoto-rgb r g b)',
  'color(from color(display-p3 1 0 0) srgb r g b)', 'color(from lab(50 40 20) xyz-d50 x y z)', 'color(from red srgb r g b / alpha)',
  'rgb(from red calc(r + g) 0 0)', 'rgb(from red min(r, 100) g b)', 'rgb(from red max(r, 100) g b)', 'rgb(from red clamp(0, r, 100) g b)', 'rgb(from red round(r / 3) g b)',
  'rgb(from red abs(r - 300) g b)', 'rgb(from red sqrt(r) g b)', 'rgb(from red pow(r, 0.5) g b)', 'rgb(from red hypot(r, g) g b)', 'rgb(from red sin(30deg) g b)',
  'rgb(from red calc(r * sin(30deg)) g b)', 'rgb(from red calc(pi * 10) g b)', 'rgb(from red calc(e * 10) g b)', 'rgb(from red calc(infinity) g b)', 'rgb(from red calc(NaN) g b)',
  'rgb(from red mod(r, 100) g b)', 'rgb(from red rem(r, 100) g b)', 'rgb(from red sign(g - 1) g b)', 'rgb(from red log(100) g b)', 'rgb(from red exp(1) g b)',
  'rgb(from color(display-p3 1 0 0) r g b)', 'rgb(from lab(50 40 20) r g b)', 'rgb(from oklch(0.5 0.2 30) r g b)',
  'calc(1)', 'rgb(calc(1) 2 3)', 'rgb(1 2 3 / calc(1))', 'rgb(1px 2 3)', 'rgb(1deg 2 3)', 'hsl(1 2 3 4)', 'hsl(1px 2% 3%)', 'lab(1% 2% 3%)', 'lab(1deg 2 3)',
  'rgb( 1  2   3 )', 'rgb(1 2 3/0.5)', 'rgb(1 2 3 /0.5)', 'rgb(1 2 3/ 0.5)', 'rgb(1,2,3)', 'RGB(1 2 3)', 'Rgb(1 2 3)', 'rGbA(1, 2, 3, 0.5)', 'HSL(0 0% 0%)',
  'rgb(1e2 2 3)', 'rgb(+1 2 3)', 'rgb(.5 .5 .5)', 'rgb(1. 2 3)', 'rgb(0x10 2 3)', 'rgb(1 2 3 / 1e-1)',
  'rgb(0 0 0 / 0.5)', 'rgba(0 0 0 / 0.5)', 'rgb(from)', 'rgb()', 'hsl()', 'color()', 'color-mix()', 'light-dark()',
  'inherit', 'initial', 'unset', 'revert', 'none', 'auto', 'url(x)', '1', 'foo', 'transparent !important', 'red blue', '#fff #000',
  // Powerless and missing components through mixing and relative colors.
  'color-mix(in oklch, red, white)', 'color-mix(in lch, white, black)', 'color-mix(in hsl, white, black)', 'color-mix(in hsl, gray, red)',
  'color-mix(in oklab, white, black)', 'color-mix(in srgb, red, transparent)', 'color-mix(in hwb, red, white)', 'color-mix(in hwb, red, gray)',
  'color-mix(in oklch, oklch(0.5 0.2 none), oklch(0.6 0.1 100))', 'color-mix(in oklch, oklch(0.5 0.2 none), oklch(0.6 0.1 none))',
  'color-mix(in srgb, color(srgb 1 none 0), color(srgb 0 1 0))', 'color-mix(in lab, lab(50 none 20), lab(50 10 none))',
  'color-mix(in srgb, color(srgb 1 0 0 / none), color(srgb 0 1 0))', 'color-mix(in srgb, red 30%, blue 30%)',
  'color-mix(in srgb, color(display-p3 1 0 0), color(display-p3 0 1 0))', 'color-mix(in display-p3, red, lab(50 40 20))',
  'color-mix(in oklab, oklch(0.5 0.1 90 / 0.5), lab(50 10 10 / 0.25))', 'color-mix(in lch longer hue, lch(50 40 20), lch(50 40 80))',
  'color-mix(in hsl, hsl(0 100% 50%), hsl(120 100% 50%))', 'color-mix(in hsl, hsl(0 100% 50% / 0.2), hsl(240 100% 50% / 0.8))',
  'color-mix(in srgb, white 20%, black)', 'color-mix(in srgb, canvastext 40%, canvas)', 'color-mix(in lab, 30% red, 30% blue)',
  'hsl(from gray h s l)', 'oklch(from white l c h)', 'lch(from black l c h)', 'rgb(from lab(50 none 20) r g b)', 'rgb(from transparent r g b / alpha)',
  'hsl(from hwb(120 none 20%) h s l)', 'hwb(from red h w b)', 'hwb(from gray h w b)', 'lab(from oklch(0.5 0 none) l a b)',
  'oklch(from gray l c h)', 'oklch(from red l c h / alpha)', 'oklch(from rgb(0 0 0 / 0.5) l c h / alpha)',
  'rgb(from hsl(120 50% 50% / 0.3) r g b / alpha)', 'rgb(from red r g b / 25%)', 'rgb(from red r g b / calc(alpha * 0.5))',
  'color(from color(display-p3 0.5 0.4 0.3) display-p3 r g b)', 'color(from lab(50 40 20) lab l a b)', 'color(from red srgb 50% 25% 10%)',
  'lab(from red calc(l + 10) a b)', 'lab(from red 50% a b)', 'lab(from red l 50% b)', 'lch(from red l 50% h)', 'oklab(from red l 50% b)', 'oklch(from red 50% c h)',
  'hsl(from red 120deg s l)', 'hsl(from red 0.5turn s l)', 'hsl(from red h 50% l)', 'hsl(from red h s 50%)', 'rgb(from red 50% g b)',
  'rgb(from red calc(r) calc(g) calc(b))', 'rgb(from red r g b / 0)', 'hsl(0 100% 50% / none)', 'hsl(none none none / none)',
  'rgb(0 0 0 / 0)', 'rgba(1, 2, 3, 0)', 'lab(50 40 59.5 / 0)', 'color(srgb 1 0 0 / 0)', 'oklch(0.5 0 0)', 'lch(0 0 0)', 'lab(100 0 0)',
  'light-dark(canvastext, canvas)', 'light-dark(color-mix(in srgb, red, blue), lab(50 0 0))', 'color-mix(in srgb, light-dark(white, black), red)',
  'contrast-color(rgb(0 0 0 / 0.5))', 'contrast-color(color(display-p3 1 1 0))', 'contrast-color(lab(50 0 0))', 'contrast-color(#808080)',
  'rgb(1 2 3 / 50%)', 'rgb(255 255 255 / 0.999)', 'rgb(0.4 0.5 0.6)', 'rgb(254.6 0 0)', 'hsl(0.9turn 70% 40%)', 'hsl(359.99 100% 50%)',
  'hwb(0 0% 0% / 50%)', 'hwb(30 20% 40%)', 'hwb(210 10% 10%)', 'lab(20 -30 40)', 'lch(80 100 300)', 'oklab(0.9 -0.1 0.1)', 'oklch(0.8 0.3 250)',
  'color(display-p3 0.2 0.8 0.4)', 'color(rec2020 0.2 0.8 0.4)', 'color(a98-rgb 0.2 0.8 0.4)', 'color(prophoto-rgb 0.2 0.8 0.4)', 'color(xyz-d50 0.2 0.8 0.4)',
  'ButtonBorder', 'Menu', 'InfoText', 'Window', 'WindowText', 'ActiveBorder', 'AppWorkspace', 'Background', 'CaptionText', 'InactiveCaption',
  'ThreeDShadow', 'VisitedText', 'Scrollbar', 'Highlight', 'HighlightText', 'MarkText', 'SelectedItemText', 'AccentColorText', 'ButtonText',
];
const out = [];
for (const v of inputs) {
  el.removeAttribute('style');
  el.style.color = v;
  const specified = el.style.color;
  let computed = '', dark = '';
  if (specified !== '') {
    computed = getComputedStyle(el).color;
    host.style.colorScheme = 'dark';
    dark = getComputedStyle(el).color;
    host.style.colorScheme = '';
  }
  out.push([v, specified, computed, dark, CSS.supports('color', v) ? 1 : 0].join('\t'));
}
// One tab-separated row per input: input, specified, computed (light), computed (dark), CSS.supports (1/0).
return out.join('\n');   // newline-separated rows, so the reference file is data rather than lines of code

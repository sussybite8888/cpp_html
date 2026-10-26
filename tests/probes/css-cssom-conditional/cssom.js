// css-cssom-conditional: the CSSOM round trip. Every case is [setup css, ops]; a <style> element's sheet is
// built from the setup text, the ops run in order (each recorded as "ok", the returned value or the DOMException
// name), then every top-level rule's cssText is recorded. Output: one JSON array [setup, ops, outcomes, sheetText]
// per line. Ops (path = indexes into cssRules, descending):
//   ['ins', path, text, index]  insertRule on the sheet (path []) or a grouping rule / @keyframes / @page
//   ['del', path, index]        deleteRule
//   ['sel', path, text]         selectorText / @page selectorText      ['key', path, text]  keyText
//   ['mt', path, text]          media.mediaText   ['am'|'dm', path, text] appendMedium / deleteMedium
//   ['prop', path, name, value, priority]  rule.style.setProperty      ['rm', path, name]   removeProperty
//   ['ct', path, text]          rule.style.cssText = text              ['kfa', path, text]  appendRule  ['kfd', path, key] deleteRule
//   ['nm', path, text]          @keyframes name
const walk = (sheet, path) => { let n = sheet; for (const i of path) n = n.cssRules[i]; return n; };
const run = (setup, ops) => {
  const style = document.createElement('style');
  style.textContent = setup;
  document.head.appendChild(style);
  const sheet = style.sheet;
  const outcomes = [];
  for (const op of ops) {
    let r;
    try {
      const n = walk(sheet, op[1]);
      switch (op[0]) {
        case 'ins': r = op.length > 3 ? n.insertRule(op[2], op[3]) : n.insertRule(op[2]); break;
        case 'del': n.deleteRule(op[2]); r = 'ok'; break;
        case 'sel': n.selectorText = op[2]; r = n.selectorText; break;
        case 'key': n.keyText = op[2]; r = n.keyText; break;
        case 'mt': n.media.mediaText = op[2]; r = n.media.mediaText; break;
        case 'am': n.media.appendMedium(op[2]); r = n.media.mediaText; break;
        case 'dm': n.media.deleteMedium(op[2]); r = n.media.mediaText; break;
        case 'prop': n.style.setProperty(op[2], op[3], op[4] || ''); r = n.style.cssText; break;
        case 'rm': r = n.style.removeProperty(op[2]); break;
        case 'ct': n.style.cssText = op[2]; r = n.style.cssText; break;
        case 'kfa': n.appendRule(op[2]); r = 'ok'; break;
        case 'kfd': n.deleteRule(op[2]); r = 'ok'; break;
        case 'nm': n.name = op[2]; r = n.name; break;
      }
    } catch (e) { r = 'ERR ' + e.name; }
    outcomes.push(String(r));
  }
  const out = [setup, ops, outcomes, Array.from(sheet.cssRules).map(r => r.cssText).join('\n')];
  style.remove();
  return out;
};
const I = (t) => ['', [['ins', [], t, 0]]];           // insert one rule into an empty sheet
const cases = [];
// Style rules and declaration serialization.
for (const t of [
  'a{color:red}', 'a , b {color : red ; width:10px}', 'a{color:red !important}', 'a{}', 'a{color:red;color:blue}',
  'a{margin:1px 2px 3px 4px}', 'a{margin-top:1px;margin-right:1px;margin-bottom:1px;margin-left:1px}',
  'a{margin-top:1px;margin-right:2px;margin-bottom:1px;margin-left:2px}', 'a{background:red url(x.png) no-repeat}',
  'a{--x: 1 ; --y:{a}}', 'a{width:calc(1px+2px)}', '#a.b>c~d+e f::before{}', 'a:not(.b,.c){}', 'a:is(b, c) d{}',
  'a{border:1px solid red}', 'a{border-radius:1px 2px}', 'a{transition:opacity 1s}', 'a{overflow:hidden}',
  'a{color:RED}', 'a{color:#FFF}', 'a{width:calc( 1px + 2px )}', 'a{content:"a\\"b"}', 'a{font-family:Arial,"Times New Roman"}',
  'a{background-image:url( x.png )}', 'a{margin:0 auto!important}', 'a{font:12px serif}', 'a{grid-template-columns:repeat(2,1fr)}',
  'a{color:red;;width:1px}', 'a{width:1px;bogus:2;height:3px}', 'a[href^="x"],a:hover{}', '*|a{}', 'a:nth-child(2n+1){}',
  'a{background-position:left top}', 'a{width:0.50px;height:+1.0px}', 'a{transform:translate(1px,2px)}',
]) cases.push(I(t));
// At-rules.
for (const t of [
  '@media screen{a{color:red}}', '@media (min-width:100px) and (max-width:200px){}', '@media not all{}', '@media (400px<=width<=700px){}',
  '@media screen, print{}', '@media only screen and (min-resolution:2dppx){}', '@media (prefers-color-scheme:dark){}',
  '@media (width >= 600px){}', '@media (aspect-ratio: 16/9){}', '@media (min-aspect-ratio:16 / 9){}', '@media foo{}',
  '@media (foo: bar){}', '@media (min-width: 1em) and (foo){}', '@media (not (color)){}', '@media (color) or (monochrome){}',
  '@media screen and (min-width:calc(10px + 5px)){}', '@media (width:100px){}', '@media (100px > width){}', '@media{}', '@media ,{}',
  '@media ALL AND (MIN-WIDTH:1PX){}', '@media (min-width:){}', '@media (hover) and (pointer:fine){}',
  '@supports (display:grid){a{color:red}}', '@supports not (display:grid){}', '@supports (a:b) and (c:d){}', '@supports selector(a>b){}',
  '@supports font-tech(color-colrv1){}', '@supports (display:grid) or (display:flex){}', '@supports foo(bar){}',
  '@supports ( display : grid ){}', '@supports not ((a:b) or (c:d)){}', '@supports (display:grid) and (not (display:flex)){}',
  '@supports (--x:1){}', '@supports font-format(woff2){}', '@supports selector(:is(a)){}', '@supports{}', '@supports (display:grid) or (a:b) and (c:d){}',
  '@container (min-width:300px){}', '@container name (min-width:300px){}', '@container name{}', '@container style(--x:1){}',
  '@container (400px<width<600px){}', '@container not (width>1px){}', '@container scroll-state(stuck:top){}',
  '@container (inline-size > 30em) and style(--x: y){}', '@container a b{}', '@container (min-width:1px) or (max-width: 2px){}',
  '@container{}', '@container none (width>1px){}', '@container (orientation:landscape){}', '@container scroll-state(snapped:x) or scroll-state(scrollable:top){}',
  '@layer a;', '@layer a, b.c;', '@layer a{}', '@layer{}', '@layer a.b{x{width:1px}}', '@layer a b;', '@layer a,b;', '@layer;', '@layer a.{}',
  '@scope (.a){b{height:2px}}', '@scope (.a) to (.b){}', '@scope{}', '@scope to (.b){}', '@scope (.a,.b){}', '@scope (.a) to (.b) (.c){}',
  '@starting-style{a{opacity:0}}', '@starting-style x{}',
  '@font-face{font-family:x;src:url(a.woff2) format("woff2")}',
  '@font-face{font-family:"x y";src:local(Foo),url(a.ttf);unicode-range:U+0-7F;font-weight:400 700;font-display:swap}',
  '@font-face{bogus:1}', '@font-face{font-family:x;font-style:oblique 10deg 20deg}', '@font-face{src:url(a.woff2)}', '@font-face x{}',
  '@font-face{font-family:x;font-family:y}', '@font-face{font-family:x;src:url(a.woff2) format(woff2) tech(variations)}',
  '@keyframes x{from{top:3px}to{left:4px}}', '@keyframes x{0%{width:1px}50.5%{width:2px}100%{width:3px}}', '@keyframes "x y"{}',
  '@keyframes x{from,to{width:1px}}', '@keyframes none{}', '@keyframes x{foo{width:1px}}', '@-webkit-keyframes x{}',
  '@keyframes x{entry 10%{width:1px}}', '@keyframes x{150%{width:1px}}', '@keyframes x{50%{width:1px;opacity:0 !important}}',
  '@keyframes x{ FROM {width:1px} TO {width:2px}}', '@keyframes x{from{}}', '@keyframes{}', '@keyframes x y{}',
  '@counter-style x{system:cyclic;symbols:"a" "b";suffix:" "}', '@counter-style none{}', '@counter-style x{system:fixed 3;symbols:a b c}',
  '@counter-style x{bogus:1}', '@counter-style x{system:extends decimal;prefix:"("}',
  '@property --x{syntax:"<length>";inherits:false;initial-value:0px}', '@property --x{syntax:"*";inherits:true}',
  '@property --x{syntax:"<length>";inherits:false}', '@property x{}', '@property --x{inherits:true;syntax:"<color>";initial-value:red}',
  '@property --x{syntax:"<length>";inherits:false;initial-value:1em}', '@property --x{syntax:"bogus";inherits:false}',
  '@page{margin:1cm}', '@page :first{margin:0}', '@page foo:left{size:A4 landscape}', '@page{@top-left{content:"a"}}', '@page :bogus{}',
  '@page :left, :right{margin:1px}',
  '@namespace svg url(http://www.w3.org/2000/svg);', '@namespace url(http://x);', '@namespace "http://x";', '@namespace a "http://x";',
  '@namespace a;', '@namespace;',
  '@import url(a.css);', '@import "a.css" screen;', '@import url(a.css) layer(x) supports(display:grid) screen and (min-width:1px);',
  '@import url("a.css") layer;', '@import "a.css" supports(not (display:grid));', '@import url(a.css) layer(a.b);', '@import;',
  '@import url(a.css) supports(selector(a));', '@import url(a.css) bogus(;', '@import url(a.css) (min-width: 1px);',
  '@font-feature-values Foo{@styleset{nice-style:12}}', '@font-feature-values Foo, Bar{@swash{x:1}}', '@font-feature-values "Foo Bar"{}',
  '@font-feature-values Foo{@styleset{a:1 2;b:3}@character-variant{c:1}}',
  '@font-palette-values --x{font-family:Foo;base-palette:1;override-colors:0 red,1 blue}', '@font-palette-values x{}',
  '@position-try --x{top:anchor(bottom);left:10px}', '@position-try x{}', '@position-try --x{top:1px;bogus:2}',
  '@view-transition{navigation:auto}', '@view-transition{types:a b}', '@view-transition x{}',
  '@function --f(--a){result:var(--a)}', '@function --f(--a <length>: 1px, --b) returns <length>{--x:1;result:calc(var(--a)*2)}',
  '@function --f(){result:1}', '@function --f(){@media screen{result:1}}', '@function f(){}', '@function --f(--a type(<length>)){result:1}',
  '@function --f() returns <number>{result:1px}', '@function --f(--a: 1){result:var(--a)}',
  '@unknown{}', '@unknown x;', '@charset "utf-8";',
]) cases.push(I(t));
// Descriptors: validity and serialization per at-rule.
const ff = (d) => '@font-face{' + d + '}';
for (const d of [
  'font-family:x', "font-family:'x'", 'font-family:"x y"', 'font-family:x y', 'font-family:serif', 'font-family:x,y', 'font-family:inherit',
  'src:local(x y)', 'src:local("x")', 'src:url(a) format(truetype)', 'src:url(a) format("woff2")', 'src:url(a) tech(color-colrv1, variations)',
  'src:url(a) format(bogus)', 'src:url(a),url(b)', 'src:url("a b.woff")', 'src:bogus', 'src:url(a) format(woff) format(woff2)', 'src:local(x),',
  'unicode-range:U+26', 'unicode-range:U+0-7F', 'unicode-range:U+4??', 'unicode-range:U+0025-00FF, U+1f600', 'unicode-range:bogus', 'unicode-range:u+0-ffffff',
  'font-weight:normal', 'font-weight:bold', 'font-weight:100', 'font-weight:100 900', 'font-weight:1000', 'font-weight:0', 'font-weight:1001',
  'font-weight:bolder', 'font-weight:400 400', 'font-weight:900 100', 'font-weight:350.5',
  'font-style:normal', 'font-style:italic', 'font-style:oblique', 'font-style:oblique 10deg', 'font-style:oblique 100deg', 'font-style:bogus',
  'font-stretch:normal', 'font-stretch:50%', 'font-stretch:50% 200%', 'font-stretch:condensed', 'font-stretch:ultra-expanded', 'font-stretch:0%',
  'font-stretch:expanded expanded', 'font-width:50%',
  'font-display:auto', 'font-display:swap', 'font-display:bogus', 'font-feature-settings:"liga" 1', 'font-feature-settings:normal', 'font-feature-settings:"liga"',
  'font-feature-settings:bogus', 'font-variation-settings:"wght" 400', 'font-variant:small-caps', 'font-variant:normal', 'font-variant:bogus',
  'size-adjust:100%', 'size-adjust:50.5%', 'size-adjust:-1%', 'size-adjust:0%', 'ascent-override:90%', 'ascent-override:normal', 'ascent-override:10px',
  'descent-override:5%', 'line-gap-override:0%', 'font-named-instance:Foo', 'font-named-instance:auto', 'font-language-override:"TRK"', 'font-language-override:normal',
  'font-family:x !important', 'FONT-FAMILY: X', 'font-family:var(--x)', 'font-family:x;src:url(a);font-family:y', 'font-variant-ligatures:none', 'font-synthesis:none',
  'font-optical-sizing:auto', 'font-variation-settings:normal', 'font-variant:oblique',
]) cases.push(I(ff(d)));
for (const d of [
  'system:cyclic', 'system:numeric', 'system:alphabetic', 'system:fixed', 'system:fixed 3', 'system:extends decimal', 'system:bogus', 'system:extends',
  'negative:"-"', 'negative:"(" ")"', 'negative:bogus', 'prefix:"("', 'suffix:". "', 'prefix:x', 'range:1 5', 'range:infinite 5', 'range:auto', 'range:5 1', 'range:1 5, 7 infinite',
  'pad:3 "0"', 'pad:3', 'pad:-1 "0"', 'fallback:decimal', 'fallback:disc', 'fallback:none', 'symbols:a b', 'symbols:"a"', 'symbols:"a" "b"', 'symbols:url(x.png)', 'symbols:',
  'additive-symbols:1 a, 0 b', 'additive-symbols:0 b, 1 a', 'additive-symbols:1 a', 'speak-as:auto', 'speak-as:bullets', 'speak-as:spell-out', 'speak-as:foo', 'speak-as:decimal',
  'system:cyclic;symbols:a;prefix:"("', 'symbols:a;system:cyclic',
]) cases.push(I('@counter-style x{' + d + '}'));
for (const t of ['@counter-style Foo{}', '@counter-style decimal{}', '@counter-style DECIMAL{}', '@counter-style inherit{}', '@counter-style "x"{}', '@counter-style x y{}', '@counter-style --x{}', '@counter-style disc{system:cyclic}']) cases.push(I(t));
for (const d of [
  'syntax:"<length>";inherits:false;initial-value:10px', 'syntax:"<length> | <percentage>";inherits:false;initial-value:10px', 'syntax:"<length>+";inherits:false;initial-value:1px 2px',
  'syntax:"<length>#";inherits:false;initial-value:1px,2px', 'syntax:"<custom-ident>";inherits:false;initial-value:foo', 'syntax:"auto | <length>";inherits:false;initial-value:auto',
  'syntax:" <length> ";inherits:false;initial-value:1px', 'syntax:"<length";inherits:false', 'syntax:"*";inherits:false;initial-value:anything', 'syntax:"*";inherits:false;initial-value:',
  'syntax:"<color>";inherits:false;initial-value:currentcolor', 'syntax:"<number>";inherits:false;initial-value:calc(1 + 2)', 'syntax:"<length>";inherits:false;initial-value:calc(1px + 2px)',
  'syntax:"<length>";inherits:false;initial-value:10vw', 'syntax:"<length>";inherits:false;initial-value:10rem', 'syntax:"<length>";inherits:false;initial-value:inherit',
  'syntax:"<length>";inherits:false;initial-value:var(--x)', 'syntax:"<length>";inherits:false;initial-value:red', 'syntax:"<length>";inherits:maybe', 'syntax:"<length>";inherits:false;initial-value:1px;initial-value:2px',
  'syntax:"<transform-function>";inherits:false;initial-value:rotate(1deg)', 'syntax:"<url>";inherits:false;initial-value:url(x)', 'syntax:"<integer>";inherits:true;initial-value:1.5', 'syntax:"<integer>";inherits:true;initial-value:2',
  'syntax:<length>;inherits:false;initial-value:1px', 'syntax:"<length>";inherits:false;initial-value:1px;bogus:1', 'syntax:"<angle>";inherits:false;initial-value:1turn', 'syntax:"<string>";inherits:false;initial-value:"a"',
  'syntax:"foo | bar";inherits:false;initial-value:foo', 'syntax:"<length>|<color>";inherits:false;initial-value:red', 'syntax:"<color>+";inherits:false', 'syntax:"<resolution>";inherits:false;initial-value:2x',
  'inherits:false', 'syntax:"<length>"', 'syntax:"<time>";inherits:true;initial-value:1s',
]) cases.push(I('@property --x{' + d + '}'));
for (const d of ['font-family:Foo', 'font-family:Foo, Bar', 'font-family:"Foo Bar"', 'font-family:serif', 'base-palette:light', 'base-palette:dark', 'base-palette:2', 'base-palette:-1', 'base-palette:bogus',
  'override-colors:0 red', 'override-colors:0 #fff, 1 blue', 'override-colors:bogus', 'override-colors:0 currentcolor', 'override-colors:0 rgb(1 2 3 / 50%)', 'override-colors:-1 red', 'override-colors:0 red 1 blue',
  'font-family:Foo;base-palette:1;font-family:Bar'])
  cases.push(I('@font-palette-values --x{' + d + '}'));
for (const d of ['navigation:auto', 'navigation:none', 'navigation:bogus', 'types:none', 'types:a b', 'types:none a', 'types:a', 'types:auto', 'types:a,b', 'navigation:auto;types:a'])
  cases.push(I('@view-transition{' + d + '}'));
for (const d of ['top:anchor(bottom)', 'position-area:top left', 'width:10px', 'color:red', 'margin:1px', 'inset-area:top', 'position-anchor:--a', 'align-self:anchor-center', 'top:1px !important', 'left:var(--x)', 'bogus:1', 'position:absolute', 'display:none', 'min-width:1px', 'inset:1px', 'justify-self:start', 'position-try-order:normal', 'width:anchor-size(width)'])
  cases.push(I('@position-try --x{' + d + '}'));
for (const d of ['size:A4', 'size:210mm 297mm', 'size:landscape', 'size:bogus', 'size:auto', 'size:letter', 'page-orientation:rotate-left', 'marks:crop cross', 'bleed:3mm', 'margin:1cm 2cm', 'margin-top:1px', 'color:red',
  'size:1px', 'size:A4 A5', 'size:landscape A4', 'size:10mm 20mm 30mm', 'width:1px', 'size:A4 !important'])
  cases.push(I('@page{' + d + '}'));
for (const d of ['@top-left{content:"a";color:red}', '@top-left-corner{content:"a"}', '@bottom-right-corner{}', '@left-top{width:10px}', '@top-center{margin:1px}', '@TOP-LEFT{}', '@top-left x{}', '@top-left;', '@nonsense{}',
  '@top-left{@top-right{}}', '@left-middle{size:A4}', '@top-left{content:counter(page) " of " counter(pages)}', '@top-left{--x:1;color:blue}'])
  cases.push(I('@page{' + d + '}'));
cases.push(I('@font-feature-values Foo{@annotation{a:1}@ornaments{b:1}@swash{c:1}@character-variant{d:1}@styleset{e:1}@historical-forms{f:1}@stylistic{g:1}}'));
cases.push(I('@font-feature-values Foo{@styleset{a:1;b:2 3}}'));
cases.push(I('@font-feature-values Foo{@styleset{a:1}@styleset{a:2;b:3}}'));
cases.push(I('@font-feature-values Foo{@swash{a:1 2}@bogus{a:1}}'));
cases.push(I('@font-feature-values Foo{@character-variant{a:1 2 3}}'));
cases.push(I('@font-feature-values Foo{@styleset{a:0}@styleset{a:-1}}'));
cases.push(I('@font-feature-values Foo{@styleset{a:b}}'));
cases.push(I('@font-feature-values Foo{@styleset{1a:1}}'));
cases.push(I('@font-feature-values Foo,{}'));
cases.push(I('@font-feature-values Foo Bar{}'));
cases.push(I('@font-feature-values serif{}'));
cases.push(I('@font-feature-values {}'));
cases.push(I('@keyframes x{from{animation-timing-function:ease}to{width:var(--x)}}'));
cases.push(I('@keyframes x{from{width:1px;width:2px}}'));
cases.push(I('@keyframes X{} '));
cases.push(I('@keyframes x{0%,50%{width:1px}}'));
cases.push(I('@keyframes x{20%{width:1px}10%{width:2px}}'));
cases.push(I('@keyframes x{0.5%{width:1px}99.9999%{width:2px}33.3333333%{width:3px}}'));
cases.push(I('@keyframes x{cover 10%{width:1px}contain 50%{width:2px}exit-crossing 100%{width:3px}bogus 1%{width:4px}}'));
cases.push(I('@keyframes x{from{--y:1;color:red}}'));
cases.push(I('@keyframes x{to{margin:1px 2px}}'));
cases.push(I('@keyframes inherit{}'));
cases.push(I('@keyframes initial{}'));
cases.push(I('@keyframes default{}'));
cases.push(I('@keyframes a\\ b{}'));
cases.push(I('@keyframes -x{}'));
cases.push(I('@keyframes 1{}'));
cases.push(I('@keyframes "none"{}'));
cases.push(I('@keyframes x{@media print{}}'));
cases.push(I('@keyframes x{from{}to{}}'));
cases.push(I('@counter-style x{pad:3 "0";fallback:decimal;speak-as:auto;range:auto;suffix:". ";prefix:"(";negative:"-";additive-symbols:1 a;symbols:a;system:cyclic}'));
for (const [syn, init] of [['<number>+', '1 2'], ['<color>#', 'red, blue'], ['<image>+', 'url(x) url(y)'], ['<url>+', 'url(x)'], ['<percentage>+', '1% 2%'], ['<transform-list>+', 'scale(2)'], ['<transform-list>', 'scale(2)'],
  ['<length-percentage>+', '1px 2%'], ['<transform-function>+', 'scale(2) scale(3)'], ['<length>#|<color>', 'red'], ['<length> <number>', '1px 2'], ['<custom-ident>+', 'a b'], ['<integer>#', '1,2'],
  ['<length>||<color>', '1px'], ['|', 'a'], ['<length>|', '1px'], ['<length>++', '1px'], ['foo bar', 'foo'], ['Foo | bar', 'Foo'], ['<LENGTH>', '1px'], ['<length-percentage>', '5%'], ['<ident>', 'a'], ['<string>+', '"a" "b"'],
  ['<angle>#', '1deg, 2deg'], ['<time>+', '1s 2s'], ['<resolution>#', '1x'], ['<number> | none', 'none'], ['auto|<length>', 'auto'], ['<length>?', '1px'], ['<length>*', '1px'], ['<color>', 'red'], ['<color> | <color>', 'red'],
  ['<length>', '1px 2px'], ['<length>+', '1px, 2px'], ['<length>#', '1px 2px'], ['<number>', '1e3'], ['<number>', '+.5'], ['<length>', '0'], ['<number>', 'infinity'], ['<custom-ident>', 'inherit'], ['<custom-ident>', 'auto'], ['foo', 'FOO'], ['foo', 'foo !important'], ['<length>', ' 1px '], ['<image>', 'linear-gradient(red, blue)'], ['<image>', 'url(x.png)'], ['<url>', 'url("x y")'], ['<url>', '"x"'], ['<color>', '#abc'], ['<color>', 'var(--y)'], ['<color>', 'color-mix(in srgb, red, blue)'], ['<length>', 'min(1px, 2px)'], ['<length>', 'calc(1em + 1px)'], ['<length>', '1cqw'], ['<length>', '1lh'], ['<length>', '1ch'], ['<length>', '1px /* c */'], ['<transform-list>', 'rotate(1deg) scale(2)'], ['<transform-function>', 'scale(2)'], ['<transform-function>', 'rotate(1deg) scale(2)']])
  cases.push(I('@property --x{syntax:"' + syn + '";inherits:false;initial-value:' + init + '}'));
// Second wave: preludes, whitespace and comments, declaration folding, nesting corners.
for (const t of [
  '@media/*c*/screen/*d*/and/*e*/(min-width:1px){}', '@media\nscreen\n{}', '@media screen,print , tv{}', '@media (min-width:1px)and (max-width:2px){}', '@media (min-width:1px) and(max-width:2px){}', '@media only screen{}',
  '@media (width: 100px) or (width: 200px){}', '@media (  min-width  :  1px  ){}', '@media (min-width:1PX) AND (MAX-WIDTH:2PX){}', '@media (foo:bar){}', '@media (FOO : BAR){}', '@media (min-width: calc(1px*2)){}',
  '@media (400px < width) and (width < 700px){}', '@media (width > 400px) and (width < 700px) and (color){}', '@media not (width > 1px) {}', '@media not screen and (color){}', '@media screen and (not (color)){}',
  '@media (resolution: 1.5dppx){}', '@media (min-resolution: 150dpi){}', '@media (aspect-ratio: 16 / 9){}', '@media (aspect-ratio: 1.78){}', '@media (device-aspect-ratio: 4/3){}',
  '@layer a\\ b;', '@layer a.b.c, d;', '@layer /*c*/ a /*d*/ ;', '@layer a.b { }', '@layer  A , B ;', '@layer a{@layer b{c{color:red}}}', '@layer a, a;', '@layer \\31 a;',
  '@scope (:scope > a){b{color:red}}', '@scope (a) to (:scope > b){}', '@scope (a, b) to (c, d){}', '@scope (.a:hover){}', '@scope (&){}', '@scope (::before){}', '@scope (a) to (){}', '@scope () {}',
  '@container (width > 100px){a{color:red}}', '@container a (width>100px) and (height<=200px){}', '@container size (width > 100px){}', '@container (width > 100px) and (height > 100px) or (color){}', '@container name(width>1px){}',
  '@container (width > 100px) {@container (width < 200px){a{color:red}}}', '@container a, b (width>1px){}', '@container (min-width:1px){@media print{a{color:red}}}', '@container (  width  >  1px  ){}', '@container style( --a : b ){}',
  '@import url(a.css) screen and (min-width: 1px), print;', '@import url(  a.css  );', "@import 'a.css';", '@import url(a.css) supports();', '@import url(a.css) supports(display:grid) layer;',
  '@import url(a.css) LAYER(x) SUPPORTS(display:grid) SCREEN;', '@import url("a.css")screen;', '@import url(a.css) ;', '@import url(a.css) foo bar;', '@import url(a.css) layer(x) layer(y);', '@import url(a.css) supports(display:grid) supports(color:red);',
  '@namespace svg "http://www.w3.org/2000/svg";', '@namespace  svg  url( "http://x" ) ;', '@namespace SVG "http://x";', '@namespace svg url(http://x) foo;', '@namespace \\31 a "http://x";', "@namespace 'http://x';",
  '@page :blank{}', '@page :right{margin:1px}', '@page first{}', '@page first:first{}', '@page :first:left{}', '@page  :first  {margin:1px}', '@page toc, index{}', '@page 1{}', '@page :nth(2){}',
  '@page{margin:1px !important}', '@page{margin:1px;margin-top:2px}', '@page{--x:1;color:red}', '@page{ size : A4 ; }',
  '@starting-style{}', '@starting-style{a{opacity:0}b{color:red}}', '@starting-style{@media print{a{opacity:0}}}', '@supports (display:grid){@supports (color:red){a{top:1px}}}', '@supports (display:grid){@media print{a{top:1px}}}',
  '@media screen{@media print{a{top:1px}}}', '@media screen{@layer a;}', '@media screen{@page{margin:1px}}', '@media screen{@property --x{syntax:"*";inherits:false}}', '@media screen{@counter-style x{system:cyclic;symbols:a}}',
  '@supports (display:grid){@font-face{font-family:x;src:url(a)}}', '@layer a{@keyframes x{from{top:0px}}}', '@layer a{@namespace x "y";}', '@media screen{@import url(x.css);}', '@scope (a){@page{margin:1px}}',
]) cases.push(I(t));
for (const t of [
  'a{b{color:red}}', 'a{.b{color:red}}', 'a{#b{color:red}}', 'a{[b]{color:red}}', 'a{:hover{color:red}}', 'a{::before{color:red}}', 'a{+ b{color:red}}', 'a{~ b{color:red}}', 'a{> b > c{color:red}}', 'a{b, c{color:red}}', 'a{& b, c &{color:red}}',
  'a{&.b{color:red}}', 'a{& & b{color:red}}', 'a{:is(&){color:red}}', 'a{:not(&){color:red}}', 'a{b &, & c{color:red}}', 'a, b{c{color:red}}', 'a{*{color:red}}', 'a{|b{color:red}}', 'a{*|b{color:red}}', 'a{@media screen{& b{color:red}}}',
  'a{color:red;@media screen{color:blue}}', 'a{@media screen{color:blue}color:red}', 'a{color:red;b{color:blue}color:green;c{color:red}width:1px}', 'a{b{color:red}b{color:red}}', 'a{b{}}', 'a{ b {} }', 'a{b:hover{color:red}}', 'a{b:is(c){color:red}}',
  'a{color:red;;;b{color:blue};;}', 'a{--x:{b{color:red}}}', 'a{--x: {a:b}}', 'a{b{--x:1}}', 'a{@layer x{color:red}}', 'a{@layer x;}', 'a{@scope{color:red}}', 'a{@container (width>1px){b{color:red}}}', 'a{@supports (color:red){color:red}}',
  'a{@media screen{@media print{color:red}}}', 'a{@starting-style{color:red}}', 'a{@property --x{syntax:"*";inherits:false}}', 'a{@counter-style x{}}', 'a{@position-try --x{top:1px}}', 'a{@view-transition{navigation:auto}}', 'a{@import url(x);}', 'a{@namespace x "y";}',
  'a{@page{margin:1px}}', 'a{@font-feature-values x{}}', 'a{@function --f(){result:1}}', 'a{@unknown{}}', 'a{@unknown;}', 'a{@media screen;}', 'a{@media{color:red}}', 'a{@media not all{color:red}}',
  'a{margin-top:1px;margin-right:2px}', 'a{margin-top:1px;margin-right:2px;margin-bottom:3px;margin-left:4px}', 'a{margin:1px;margin-top:2px}', 'a{margin-top:2px;margin:1px}', 'a{margin:1px !important;margin-top:2px}', 'a{margin-top:1px !important;margin-right:1px !important;margin-bottom:1px !important;margin-left:1px !important}',
  'a{margin-top:1px !important;margin-right:1px;margin-bottom:1px !important;margin-left:1px}', 'a{padding:1px;padding-left:5px}', 'a{border-top-width:1px;border-top-style:solid;border-top-color:red}', 'a{border-top:1px solid red;border-top-width:2px}',
  'a{border-width:1px;border-style:solid;border-color:red}', 'a{border:1px solid red;border-left:none}', 'a{font-style:italic;font-weight:bold;font-size:12px;font-family:serif;line-height:1.5}', 'a{font-style:italic;font-variant-caps:normal;font-weight:700;font-stretch:normal;font-size:12px;line-height:normal;font-family:x}',
  'a{flex-direction:row;flex-wrap:wrap}', 'a{grid-row-start:1;grid-row-end:2}', 'a{grid-row-start:auto;grid-row-end:auto}', 'a{overflow-x:hidden;overflow-y:hidden}', 'a{overflow-x:hidden;overflow-y:auto}',
  'a{transition-property:all;transition-duration:0s;transition-timing-function:ease;transition-delay:0s;transition-behavior:normal}', 'a{outline-width:1px;outline-style:solid;outline-color:red}',
  'a{text-decoration-line:underline;text-decoration-style:solid;text-decoration-color:red;text-decoration-thickness:auto}', 'a{inset-top:1px}', 'a{top:1px;right:1px;bottom:1px;left:1px}', 'a{gap:1px 2px}', 'a{row-gap:1px;column-gap:2px}', 'a{place-content:center start}',
  'a{color:red;color:blue !important;color:green}', 'a{color:red !important;color:blue}', 'a{COLOR:RED;Margin:1PX}', 'a{color : red ! important}', 'a{color:red!IMPORTANT}', 'a{color:red !important !important}', 'a{color:red!}', 'a{color:red;!important}',
  'a{--a:b;--A:c;--a:d}', 'a{--x:  1  2  }', 'a{--x:/*c*/1/*d*/}', 'a{--x:calc( 1px+2px )}', 'a{--x:"a"}', "a{--x:'a'}", 'a{--x:url( a )}', 'a{--x:1 !important;--y:2}', 'a{--x:}', 'a{--x: }', 'a{--:1}', 'a{---x:1}',
  'a{width:var(--x)}', 'a{margin:var(--x)}', 'a{margin:1px var(--x)}', 'a{margin-top:var(--x);margin-right:var(--x);margin-bottom:var(--x);margin-left:var(--x)}', 'a{width:calc(var(--x) + 1px)}', 'a{width:env(safe-area-inset-top)}', 'a{background:var(--x)}', 'a{all:initial}', 'a{width:inherit}', 'a{width:INITIAL}', 'a{width:unset}', 'a{width:revert}', 'a{width:revert-layer}', 'a{margin:inherit}', 'a{margin-top:inherit;margin-right:inherit;margin-bottom:inherit;margin-left:inherit}',
  'a{content:"a"}', "a{content:'a'}", 'a{content:"\\""}', 'a{content:"a\\\nb"}', 'a{content:"\\e9"}', 'a{content:counter(x)}', 'a{content:counters(x, ".")}', 'a{content:attr(x)}', 'a{content:url(x)}', 'a{content:none}', 'a{quotes:"«" "»"}',
  'a{font-family:"a b", c}', 'a{font-family:a b}', 'a{font-family:"a"}', 'a{font-family:serif, "serif"}', 'a{background-image:url(a),url(b)}', "a{background-image:url('a b')}", 'a{background-image:url(a b)}', 'a{cursor:url(a) 1 2, auto}',
  'a{transform:translate(1px)}', 'a{transform:rotate(45DEG)}', 'a{transform:matrix(1,0,0,1,0,0)}', 'a{filter:blur(1px)}', 'a{color:RGB(1,2,3)}', 'a{color:rgba(1,2,3,.5)}', 'a{color:hsl(120 100% 50%)}', 'a{color:#ABCDEF}', 'a{color:#abc}', 'a{color:transparent}', 'a{color:currentColor}',
  'a{width:10PX}', 'a{width:1E3px}', 'a{width:.5px}', 'a{width:+5px}', 'a{width:-0px}', 'a{width:0.0px}', 'a{width:1.10px}', 'a{opacity:.5}', 'a{opacity:50%}', 'a{z-index:+1}', 'a{width:calc(1px + 2px)}', 'a{width:calc(1px + 2%)}',
  'a{margin:0}', 'a{margin:0px}', 'a{margin:auto}', 'a{margin:1px 1px 1px 1px}', 'a{margin:1px 2px 1px 2px}', 'a{margin:1px 2px 3px 2px}', 'a{border-radius:1px 2px 3px 4px}', 'a{border-radius:1px / 2px}', 'a{border-radius:1px 1px 1px 1px / 2px 2px 2px 2px}',
]) cases.push(I(t));
// Third wave: descriptor spelling variants.
for (const d of [
  'src: URL(a.woff2) FORMAT("WOFF2")', 'src:url(a.woff2)format(woff2)', 'src:url(a.woff2) format("woff2"),url(b.woff) format("woff")', 'src : local( "A B" ) , url( c )', 'src:url(a) format(woff2) tech(color-colrv1,palettes)',
  'src:url(a) tech(variations) format(woff2)', 'src:url(a) tech()', 'src:url(a) tech(bogus)', 'src:local()', 'src:local(a b c)', 'src:url()', 'src:url(a),', 'src:,url(a)', 'src:url(a) format("woff2" "woff")', 'src:url(a) format(WOFF)', 'src:url(a) format("collection")',
  'font-display: SWAP', 'font-display:Fallback', 'font-weight:BOLD', 'font-weight: 100  200', 'font-weight:+400', 'font-weight:4e2', 'font-weight:100 200 300', 'font-weight:100,200', 'font-style:OBLIQUE 20DEG', 'font-style:oblique 0deg', 'font-style:oblique -20deg 20deg', 'font-style:oblique 10deg 20deg 30deg', 'font-style:oblique 1turn',
  'font-stretch:50%  100%', 'font-stretch:SEMI-CONDENSED', 'font-stretch:50% 100% 150%', 'font-stretch:-5%', 'font-stretch:100', 'unicode-range:U+0-7F,U+80-FF', 'unicode-range:u+0025', 'unicode-range:U+25-FF;', 'unicode-range:U+7F-0', 'unicode-range:U+110000', 'unicode-range:U+???', 'unicode-range:U+0-7F U+80', 'unicode-range:',
  'font-family:  A  ', 'font-family:"A"', 'font-family:A B C', 'font-family:"A" "B"', 'font-family:inherit', 'font-family:-x', 'font-family:3d', 'font-family:"3d"', 'font-family:"a\\"b"', 'font-feature-settings:"liga" 2', 'font-feature-settings:"liga" off, "kern"', 'font-feature-settings:"abcde"', 'font-feature-settings:"abc"', 'font-feature-settings:"liga" -1', 'font-feature-settings:liga',
  'font-variation-settings:"wght" 400, "wdth" 75.5', 'font-variation-settings:"wght"', 'font-variation-settings:"wght" 400 500', 'size-adjust:100.0%', 'size-adjust:100', 'size-adjust:calc(50% + 50%)', 'ascent-override:0%', 'line-gap-override:NORMAL', 'font-variant:small-caps common-ligatures', 'font-variant:none', 'font-variant:inherit',
]) cases.push(I(ff(d)));
for (const t of ['@font-face{FONT-FAMILY:A;SRC:url(a)}', '@font-face { font-family: A; /* c */ src: url(a) }', '@font-face{font-family:A;;src:url(a)}', '@font-face{font-family:A src:url(a)}', '@FONT-FACE{font-family:A}', '@font-face{font-family:A;src:url(a);font-family:B;src:url(b)}', '@font-face{font-family:A;font-family:bogus!;font-weight:400}']) cases.push(I(t));
// Nested rules and CSSNestedDeclarations.
for (const t of [
  'a{b{opacity:0.5}}', 'a{&:hover{margin-top:5px}}', 'a{color:red;b{z-index:6};width:1px}', 'a{@media screen{color:red}}', 'a{@media screen{b{width:1px}}}', 'a{.b &{height:2px}}',
  'a{> b{top:3px}}', 'a{@supports (a:b){left:4px}}', 'a{@layer x{opacity:0.5}}', 'a{@container (min-width:1px){margin-top:5px}}', 'a{@scope (.b){z-index:6}}',
  'a{@starting-style{color:red}}', 'a{b{c{width:1px}}}', 'a{color:red;&{width:1px}}', 'a{b{}color:red}', 'a{@font-face{}}', 'a{@keyframes x{}}',
  'a{color:red;&:hover{width:1px}height:2px;width:3px}', 'a{& b, & c{height:2px}}', 'a{&{top:3px}}', '@media screen{a{b{left:4px}}}',
  '@media screen{a{opacity:0.5;d{margin-top:5px}g:h}}', 'a{@media (min-width:1px){@media (max-width:2px){z-index:6}}}', 'a{bogus}', 'a{color:red;&}',
]) cases.push(I(t));
// Rule-order constraints and the mutation APIs.
cases.push(['a{}', [['ins', [], '@import url(x.css);', 0]]]);
cases.push(['a{}', [['ins', [], '@import url(x.css);', 1]]]);
cases.push(['@import url(x.css);a{}', [['ins', [], '@import url(y.css);', 1]]]);
cases.push(['@import url(x.css);a{}', [['ins', [], '@import url(y.css);', 2]]]);
cases.push(['@layer a;a{}', [['ins', [], '@import url(y.css);', 1]]]);
cases.push(['@charset "x";a{}', []]);
cases.push(['a{}', [['ins', [], '@namespace x "u";', 0]]]);
cases.push(['a{}', [['ins', [], '@namespace x "u";', 1]]]);
cases.push(['@namespace x "u";', [['ins', [], 'a{}', 0], ['ins', [], '@namespace y "v";', 0], ['ins', [], '@namespace y "v";', 2]]]);
cases.push(['@namespace x "u";a{}', [['del', [], 0]]]);
cases.push(['@namespace x "u";', [['del', [], 0]]]);
cases.push(['@import url(x.css);@namespace x "u";', [['ins', [], '@namespace y "v";', 1]]]);
cases.push(['@media screen{}', [['ins', [0], '@import url(x.css);', 0]]]);
cases.push(['@media screen{}', [['ins', [0], '@namespace x "u";', 0]]]);
cases.push(['@media screen{}', [['ins', [0], '@media print{a{width:1px}}', 0], ['ins', [0], 'a{height:2px}', 1], ['ins', [0], 'a{}', 5]]]);
cases.push(['@media screen{a{}}', [['del', [0], 0], ['del', [0], 0]]]);
cases.push(['@media screen{a{}}', [['ins', [0], '@font-face{}', 0], ['ins', [0], '@keyframes x{}', 0]]]);
cases.push(['a{}b{}c{}', [['del', [], 1], ['del', [], 5], ['ins', [], 'd{}', 2], ['ins', [], 'e{}', 9]]]);
cases.push(['a{}', [['ins', [], '', 0], ['ins', [], 'a{} b{}', 0], ['ins', [], 'a{', 0], ['ins', [], '}', 0], ['ins', [], 'a{}}', 0]]]);
cases.push(['a{}', [['ins', [], '/* c */ b{top:3px}', 0], ['ins', [], 'b{left:4px} /* c */', 0], ['ins', [], '<!-- b{opacity:0.5}', 0]]]);
cases.push(['a{}', [['ins', [], 'b{margin-top:5px}']]]);
cases.push(['a{}', [['ins', [], 'b{z-index:6}', -1]]]);
cases.push(['a{}', [['ins', [], 'b{color:red}', 1.9]]]);
cases.push(['a{color:red}', [['sel', [0], 'b > c'], ['sel', [0], 'b,,c'], ['sel', [0], ''], ['sel', [0], 'b::before'], ['sel', [0], '&']]]);
cases.push(['a{b{width:1px}}', [['sel', [0, 0], '& e'], ['sel', [0, 0], '> f'], ['sel', [0], 'x']]]);
cases.push(['@page{}', [['sel', [0], ':first'], ['sel', [0], 'foo'], ['sel', [0], ':bogus'], ['sel', [0], '']]]);
cases.push(['@keyframes x{from{height:2px}50%{top:3px}}', [['key', [0, 0], '10%'], ['key', [0, 0], 'to'], ['key', [0, 1], 'bogus'], ['key', [0, 1], '10%, 20%'], ['key', [0, 1], '150%']]]);
cases.push(['@keyframes x{from{left:4px}50%{opacity:0.5}}', [['kfa', [0], '25%{margin-top:5px}'], ['kfa', [0], 'bogus{z-index:6}'], ['kfa', [0], 'to{color:red}'], ['kfd', [0], '50%'], ['kfd', [0], '99%'], ['nm', [0], 'y'], ['nm', [0], '']]]);
cases.push(['@keyframes x{from{width:1px}}', [['ins', [0], '25%{height:2px}', 0]]]);
cases.push(['@media screen{}', [['mt', [0], 'print'], ['mt', [0], '(min-width:1px) and (bogus'], ['mt', [0], ''], ['am', [0], 'tv'], ['dm', [0], 'tv'], ['dm', [0], 'nothere']]]);
cases.push(['@media screen, print{}', [['am', [0], 'screen'], ['am', [0], 'bogus bogus'], ['dm', [0], 'SCREEN'], ['dm', [0], 'print']]]);
cases.push(['@media all{}', [['am', [0], '(min-width: 10px)'], ['am', [0], ''], ['dm', [0], '(min-width:10px)']]]);
cases.push(['@import url(a.css) screen;', [['mt', [0], 'print'], ['am', [0], 'tv']]]);
cases.push(['a{color:red;width:1px}', [['prop', [0], 'height', '2px'], ['prop', [0], 'width', '3px', 'important'], ['prop', [0], 'color', '', ''], ['prop', [0], 'bogus', '1'], ['prop', [0], 'margin', '1px 2px'], ['prop', [0], 'margin-top', '9px', 'IMPORTANT'], ['prop', [0], 'margin-top', '9px', 'bogus']]]);
cases.push(['a{color:red;width:1px;margin:1px}', [['rm', [0], 'color'], ['rm', [0], 'margin-top'], ['rm', [0], 'nothing'], ['rm', [0], 'WIDTH']]]);
cases.push(['a{color:red}', [['ct', [0], 'width:1px;height:2px'], ['ct', [0], 'bogus'], ['ct', [0], ''], ['ct', [0], 'color:red}']]]);
cases.push(['a{--x:1}', [['prop', [0], '--y', ' 2 ; 3'], ['prop', [0], '--z', ''], ['prop', [0], '--X', '4'], ['prop', [0], '--x', 'bogus!important']]]);
cases.push(['a{color:red}', [['prop', [0], 'color', 'var(--x)'], ['prop', [0], 'margin', 'var(--y)'], ['prop', [0], 'color', 'inherit'], ['prop', [0], 'all', 'initial']]]);
cases.push(['@page{margin:1px}', [['prop', [0], 'margin', '2px'], ['ins', [0], '@top-left{content:"a"}', 0], ['ins', [0], '@top-bogus{content:"a"}', 0], ['ins', [0], 'a{}', 0]]]);
cases.push(['@font-face{font-family:x}', [['ins', [0], 'a{}', 0]]]);
cases.push(['@layer a;@layer b{}', [['ins', [], '@layer c;', 1], ['del', [], 0]]]);
cases.push(['@scope (.a){b{top:3px}}', [['ins', [0], 'e{left:4px}', 0], ['del', [0], 1]]]);
cases.push(['@function --f(){result:1}', [['ins', [0], '@media screen{result:2}', 0], ['ins', [0], 'a{opacity:0.5}', 0], ['ins', [0], '--x:1', 0]]]);
cases.push(['@supports (a:b){c{margin-top:5px}}', [['ins', [0], '@supports (f:g){}', 1], ['del', [0], 0]]]);
cases.push(['@container (min-width:1px){c{z-index:6}}', [['ins', [0], '@container (max-width:1px){}', 1]]]);
cases.push(['a{color:red}', [['ins', [0], 'd{width:1px}', 0], ['ins', [0], '@media screen{height:2px}', 1], ['ins', [0], 'i:j', 0], ['ins', [0], '@import url(x);', 0]]]);
cases.push(['a{b{top:3px}e:f}', [['del', [0], 0], ['del', [0], 0], ['del', [0], 0]]]);
cases.push(['a{color:red}b{color:blue}', [['sel', [1], 'a'], ['del', [], 0]]]);
// Fourth wave: declaration, selector, key and media mutation variants.
const P = (setup, ...ops) => cases.push([setup, ops.map((o) => [o[0], [0], ...o.slice(1)])]);
P('a{color:red}', ['prop', 'color', 'blue', 'IMPORTANT'], ['prop', 'color', 'green', ' important'], ['prop', 'color', 'green', 'important '], ['prop', 'COLOR', 'black'], ['prop', 'color', ' red '], ['prop', 'color', 'red !important'], ['prop', 'color', 'red;'], ['prop', 'color', 'red; width: 1px']);
P('a{margin:1px}', ['prop', 'margin-top', '2px', 'important'], ['prop', 'margin', '3px'], ['rm', 'margin-top'], ['rm', 'margin'], ['rm', 'margin']);
P('a{margin:1px !important}', ['prop', 'margin-top', '2px'], ['prop', 'margin-top', '2px', 'important'], ['rm', 'margin-left']);
P('a{border:1px solid red}', ['prop', 'border-top-color', 'blue'], ['prop', 'border-width', '2px'], ['rm', 'border-style'], ['rm', 'border']);
P('a{color:red;width:1px;height:2px}', ['prop', 'width', '3px'], ['rm', 'color'], ['prop', 'color', 'red'], ['ct', 'height: 1px; height: 2px'], ['ct', '  color:red  ;  '], ['ct', 'color:red;;;width:1px'], ['ct', '/*c*/color:red/*d*/']);
P('a{--a:1}', ['prop', '--a', ' 2 '], ['prop', '--a', ''], ['prop', '--b', 'x y  z'], ['prop', '--c', '{a:b}'], ['prop', '--d', 'red', 'important'], ['rm', '--b'], ['rm', '--B'], ['prop', '--', '1'], ['prop', '--e', 'var(--f)'], ['prop', '--g', '!important']);
P('a{width:1px}', ['prop', 'width', 'calc(1px + 2px)'], ['prop', 'width', 'calc(1px + )'], ['prop', 'width', '1px 2px'], ['prop', 'width', 'auto !important'], ['prop', 'width', 'inherit'], ['prop', 'width', 'var(--x)'], ['prop', 'width', 'INITIAL']);
P('a{color:red}', ['prop', 'colour', 'red'], ['prop', '', 'red'], ['prop', 'float', 'left'], ['prop', 'cssFloat', 'left'], ['prop', '-webkit-appearance', 'none'], ['prop', 'Margin-Top', '1px'], ['prop', 'margin_top', '1px']);
P('a{b:c}', ['sel', 'x, y'], ['sel', 'x,'], ['sel', ' z '], ['sel', 'a::before'], ['sel', ':hover'], ['sel', '*'], ['sel', 'a b > c ~ d + e'], ['sel', '[x=y]'], ['sel', '.a.b#c'], ['sel', 'a:not(b)'], ['sel', 'a:is()'], ['sel', ':where(a,b)'], ['sel', 'a:nth-child( 2n + 1 )']);
P('a{color:red}', ['sel', '@media'], ['sel', 'a{}'], ['sel', 'a;b'], ['sel', '/*c*/ b /*d*/'], ['sel', 'b\\ c'], ['sel', '#1'], ['sel', '.1a'], ['sel', 'svg|a'], ['sel', '|a'], ['sel', '*|*'], ['sel', 'a|'], ['sel', ':is(:hover)']);
cases.push(['@keyframes x{from{color:red}50%{color:blue}}', ['0%', ' 25% ', 'FROM, TO', 'from,to,50%', '0.5%', '-1%', '101%', '50', 'cover 10%', 'cover', '10%,', ',10%', ''].map((k) => ['key', [0, 0], k])]);
P('@keyframes x{from{color:red}50%{color:blue}}', ['kfa', '25%{color:green}'], ['kfa', '25%{color:green}'], ['kfa', 'from{color:red}'], ['kfa', '10%,20%{color:green}'], ['kfa', '10%{}'], ['kfa', '10%{color:green} 20%{color:blue}'], ['kfa', '@media print{}'], ['kfa', ''], ['kfd', '25%'], ['kfd', '0%'], ['kfd', 'from'], ['kfd', 'bogus'], ['kfd', '']);
P('@keyframes x{from{color:red}to{color:blue}}', ['nm', 'y z'], ['nm', 'a b'], ['nm', 'none'], ['nm', 'inherit'], ['nm', '1'], ['nm', '"s"'], ['nm', '\\31 a'], ['nm', 'A']);
P('@media screen{a{color:red}}', ['mt', 'print and (color)'], ['mt', 'not (color), only print'], ['mt', '(min-width: 1px'], ['mt', 'screen,'], ['mt', ',screen'], ['mt', 'SCREEN AND (MIN-WIDTH: 1PX)'], ['mt', '  '], ['mt', 'foo bar'], ['mt', '(foo)'], ['mt', 'all'], ['mt', 'not all'], ['mt', 'only all']);
P('@media screen, print{}', ['am', 'tv'], ['am', 'TV'], ['am', ' tv '], ['am', '(color)'], ['am', 'not tv'], ['am', 'foo bar'], ['dm', 'TV'], ['dm', 'not tv'], ['dm', '(COLOR)'], ['dm', 'screen'], ['dm', 'bogus bogus'], ['dm', '']);
P('@import url(a.css) screen;', ['mt', ''], ['am', 'print'], ['dm', 'print']);
P('@page{margin:1px}', ['sel', ':first'], ['sel', ':left'], ['sel', ':right'], ['sel', ':blank'], ['sel', 'name'], ['sel', 'name:first'], ['sel', ' :first '], ['sel', ':first, :left'], ['sel', ''], ['prop', 'margin', '2px'], ['prop', 'size', 'A4'], ['prop', 'size', 'bogus']);
P('@page{@top-left{content:"a"}}', ['prop', 'content', '"b"']);
P('@keyframes x{from{color:red}}', ['prop', 'color', 'blue'], ['prop', 'width', '1px', 'important'], ['rm', 'color'], ['ct', 'width: 2px; width: 3px']);
P('@position-try --x{top:1px}', ['ins', '@media print{}', 0]);
P('@layer a{b{color:red}}', ['ins', 'c{color:blue}', 0], ['ins', '@layer d{}', 1], ['ins', '@layer d;', 0], ['ins', '@import url(x);', 0], ['del', 5], ['del', 0]);
P('@supports (display:grid){a{color:red}}', ['ins', 'b{color:blue}', 1], ['ins', '@font-face{font-family:x}', 0], ['del', 1], ['del', 0], ['del', 0]);
P('@scope (.a){b{color:red}}', ['ins', '& c{color:blue}', 0], ['ins', ':scope d{color:green}', 0]);
P('a{b{color:red}}', ['ins', 'c{color:blue}', 1], ['ins', '& d{color:blue}', 0], ['ins', '@media print{color:red}', 0], ['ins', 'color:red', 0], ['ins', '', 0], ['ins', '}', 0], ['ins', 'a{', 0], ['del', 1], ['del', 2], ['del', 0]);
P('a{color:red;b{color:blue}width:1px}', ['ins', 'e{color:green}', 3], ['del', 1], ['del', 1], ['del', 0]);
P('@container (width>1px){a{color:red}}', ['ins', 'b{color:blue}', 0], ['ins', '@media print{c{color:red}}', 2]);
P('@starting-style{a{opacity:0}}', ['ins', 'b{opacity:1}', 1], ['del', 0]);
P('@function --f(){result:1}', ['ins', 'a{color:red}', 0], ['ins', '@media print{a{color:red}}', 1], ['del', 0], ['del', 5]);
P('@font-face{font-family:A}', ['prop', 'src', 'url(a)'], ['rm', 'font-family'], ['ct', 'font-family: B; src: url(c)']);
P('@counter-style x{system:cyclic;symbols:a b}', ['prop', 'suffix', '". "'], ['prop', 'symbols', 'c'], ['rm', 'system']);
P('@property --x{syntax:"<length>";inherits:false;initial-value:0px}', ['prop', 'inherits', 'true'], ['prop', 'initial-value', '1px']);
// Output: one JSON array per line.
return cases.map(([s, ops]) => JSON.stringify(run(s, ops))).join('\n');

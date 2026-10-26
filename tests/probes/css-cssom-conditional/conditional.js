// css-cssom-conditional: Chrome's answers for media queries (matchMedia(q).media / .matches in a 1280x720 headless
// page), CSS.supports(condition) and @container evaluation against a real container. One tab-separated row per case.
const out = { media: [], supports: [], container: [] };
const mq = [
  'screen', 'print', 'all', 'not all', 'not screen', 'only screen', 'not print', 'tv', 'screen, print', 'print, screen', '', 'bogus', 'only', 'not', 'and', 'screen and', 'screen and (min-width:100px)',
  '(min-width:100px)', '(min-width: 1281px)', '(max-width: 1280px)', '(width: 1280px)', '(width = 1280px)', '(width > 1279px)', '(width >= 1280px)', '(1279px < width)', '(1279px < width < 1281px)', '(1280px <= width <= 1280px)',
  '(1281px > width >= 1280px)', '(width < 1px) or (width > 100px)', '(min-height: 720px)', '(height: 720px)', '(min-aspect-ratio: 16/9)', '(aspect-ratio: 16/9)', '(aspect-ratio: 16 / 9)', '(aspect-ratio > 1)', '(min-aspect-ratio: 1/1)',
  '(orientation: landscape)', '(orientation: portrait)', '(orientation)', '(resolution: 1dppx)', '(min-resolution: 2dppx)', '(min-resolution: 96dpi)', '(resolution: 96dpi)', '(resolution >= 1x)', '(-webkit-device-pixel-ratio: 1)', '(-webkit-min-device-pixel-ratio: 2)',
  '(device-width: 1280px)', '(min-device-width: 1px)', '(device-height: 720px)', '(device-aspect-ratio: 16/9)', '(color)', '(min-color: 1)', '(color: 8)', '(color-index)', '(min-color-index: 1)', '(monochrome)', '(min-monochrome: 1)', '(color-gamut: srgb)', '(color-gamut: p3)',
  '(dynamic-range: standard)', '(dynamic-range: high)', '(video-dynamic-range: standard)', '(display-mode: browser)', '(display-mode: fullscreen)', '(forced-colors: none)', '(forced-colors: active)', '(forced-colors)', '(hover)', '(hover: hover)', '(hover: none)', '(any-hover: hover)',
  '(pointer: fine)', '(pointer: coarse)', '(pointer)', '(any-pointer: fine)', '(prefers-color-scheme: light)', '(prefers-color-scheme: dark)', '(prefers-contrast: no-preference)', '(prefers-contrast: more)', '(prefers-contrast)', '(prefers-reduced-motion: no-preference)',
  '(prefers-reduced-motion: reduce)', '(prefers-reduced-motion)', '(prefers-reduced-transparency: no-preference)', '(prefers-reduced-transparency)', '(prefers-reduced-data: no-preference)', '(prefers-reduced-data)', '(inverted-colors: none)', '(inverted-colors: inverted)', '(scripting: enabled)', '(scripting: none)', '(scripting)',
  '(update: fast)', '(update: slow)', '(update)', '(overflow-block: scroll)', '(overflow-inline: scroll)', '(overflow-block: paged)', '(grid)', '(grid: 0)', '(scan: progressive)', '(scan)', '(-webkit-transform-3d)', '(-webkit-transform-3d: 1)', '(-webkit-animation)', '(-webkit-transition)',
  '(unknown)', '(unknown: 1)', '(min-unknown: 1)', '(min-width)', '(min-width: )', '(min-width: bogus)', '(min-width: 100)', '(min-width: 0)', '(min-width: -1px)', '(min-width: 1em)', '(min-width: 80em)', '(min-width: 81em)', '(min-width: 1vw)', '(min-width: calc(100px + 100px))', '(width: calc(1280px))',
  '(width > 100)', '(height >= 0)', '(width: 1280.0px)', '(min-width: 1e3px)', '(color) and (monochrome)', '(color) or (monochrome)', 'not (color)', '(not (color))', 'not ((color) and (monochrome))', '(color) and (monochrome) or (hover)', '(color) and ((monochrome) or (hover))', 'not (color) and (hover)',
  'screen and (not (color))', 'screen and (color) or (hover)', 'screen and not (color)', 'not screen and (color)', 'only screen and (color)', 'only (color)', 'all and (color)', 'ALL AND (COLOR)', 'Screen And (Min-Width: 100PX)', 'screen,', ', screen', 'screen,,print', '(color),(monochrome)',
  '(min-width: 100px) and (max-width: 2000px)', '(min-width: 100px) and (max-width: 200px)', '(min-width:100px)and(max-width:2000px)', '(min-width:100px) and(max-width:2000px)', 'screen and(min-width:100px)', 'foo(bar)', 'screen and foo(bar)', '(foo bar)', '(width: 1280px) and foo(bar)', 'not foo(bar)',
  'layer', 'screen and layer', '(width: 1280px', '(width: 1280px) and (height: 720px', 'screen and (min-width: 100px', '@media', 'screen { }', '(width <= 1280px) and (height >= 700px)', '(width <= 1280px <= 2000px)', '(100px <= width >= 10px)', '(1px < width = 2px)', '(width < height)', '(100px)', '100px', '(400px <= width)', '400px <= width',
  '(prefers-color-scheme)', '(prefers-color-scheme: bogus)', '(display-mode: standalone) or (display-mode: browser)', '(device-width >= 1280px)', '(min-device-pixel-ratio: 1)', '(max-resolution: 1dppx)', '(resolution: 0)', '(resolution: infinite)', '(min-resolution: 0dppx)', '(max-aspect-ratio: 0)', '(aspect-ratio: 0/0)', '(aspect-ratio: 1/0)',
  '(aspect-ratio: 1.5)', '(aspect-ratio: 16/ 9)', '(aspect-ratio:16/9)', '(aspect-ratio: -1/2)', '(aspect-ratio: 16.0/9.0)', '(foo:bar)', '(foo :  bar)', '(foo)', '( foo )', '(FOO: bar)', '(foo: bar', '(foo', 'screen and (foo', 'screen and (foo:bar', '(width:1280px', '( width : 1280px', '(min-width: 1', '(min-width:', '(color) and (foo:bar)', 'not (foo:bar)',
  '(-webkit-min-device-pixel-ratio: 1)', '(-webkit-max-device-pixel-ratio: 0.5)', '(-webkit-min-device-pixel-ratio)', '(min--webkit-device-pixel-ratio: 1)', '(max-color: 4)', '(min-monochrome: 0)', '(max-width: 1280px) and (min-width:', '(width: 1280px) , (',
  '(width: .5e3px)', '(min-width: 1PX)', '(min-width: 1Q)', '(min-width: 1in)', '(min-width: 96px) and (max-width: 1cm)',
];
const seen = new Set();
for (const q of mq) {
  if (seen.has(q)) continue;
  seen.add(q);
  const m = matchMedia(q);
  out.media.push(JSON.stringify([q, m.media, m.matches]));
}
const sq = [
  '(display: grid)', '(display:grid)', '( display : grid )', 'display: grid', '(display: bogus)', '(bogus: 1)', 'not (display: grid)', 'not (bogus: 1)', '(display: grid) and (color: red)', '(display: grid) and (bogus: 1)', '(display: grid) or (bogus: 1)', '(bogus: 1) or (display: grid)',
  '(display: grid) and (color: red) or (width: 1px)', '((display: grid) and (color: red)) or (width: 1px)', 'not ((display: grid) and (bogus: 1))', 'selector(a)', 'selector(a > b)', 'selector(a b)', 'selector(:hover)', 'selector(::before)', 'selector(:bogus)', 'selector(::bogus)', 'selector(a,)', 'selector()', 'selector(a, b)',
  'selector(:is(a, b))', 'selector(:has(a))', 'selector(:nth-child(2n+1))', 'selector(:nth-child(2n+1 of a))', 'selector(a:not(b))', 'selector(&)', 'selector(a &)', 'selector(> a)', 'selector(a ~ b)', 'selector(a + b)', 'selector(a || b)', 'selector(*|a)', 'selector(ns|a)', 'selector([a=b])', 'selector([a=b i])', 'selector(a::before:hover)',
  'selector(a:hover::before)', 'selector(::part(x))', 'selector(::slotted(a))', 'selector(:host)', 'selector(:host(a))', 'selector(:dir(rtl))', 'selector(:lang(en))', 'selector(:focus-visible)', 'selector(:popover-open)', 'selector(:state(x))', 'selector(::highlight(x))', 'selector(::view-transition)', 'selector(:-webkit-any(a))',
  'selector(::-webkit-scrollbar)', 'selector(:-internal-whatever)', 'selector(::selection)', 'selector(::marker)', 'selector(::first-line)', 'selector(::scroll-marker)', 'selector(::column)', 'selector(::checkmark)', 'selector(::picker(select))', 'selector(:open)', 'selector(:user-valid)', 'selector(:target-current)', 'selector(::target-text)',
  'font-tech(color-colrv1)', 'font-tech(color-colrv0)', 'font-tech(variations)', 'font-tech(features-opentype)', 'font-tech(features-aat)', 'font-tech(features-graphite)', 'font-tech(palettes)', 'font-tech(incremental)', 'font-tech(color-svg)', 'font-tech(color-sbix)', 'font-tech(color-cbdt)', 'font-tech(bogus)', 'font-tech()', 'font-tech(variations, palettes)', 'font-tech("variations")',
  'font-format(woff2)', 'font-format(woff)', 'font-format(truetype)', 'font-format(opentype)', 'font-format(collection)', 'font-format(embedded-opentype)', 'font-format(svg)', 'font-format(bogus)', 'font-format("woff2")', 'font-format(woff2, woff)', 'font-format()',
  'blink-feature(x)', 'blink-feature(CSSAnchorPositioning)', 'bogus(x)', 'bogus()', '(bogus', '(display: grid', 'display: grid)', '', '()', '( )', 'not', 'and', '(display: grid) and', '(display: grid) and and (display: grid)', '(display: grid)and(display: grid)', '(display: grid) and(display: grid)', '(display: grid)  and  (display: grid)',
  'not (display: grid) and (display: grid)', '(display: grid) not (display: grid)', '(--x: 1)', '(--x: )', '(--x:)', '(--x: {})', '(color: red !important)', '(color: red;)', '(color: red; width: 1px)', '(width: calc(1px + 2px))', '(width: calc())', '(width: var(--x))', '(width: inherit)', '(color: #fff)', '(color: #ff)', '(COLOR: RED)', '(display: GRID)',
  '(margin: 1px 2px 3px 4px 5px)', '(font-family: x y)', '(background: url(x))', '(content: "a")', '(width: 1px !important)', '(-webkit-appearance: none)', '(appearance: none)', '(-webkit-box-flex: 1)', '(-internal-whatever: 1)', '(anchor-name: --a)', '(position-area: top)', '(field-sizing: content)', '(interpolate-size: allow-keywords)', '(corner-shape: round)',
  '(text-box: trim-both)', '(masonry-auto-tracks: 1)', '(grid-template-rows: masonry)', '(zoom: 2)', '(-webkit-line-clamp: 2)', '(animation-timeline: scroll())', '(scroll-target-group: auto)', '(caret-animation: auto)', '(reading-flow: normal)', '(contain-intrinsic-size: auto 1px)', '(text-wrap: balance)', '(text-wrap-mode: nowrap)', '(font-size-adjust: from-font)',
  '(hyphenate-limit-chars: auto)', '(overflow: clip)', '(overlay: auto)', '(view-transition-name: x)', '(translate: 1px)', '(rotate: 1deg)', '(offset-path: ray(0deg))', '(math-depth: 1)', '(initial-letter: 2)', '(color-scheme: dark)', '(accent-color: red)', '(text-decoration-inset: 1px)', '(stroke-linecap: round)', '(mask-type: alpha)', '(-webkit-text-fill-color: red)',
  '(display:grid) and (selector(a))', 'selector(a) and selector(b)', 'selector(a) or (bogus: 1)', 'not selector(a)', 'not font-tech(variations)', 'font-tech(variations) and font-format(woff2)', 'font-tech(variations) and (display: grid)',
];
for (const q of sq) out.supports.push(JSON.stringify([q, CSS.supports(q)]));
for (const [p, v] of [['display', 'grid'], ['display', 'bogus'], ['bogus', 'grid'], ['--x', '1'], ['--x', ''], ['color', 'red !important'], ['color', 'red;'], ['COLOR', 'red'], ['width', 'calc(1px + 2px)'], ['width', 'var(--x)'], ['', 'grid'], ['display', ''], ['display', 'grid '], [' display', 'grid']])
  out.supports.push(JSON.stringify([p + '||' + v, CSS.supports(p, v)]));

// Containers: each case builds <div container><div target></div></div> and reads a custom property set by the rule.
const host = document.createElement('div');
document.body.appendChild(host);
const cases = [
  ['(min-width: 300px)', 300, 200, ''], ['(min-width: 301px)', 300, 200, ''], ['(max-width: 300px)', 300, 200, ''], ['(width: 300px)', 300, 200, ''], ['(width = 300px)', 300, 200, ''], ['(width > 299px)', 300, 200, ''], ['(width >= 301px)', 300, 200, ''],
  ['(height: 200px)', 300, 200, ''], ['(min-height: 201px)', 300, 200, ''], ['(200px < height < 300px)', 300, 250, ''], ['(inline-size > 100px)', 300, 200, ''], ['(block-size > 100px)', 300, 200, ''], ['(inline-size > 100px)', 300, 200, 'writing-mode: vertical-rl'],
  ['(block-size > 250px)', 300, 200, 'writing-mode: vertical-rl'], ['(width > 250px) and (height > 150px)', 300, 200, ''], ['(width > 250px) and (height > 250px)', 300, 200, ''], ['(width > 250px) or (height > 250px)', 300, 200, ''], ['not (width > 250px)', 300, 200, ''], ['not (width > 350px)', 300, 200, ''],
  ['(aspect-ratio > 1)', 300, 200, ''], ['(aspect-ratio: 3/2)', 300, 200, ''], ['(aspect-ratio < 1)', 300, 200, ''], ['(min-aspect-ratio: 3/2)', 300, 200, ''], ['(orientation: landscape)', 300, 200, ''], ['(orientation: portrait)', 300, 200, ''], ['(orientation: portrait)', 200, 300, ''], ['(orientation: landscape)', 200, 200, ''],
  ['(min-width: 10em)', 160, 200, ''], ['(min-width: 10em)', 159, 200, ''], ['(min-width: 10em)', 200, 200, 'font-size: 10px'], ['(min-width: 10rem)', 160, 200, 'font-size: 20px'], ['(min-width: 10ch)', 100, 200, ''], ['(min-width: 50vw)', 640, 200, ''], ['(min-width: 50vw)', 639, 200, ''],
  ['(width)', 300, 200, ''], ['(height)', 300, 200, ''], ['(width: 0)', 0, 200, ''], ['(unknown)', 300, 200, ''], ['(unknown: 1)', 300, 200, ''], ['not (unknown: 1)', 300, 200, ''], ['(color)', 300, 200, ''], ['(hover)', 300, 200, ''], ['(prefers-color-scheme: light)', 300, 200, ''],
  ['style(--x: 1)', 300, 200, '--x: 1'], ['style(--x: 2)', 300, 200, '--x: 1'], ['style(--x: 1)', 300, 200, ''], ['style(--x)', 300, 200, '--x: 1'], ['style(--x)', 300, 200, ''], ['style(--x: 0)', 300, 200, '--x: 0'], ['style(--x:1)', 300, 200, '--x: 1'], ['style(--x: 1 )', 300, 200, '--x:1'], ['style(--x: a b)', 300, 200, '--x: a  b'],
  ['style(--x: 1) and style(--y: 2)', 300, 200, '--x: 1; --y: 2'], ['style(--x: 1) and style(--y: 3)', 300, 200, '--x: 1; --y: 2'], ['style(--x: 1) or style(--y: 3)', 300, 200, '--x: 1; --y: 2'], ['not style(--x: 1)', 300, 200, '--x: 1'], ['not style(--x: 2)', 300, 200, '--x: 1'], ['style(not (--x: 1))', 300, 200, '--x: 1'],
  ['style((--x: 1) and (--y: 2))', 300, 200, '--x: 1; --y: 2'], ['style((--x: 1) or (--y: 3))', 300, 200, '--x: 1; --y: 2'], ['style(color: red)', 300, 200, 'color: red'], ['style(color: blue)', 300, 200, 'color: red'], ['style(color: rgb(255, 0, 0))', 300, 200, 'color: red'], ['style(display: block)', 300, 200, ''], ['style(--x: initial)', 300, 200, '--x: 1'],
  ['style(--x: 1) and (width > 100px)', 300, 200, '--x: 1'], ['style(--x: 1) and (width > 400px)', 300, 200, '--x: 1'], ['style(--x: 1 !important)', 300, 200, '--x: 1'], ['style(--x: 1; --y: 2)', 300, 200, '--x: 1; --y: 2'], ['style()', 300, 200, ''], ['style(1)', 300, 200, ''], ['style(--x: calc(1 + 1))', 300, 200, '--x: 2'], ['style(--x: var(--y))', 300, 200, '--y: 3; --x: 3'],
  ['scroll-state(scrollable: bottom)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: top)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: y)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: x)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: block)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: inline)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: none)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: left)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: right)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: bottom)', 100, 100, 'overflow: hidden; container-type: scroll-state'], ['scroll-state(scrollable: block)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'],
  ['scroll-state(scrollable: inline)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'], ['scroll-state(scrollable: bottom) and scroll-state(scrollable: y)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['not scroll-state(scrollable: top)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(stuck: top)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(stuck: none)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(snapped: none)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(snapped: x)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrolled: none)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(bogus: x)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable: bogus)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['scroll-state(scrollable)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: block-start)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: block-end)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: inline-start)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: inline-end)', 100, 100, 'overflow: auto; container-type: scroll-state'],
  ['scroll-state(scrollable: block-start)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'],
  ['scroll-state(scrollable: block-end)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'],
  ['scroll-state(scrollable: inline-start)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'],
  ['scroll-state(scrollable: inline-end)', 100, 100, 'overflow: auto; container-type: scroll-state; writing-mode: vertical-rl'],
  ['scroll-state(stuck: block-start)', 100, 100, 'overflow: auto; container-type: scroll-state'], ['(width > 50px)', 100, 100, 'container-type: scroll-state'], ['(width > 50px)', 100, 100, 'container-type: size'], ['(width > 50px)', 100, 100, 'container-type: inline-size'], ['(height > 50px)', 100, 100, 'container-type: inline-size'], ['(width > 50px) and (height > 50px)', 100, 100, 'container-type: inline-size'],
  ['not (height > 50px)', 100, 100, 'container-type: inline-size'], ['(inline-size > 50px)', 100, 100, 'container-type: inline-size'], ['(block-size > 50px)', 100, 100, 'container-type: inline-size'], ['(inline-size > 50px)', 100, 100, 'container-type: inline-size; writing-mode: vertical-rl'], ['(width > 50px)', 100, 100, 'container-type: inline-size; writing-mode: vertical-rl'],
  ['(aspect-ratio > 0)', 100, 100, 'container-type: inline-size'], ['(orientation: landscape)', 100, 100, 'container-type: inline-size'],
];
const makeRow = async (query, w, h, extra) => {
  host.innerHTML = '';
  const c = document.createElement('div');
  const sizeType = /container-type/.test(extra) ? '' : 'container-type: size;';
  c.setAttribute('style', 'box-sizing: border-box; width:' + w + 'px; height:' + h + 'px; ' + sizeType + ' container-name: cq; ' + extra);
  const inner = document.createElement('div');
  inner.style.cssText = 'width: 1000px; height: 1000px';
  const target = document.createElement('div');
  c.appendChild(inner); c.appendChild(target);
  const st = document.createElement('style');
  st.textContent = '@container ' + query + ' { .t { --hit: yes } }';
  host.appendChild(st); host.appendChild(c);
  target.className = 't';
  if (!/scrollable|stuck|snapped|scrolled/.test(query)) { inner.style.cssText = ''; }
  await new Promise(r => requestAnimationFrame(r));
  const v = getComputedStyle(target).getPropertyValue('--hit').trim();
  return JSON.stringify([query, w, h, extra, v === 'yes', st.sheet.cssRules.length && st.sheet.cssRules[0].cssText]);
};
for (const [q, w, h, e] of cases) out.container.push(await makeRow(q, w, h, e));
// Stuck: a sticky scroll-state container inside a scroller.
for (const [q, top] of [['scroll-state(stuck: top)', 0], ['scroll-state(stuck: top)', 50], ['scroll-state(stuck: bottom)', 50], ['scroll-state(stuck: none)', 0], ['scroll-state(stuck: none)', 50], ['scroll-state(scrolled: none)', 50]]) {
  host.innerHTML = '';
  const sc = document.createElement('div');
  sc.style.cssText = 'overflow: auto; width: 100px; height: 100px';
  const filler = document.createElement('div'); filler.style.cssText = 'height: 20px';
  const stick = document.createElement('div');
  stick.style.cssText = 'position: sticky; top: 0; height: 10px; container-type: scroll-state';
  const target = document.createElement('div'); target.className = 't'; stick.appendChild(target);
  const tail = document.createElement('div'); tail.style.cssText = 'height: 500px';
  sc.append(filler, stick, tail);
  const st = document.createElement('style'); st.textContent = '@container ' + q + ' { .t { --hit: yes } }';
  host.append(st, sc);
  sc.scrollTop = top;
  await new Promise(r => requestAnimationFrame(r)); await new Promise(r => requestAnimationFrame(r));
  out.container.push(JSON.stringify([q, 'sticky', top, '', getComputedStyle(target).getPropertyValue('--hit').trim() === 'yes', '']));
}
return Object.fromEntries(Object.entries(out).map(([k, v]) => [k, v.join('\n')]));

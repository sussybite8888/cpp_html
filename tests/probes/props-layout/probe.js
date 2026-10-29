// props-layout: Chrome's parse acceptance, specified-value serialization and computed value (getComputedStyle on an
// element that is not a grid container, so track lists are the computed value, not the used one) for the layout
// property group (flex, grid, alignment, gaps, multicol, break, tables, lists, counters, content, quotes, anchors,
// containers, page, legacy -webkit-box-*). One row per input, tab-separated:
//   property, value, CSS.supports(property, value), el.style.getPropertyValue(property) after setProperty,
//   getComputedStyle(el).getPropertyValue(property) (`content` is read from #t::before through a style rule).
// The C++ test (src/style/test/props_layout_test.cpp) replays the rows and requires >= 98% exact matches.
const el = document.getElementById('t');
const sheet = document.getElementById('s');
const cases = [];
function P(prop, values) { for (const v of values) cases.push([prop, v]); }
const wide = ['initial', 'inherit', 'unset', 'revert'];

// --- Flexbox (CSS Flexbox 1 §5-§7) ---
P('flex-direction', ['row', 'row-reverse', 'column', 'column-reverse', 'ROW', 'none', 'auto', 'row column', '1']);
P('flex-wrap', ['nowrap', 'wrap', 'wrap-reverse', 'nowrap wrap', 'reverse', '-webkit-nowrap']);
P('flex-flow', ['row', 'column wrap', 'wrap column', 'wrap', 'row nowrap', 'wrap-reverse column-reverse', 'column column', 'wrap wrap', 'row-reverse wrap-reverse', '', 'none', 'initial']);
P('flex-grow', ['0', '1', '2.5', '0.0001', '-1', '1e2', '1px', 'auto', '10%', 'calc(1 + 1)', 'calc(1px)', '+3']);
P('flex-shrink', ['1', '0', '3.5', '-0.1', 'calc(2*3)', '1%']);
P('flex-basis', ['auto', 'content', '0', '0px', '10px', '10%', '1em', 'calc(10% + 5px)', 'min-content', 'max-content', 'fit-content', 'stretch', 'fit-content(20px)', '-5px', 'none', '1', 'calc(1em + 2px)', '-webkit-fill-available', '-moz-available', 'calc-size(auto, size + 5px)']);
P('flex', ['1', 'auto', 'none', 'initial', '0', '1 2', '1 2 3px', '1 2 3%', '1 1 0', '1 1 0px', '0 0 auto', '0 0 content', '1 10px', '10px', '10px 1', '10px 1 2', '1 2 10px', '2 content', 'content', '1 1 auto', '1.5', '0.5 0.5', '1 0 0%', '1 -1', '-1', 'auto 1', 'auto 1 2', '1 auto 2', '1 2 auto', '1 2 3', '1 2 3 4', '1em', 'calc(1)', 'calc(1px)', '1 calc(1px)', 'min-content', '0 0 min-content', '1 1 fit-content', 'max-content 1 1', '', 'none 1', 'inherit', 'unset', '1 1 -5px', 'stretch', '0px 0', '5 5 5px']);
P('order', ['0', '1', '-1', '10', '1.5', '2147483647', '-2147483648', '99999999999', 'calc(1.4)', 'calc(1.5 + 1)', 'first', '1px', '+2', '1e1']);

// --- Legacy -webkit-box (Blink) ---
P('-webkit-box-orient', ['horizontal', 'vertical', 'inline-axis', 'block-axis', 'row', '']);
P('-webkit-box-pack', ['start', 'center', 'end', 'justify', 'flex-start', 'baseline']);
P('-webkit-box-align', ['stretch', 'start', 'center', 'end', 'baseline', 'flex-start', 'auto']);
P('-webkit-box-direction', ['normal', 'reverse', 'row']);
P('-webkit-box-flex', ['0', '1', '2.5', '-1', '1px', 'auto']);
P('-webkit-box-ordinal-group', ['1', '2', '0', '-1', '10', '1.5']);
P('-webkit-box-lines', ['single', 'multiple', 'wrap']);
P('-webkit-flex', ['1', '1 1 auto']);
P('-webkit-flex-direction', ['column']);
P('-webkit-order', ['3']);
P('-webkit-align-items', ['center']);
P('-webkit-justify-content', ['center']);
P('-webkit-align-content', ['center']);
P('-webkit-align-self', ['center']);
P('-webkit-flex-wrap', ['wrap']);
P('-webkit-flex-flow', ['row wrap']);
P('-webkit-flex-grow', ['2']);
P('-webkit-flex-shrink', ['2']);
P('-webkit-flex-basis', ['10px']);

// --- Box alignment (CSS Box Alignment 3) ---
const contentVals = ['normal', 'stretch', 'center', 'start', 'end', 'flex-start', 'flex-end', 'left', 'right', 'space-between', 'space-around', 'space-evenly',
  'baseline', 'first baseline', 'last baseline', 'safe center', 'unsafe center', 'safe start', 'unsafe flex-end', 'safe left', 'unsafe right',
  'first baseline start', 'baseline center', 'safe', 'unsafe', 'center safe', 'safe baseline', 'safe space-between', 'unsafe stretch', 'safe normal',
  'self-start', 'self-end', 'auto', 'legacy', 'anchor-center', 'last baseline safe', 'CENTER', 'Safe Center', 'center center', 'first last baseline',
  'space-between center', 'last', 'first', '10px', 'none', 'revert-layer', 'initial'];
P('align-content', contentVals);
P('justify-content', contentVals);
const selfVals = ['auto', 'normal', 'stretch', 'center', 'start', 'end', 'self-start', 'self-end', 'flex-start', 'flex-end', 'left', 'right', 'baseline',
  'first baseline', 'last baseline', 'safe center', 'unsafe center', 'safe end', 'unsafe self-start', 'safe left', 'anchor-center', 'space-between', 'legacy',
  'safe auto', 'safe baseline', 'last baseline center', 'center safe', 'safe unsafe center', 'revert', 'first', '5%', 'unset'];
P('align-self', selfVals);
P('justify-self', selfVals);
const itemsVals = ['normal', 'stretch', 'center', 'start', 'end', 'self-start', 'self-end', 'flex-start', 'flex-end', 'left', 'right', 'baseline',
  'first baseline', 'last baseline', 'safe center', 'unsafe center', 'legacy', 'legacy left', 'legacy right', 'legacy center', 'left legacy', 'center legacy',
  'LEGACY', 'anchor-center', 'auto', 'space-between', 'safe flex-start', 'legacy start', 'legacy legacy', 'last baseline safe', 'initial', 'inherit'];
P('align-items', itemsVals);
P('justify-items', itemsVals);
P('place-content', ['center', 'start end', 'normal', 'space-between center', 'safe center', 'safe center unsafe end', 'baseline', 'first baseline', 'last baseline start',
  'center center', 'stretch', 'left', 'left right', 'start left', 'end right', 'normal normal', 'center normal', 'normal center', 'space-around', 'auto', 'legacy',
  'start safe end', 'unsafe', '10px', 'initial', 'revert']);
P('place-items', ['center', 'start end', 'normal', 'stretch center', 'baseline', 'last baseline', 'first baseline start', 'safe center', 'legacy', 'center legacy', 'legacy center',
  'legacy left', 'end legacy', 'auto', 'normal normal', 'center center', 'start / end', 'left right', 'anchor-center', 'self-start flex-end', 'initial', 'inherit', 'baseline baseline']);
P('place-self', ['auto', 'center', 'start end', 'normal', 'stretch center', 'baseline', 'auto auto', 'auto center', 'center auto', 'safe center', 'last baseline', 'legacy', 'anchor-center',
  'left right', 'self-start self-end', 'flex-start flex-end', 'initial', 'unset', 'center center', 'first baseline', 'baseline start']);

// --- Gaps and multicol (CSS Box Alignment 3 §8, CSS Multicol 1) ---
const gapVals = ['normal', '0', '0px', '10px', '1em', '10%', 'calc(10px + 5%)', '-1px', 'auto', '1', 'calc(1em + 1px)', 'min(10px, 5%)', 'CALC(10px*2)', '1e1px', '+5px', 'inherit', 'thin'];
P('row-gap', gapVals);
P('column-gap', gapVals);
P('gap', ['10px', '10px 20px', 'normal', 'normal 10px', '10px normal', '1em 2em', '10% 5%', '10px 20px 30px', '', '-1px', 'calc(1px) calc(2px)', 'normal normal', '0', '0 0', 'initial', 'inherit', 'unset', '1px /2px', '5px 5px']);
P('grid-row-gap', ['10px', 'normal', '1em']);
P('grid-column-gap', ['10px', 'normal']);
P('grid-gap', ['10px', '10px 20px', 'normal']);
P('column-count', ['auto', '1', '3', '0', '-1', '2.5', '1000', '2000', '10000', 'calc(2)', 'calc(1.5 + 1)', '1px', 'initial']);
P('column-width', ['auto', '10px', '1em', '0', '0px', '-1px', '10%', 'calc(10px + 1em)', 'min-content', '50', 'calc(-5px)', 'thin', 'max-content']);
P('columns', ['auto', '3', '10px', '3 10px', '10px 3', 'auto auto', 'auto 3', '10px auto', '3 auto', '3 4', '10px 20px', '', 'initial', '0 10px', '3 0', 'auto 10px auto', '2 100px 3']);
P('column-span', ['none', 'all', '1', 'auto', 'none all']);
P('column-fill', ['balance', 'auto', 'balance-all', 'stretch']);
P('column-height', ['auto', '10px', '1em', '0', '-1px', '10%']);
P('column-wrap', ['auto', 'nowrap', 'wrap']);
P('column-rule-width', ['medium', 'thin', 'thick', '2px', '0', '-1px', '1em', 'calc(1px + 1px)', '10%', '0.4px', '1.5px', '2.5px', 'auto', '1e1px']);
P('column-rule-style', ['none', 'solid', 'dashed', 'dotted', 'double', 'groove', 'ridge', 'inset', 'outset', 'hidden', 'auto', 'wavy']);
P('column-rule-color', ['red', 'currentcolor', '#abc', 'rgb(1 2 3 / 50%)', 'transparent', 'color-mix(in srgb, red, blue)', 'auto', 'rgba(0,0,0,0.5)']);
P('column-rule', ['1px solid red', 'solid', 'red', '2px', 'thick dotted', 'dashed blue 3px', 'none', '', 'red solid', '1px 2px', 'solid solid', 'initial', 'medium none currentcolor', '3px solid']);

// --- Fragmentation (CSS Break 3, CSS Page 3) ---
const breakVals = ['auto', 'avoid', 'always', 'all', 'avoid-page', 'page', 'left', 'right', 'recto', 'verso', 'avoid-column', 'column', 'avoid-region', 'region', 'inherit', 'auto auto', 'always'];
P('break-before', breakVals);
P('break-after', breakVals);
P('break-inside', ['auto', 'avoid', 'avoid-page', 'avoid-column', 'avoid-region', 'always', 'page', 'column']);
P('page-break-before', ['auto', 'always', 'avoid', 'left', 'right', 'recto', 'verso', 'page', 'column']);
P('page-break-after', ['auto', 'always', 'avoid', 'left', 'right']);
P('page-break-inside', ['auto', 'avoid', 'always']);
P('-webkit-column-break-before', ['auto', 'always', 'avoid', 'left', 'column', 'avoid-column']);
P('-webkit-column-break-after', ['auto', 'always', 'avoid']);
P('-webkit-column-break-inside', ['auto', 'avoid', 'always']);
P('orphans', ['2', '1', '0', '-1', '10', '1.5', 'auto', 'calc(3)', '1px', 'calc(2.5)', '100000', '+4']);
P('widows', ['2', '1', '0', '-1', '10', '1.5', 'auto', 'calc(3)', '2147483647']);
P('page', ['auto', 'foo', 'Foo', 'auto foo', '1', 'foo bar', 'inherit', '"foo"', 'initial', 'none', 'default', '-x']);
P('box-decoration-break', ['slice', 'clone']);
P('-webkit-box-decoration-break', ['clone']);

// --- Tables (CSS Tables 3, CSS 2.1 §17) ---
P('table-layout', ['auto', 'fixed', 'inherit', 'balanced']);
P('border-collapse', ['separate', 'collapse', 'inherit', 'COLLAPSE', 'merge']);
P('border-spacing', ['0', '0px', '2px', '2px 3px', '1em', '1em 2em', '-1px', '2px 3px 4px', '10%', 'calc(1px + 1px)', 'calc(1px) 2px', 'inherit', '1px  2px', '1px, 2px', '0 0', 'thin', 'auto', '1', '1e1px', '0.5em 0']);
P('caption-side', ['top', 'bottom', 'left', 'right', 'top-outside', 'bottom-outside', 'block-start', 'inline-start']);
P('empty-cells', ['show', 'hide', 'inherit', 'none']);

// --- Lists and counters (CSS Lists 3, CSS Counter Styles 3) ---
P('list-style-type', ['disc', 'circle', 'square', 'decimal', 'none', 'lower-alpha', 'upper-roman', 'decimal-leading-zero', 'foo', '"x"', '"\\2022 "', "'a'", 'cjk-ideographic', 'symbols(cyclic "a" "b")',
  'symbols("a" "b")', 'symbols(numeric "0" "1")', 'symbols(fixed "a")', 'symbols(symbolic "a" "b")', 'symbols(alphabetic "a")', 'symbols(cyclic)', 'symbols(cyclic url(a.png))',
  'DISC', 'Foo', 'inherit', 'initial', 'revert', 'default', 'inherit foo', 'none none', 'a b', 'disclosure-open', 'disclosure-closed', 'arabic-indic', 'lower-greek', 'ethiopic-numeric', '1']);
P('list-style-position', ['outside', 'inside', 'inherit', 'hanging']);
P('list-style-image', ['none', 'url(a.png)', 'url("a.png")', 'linear-gradient(red, blue)', 'image-set(url(a.png) 2x)', 'initial', 'a.png', 'url(a.png) url(b.png)', 'cross-fade(url(a.png), url(b.png), 50%)']);
P('list-style', ['none', 'disc', 'inside', 'square inside', 'inside square', 'url(a.png)', 'url(a.png) circle inside', 'none none', 'none none none', 'inside outside', 'disc disc', '', 'foo', 'foo inside url(a.png)',
  'inside inside', 'outside none', 'none outside url(a.png)', 'initial', 'inherit', 'decimal outside none', '"x" inside', 'symbols(cyclic "a") outside', 'none url(x.png) none', 'decimal decimal']);
P('counter-reset', ['none', 'a', 'a 1', 'a 0', 'a -1', 'a 1 b 2', 'a b', 'a b 3', 'a 1.5', 'none a', 'a none', 'a 2147483647', 'a 99999999999', 'inherit', 'a calc(1 + 1)', 'a 1px', 'reversed(a)', 'reversed(a) 3', 'a reversed(b) 2', 'reversed(none)', 'initial',
  'A', 'a 1 a 2', 'a -0', 'a +3', 'default', 'a 1e1', 'a b c d', 'a 1 2', '1 a', 'reversed(a, 1)', 'a reversed(a)', 'revert', 'a-b 1', 'a, b', 'a calc(2 * 3) b calc(1)', 'reversed(a) reversed(a)']);
P('counter-increment', ['none', 'a', 'a 1', 'a 0', 'a -1', 'a 5 b', 'a b -2', 'a 2147483647', 'a 2147483648', 'a -2147483648', 'a -2147483649', 'inherit', 'a 1.5', 'a calc(2)']);
P('counter-set', ['none', 'a', 'a 1', 'a 0', 'a -1', 'a 5 b', 'a b -2', 'unset', 'a b c 3 d', 'a calc(0 + 4)']);
P('list-style-type', []);

// --- content (CSS Content 3), quotes ---
const contentCases = ['normal', 'none', '"a"', "'a'", '"a" "b"', 'counter(x)', 'counter(x, upper-roman)', 'counter(x, none)', 'counter(x, "a")', 'counters(x, ".")', 'counters(x, ".", decimal)', 'counters(x)', 'counter()', 'counter(x, y, z)',
  'attr(title)', 'attr(title string)', 'attr(data-x)', 'attr(title, "x")', 'attr(title type(<string>), "x")', 'attr(foo|bar)', 'open-quote', 'close-quote', 'no-open-quote', 'no-close-quote', 'url(a.png)', 'url(a.png) "x"', 'linear-gradient(red, blue)',
  'image-set(url(a.png) 2x)', 'url(a.png) / "alt"', '"a" / "alt"', 'url(a.png) / "alt" "alt2"', '"a" / counter(x)', 'url(a.png) / attr(alt)', 'normal / "x"', 'none / "x"', '"a" counter(x) "b"', '"a" attr(title) open-quote', '"\\201C"', '"a" / ""',
  'contents', 'element(foo)', '-webkit-link', 'leader(dotted)', 'target-counter(attr(href), x)', 'string(foo)', 'content', 'counter(x) / "alt"', 'url(a.png) url(b.png)', 'image-set("a.png" 1x)', 'cross-fade(url(a.png), url(b.png))', 'inherit', 'initial',
  'counter(Foo)', 'counter(x, DECIMAL)', 'counter(x,upper-alpha)', 'counters(a, "-", lower-latin)', 'counter(none)', 'counter(x, symbols(cyclic "a"))', 'none "a"', 'normal "a"', '"a" none', 'attr(title) attr(alt)', 'attr(  title  )', 'attr(title string, "")', 'attr(title, 5px)', 'attr(title px)', 'attr(data-w type(<length>), 3px)',
  'counter(x, disc)', 'counter(x, circle)', 'counter(x, square)', 'counter(x, lower-alpha)', 'counter(x, cjk-ideographic)', 'counter(c, "foo")', 'url(data:image/gif;base64,R0lGODlhAQABAAAAACw=)', '-webkit-image-set(url(a.png) 1x)', 'open-quote close-quote', '"" ""'];
P('content', contentCases);
P('quotes', ['auto', 'none', 'initial', 'inherit', '"\\201C" "\\201D"', '"<" ">" "[" "]"', '"<"', '"<" ">" "["', '"a" "b" "c" "d" "e" "f"', 'normal', "'a' 'b'", 'auto auto', 'none none', '"a" 1', '"" ""', 'match-parent', 'unset']);

// --- Tables of grid (CSS Grid 2, Grid 3) ---
const trackSizes = ['none', 'auto', '100px', '1fr', '0fr', '2.5fr', '10%', 'min-content', 'max-content', 'fit-content(10px)', 'fit-content(50%)', 'fit-content(calc(1px + 5%))', 'fit-content(min-content)', 'fit-content()', 'minmax(10px, 1fr)', 'minmax(auto, 1fr)', 'minmax(min-content, max-content)', 'minmax(1fr, 2fr)', 'minmax(1fr, 10px)',
  'minmax(10px, auto)', 'minmax(10%, 20%)', 'minmax(10px)', 'minmax(10px, 1fr, 2px)', 'calc(10px + 5%)', '1em', '-1px', '-1fr', '1e2fr', '0.5fr 1fr', 'auto auto', '100px 1fr auto', '[a] 100px', '[a b] 100px [c]', '[a] 100px [b] 1fr [c]', '[a]', '[a b]', '[] 100px', '[a] [b] 100px', '[a] [b]', '[a] 100px [b] [c]',
  '100px [a] [b] 1fr', '[a a] 10px', '[auto] 10px', '[span] 10px', '[inherit] 10px', '[none] 10px', '[1] 10px', '[a', 'a 10px', '"a" 10px', '[ a  b ] 10px', '[A] 1fr [a]', 'repeat(2, 100px)', 'repeat(3, 1fr)', 'repeat(2, [a] 100px)', 'repeat(2, [a] 100px [b])', 'repeat(2, 1fr 2fr)', 'repeat(2, [a] 1fr [b] 2fr [c])', 'repeat(2, 100px) 1fr',
  'repeat(0, 10px)', 'repeat(-1, 10px)', 'repeat(1.5, 10px)', 'repeat(auto-fill, 100px)', 'repeat(auto-fit, 100px)', 'repeat(auto-fill, minmax(100px, 1fr))', 'repeat(auto-fit, [a] 100px [b])', 'repeat(auto-fill, 100px 50px)', 'repeat(auto-fill, 1fr)', 'repeat(auto-fill, auto)', 'repeat(auto-fill, min-content)', 'repeat(auto-fill, minmax(auto, 100px))', 'repeat(auto-fill, minmax(min-content, 100px))',
  'repeat(auto-fill, minmax(100px, min-content))', 'repeat(auto-fill, fit-content(10px))', 'repeat(auto-fill, minmax(10px, 1fr))  repeat(auto-fill, 10px)', 'repeat(auto-fill, 10px) repeat(auto-fit, 10px)', '10px repeat(auto-fill, 10px) 20px', '10px repeat(auto-fill, 10px) repeat(2, 20px)', 'repeat(auto-fill, 10px) repeat(2, auto-fill)', 'repeat(2, repeat(2, 10px))',
  'repeat(2, repeat(auto-fill, 10px))', 'repeat(auto-fill, repeat(2, 10px))', 'repeat(2, 1fr) repeat(auto-fill, 10px)', 'repeat(2)', 'repeat(2,)', 'repeat(, 10px)', 'repeat(2, )', 'repeat(2 10px)', 'repeat(auto, 10px)', 'repeat(2, 10px, 20px)', 'repeat(2 , 10px)', 'REPEAT(2, 10px)', 'repeat(calc(1 + 1), 10px)', 'repeat(1000, 1px)', 'repeat(10000, 1px)', 'repeat(2, [a])', 'repeat(2, [a b] [c] 10px)', 'repeat(auto-fill, [a] [b] 10px)',
  'repeat(2, 10px) [a] repeat(2, 20px)', '[a] repeat(2, 10px) [b]', 'repeat(2, [a] 10px) [a]', 'repeat(3, [a] 10px [a])', 'subgrid', 'subgrid [a]', 'subgrid [a b] [c]', 'subgrid [a] [b] [c]', 'subgrid repeat(2, [a])', 'subgrid repeat(auto-fill, [a b])', 'subgrid repeat(2, [a] [b])', 'subgrid repeat(auto-fill, [])', 'subgrid repeat(2, [])', 'subgrid [a] repeat(2, [b]) [c]', 'subgrid 10px', 'subgrid repeat(2, 10px)',
  'subgrid repeat(auto-fill, [a]) repeat(auto-fill, [b])', 'subgrid []', 'subgrid [] []', 'subgrid [a', 'masonry', 'masonry [a]', 'auto-fill', 'span 2', 'subgrid subgrid', 'repeat(2, subgrid)', 'repeat(auto-fill, [a] [b])', 'inherit', 'initial', 'unset', 'repeat(auto-fit, minmax(0, 1fr))', 'minmax(0, 1fr)', 'minmax(100px, 1fr) minmax(0, auto)', 'minmax(max-content, 1fr)', 'minmax(fit-content(10px), 1fr)', 'minmax(10px, fit-content(10px))',
  '0', '0 0', '10', 'minmax(0, 0)', '1fr 1fr 1fr', '1FR', '1Fr 2FR', 'MINMAX(1px, 2px)', 'calc(1fr)', 'minmax(calc(1px), 1fr)', 'fit-content(calc(5px))', '100px  200px', 'repeat( 2 , 10px )', 'repeat(2, 10px)[a]', '[a]repeat(2, 10px)', '10px[a]10px', 'span', 'minmax(auto, auto)', 'minmax(1px, 1px)', 'minmax(min-content, 1fr)', 'minmax(2em, 1fr)',
  'repeat(2, [a] minmax(1px, 1fr) [b])', 'repeat(2, fit-content(20px) [a])', '[a] repeat(auto-fit, [b] 10px [c]) [d]', 'stretch', 'repeat(2, stretch)', '1.0fr', 'minmax(min-content, 0fr)', 'minmax(1fr, 1fr)'];
P('grid-template-columns', trackSizes);
P('grid-template-rows', trackSizes);
const autoTracks = ['auto', '100px', '1fr', 'min-content', 'max-content', 'fit-content(10px)', 'minmax(10px, 1fr)', 'minmax(auto, 1fr)', 'auto auto', '100px 1fr', 'repeat(2, 100px)', 'repeat(auto-fill, 100px)', 'none', 'subgrid', '[a] 10px', 'minmax(1fr, 2fr)', '10%', '1em 2em', 'calc(10px + 5%)', 'minmax(10px, auto) 20px 1fr', 'repeat(2, 10px 20px)', 'repeat(2, [a] 10px)', 'inherit', 'initial', '-1px', '0fr', '1fr 2fr 3fr', 'minmax(min-content, max-content) auto'];
P('grid-auto-columns', autoTracks);
P('grid-auto-rows', autoTracks);
P('grid-auto-flow', ['row', 'column', 'dense', 'row dense', 'column dense', 'dense row', 'dense column', 'row column', 'dense dense', 'row dense dense', 'ROW', 'sparse', '', 'initial', 'inherit', 'row-dense']);
P('grid-template-areas', ['none', '"a"', '"a b"', '"a b" "c d"', '"a a" "b b"', '"a b" "a b"', '"a b" "c"', '"a b"  "c d"', '"a . b"', '". ."', '"a" "."', '"..." "b"', '"a ... b"', '""', '" "', '"a b" "b a"', '"a b" "c a"', '"a a" "a b"', '"a b a"', '"a" "b" "a"', '"a b" "a c"', '"a" "a"', '"a" "b" "b" "a"', "'a b'", '"a b" "c d" "e f"',
  '"a.b"', '"A a"', '"-a"', '"a-b c"', '"1a"', '"a1"', '"a ."', '"."', '". . ."', '"a b" none', 'none "a"', 'a', '"a" a', '"header header" "sidebar main"', '"a a a" "b . c"', '"a b c" "d . c"', '"a b" "a ."', '"a . b"  ". a ."', '"x" "x" "y"', '"x x" "y y" "x x"', 'initial', 'inherit', '"a"  "b"', '"\\61"', '"é è"', '"a_b"', '"a:b"', '"a@b"']);
P('grid-row-start', ['auto', '1', '-1', '0', '2', 'a', 'a 1', '1 a', 'a -1', 'a 0', 'span 2', 'span a', 'span 2 a', 'span a 2', 'span', 'span 0', 'span -1', 'span 1.5', 'span a b', 'span 1 span 2', '1 2', '1 a b', 'auto auto', 'a b', 'auto a', 'span auto', 'span span', 'A', 'SPAN 2', '2 SPAN', '1.5', 'calc(1)', 'span calc(2)', 'inherit', 'initial', '10000', '-10000', '2147483647', 'span 2147483647', 'span 1000', 'span 20000', '"a"', 'a 2 3', 'a 1 b', 'span 2 span', 'auto 1', '1 auto', 'None', 'none', '+1', 'a 01', 'span 02', '-0', '+0']);
P('grid-column-end', ['auto', '1', 'a', 'span 2', 'a 2', '-3', 'span a']);
P('grid-column-start', ['auto', '1', 'a', 'span 2', 'a 2']);
P('grid-row-end', ['auto', '1', 'a', 'span 2', 'a 2']);
const placements = ['auto', '1', 'a', 'span 2', '1 / 3', '1/3', '1 / span 2', 'span 2 / 3', 'a / b', 'a / span b', 'span a / b', 'span a / span b', '1 / a', 'a / 1', '1 / auto', 'auto / 1', 'auto / auto', 'a / a', 'a 2 / b', 'a 2 / b 3', 'span 2 / span 3', '1 / 2 / 3', '1 /', '/ 1', '1 / / 2', '1 2 / 3', 'a b / c', '', 'initial', 'inherit', 'unset', '1 / -1', '-1 / 1', 'span 2 / auto', 'auto / span 2', '1 / span', '-1', '0', '0 / 1', 'a / span 2 b', 'span 2 b / a', '1 / 2 / 3 / 4', '1 2 3', '1 / 1', 'a/b', 'a /b', 'a/ b', 'span / 2'];
P('grid-row', placements);
P('grid-column', placements);
P('grid-area', ['auto', '1', 'a', 'a / b', 'a / b / c', 'a / b / c / d', '1 / 2 / 3 / 4', '1 / 2', '1 / 2 / 3', 'span 2 / 3', 'a / 1 / span 2 / b', 'auto / auto / auto / auto', 'a / a / a / a', 'a / b / c / d / e', '1 / a', '1 / a / 2', 'span 2 / span 3 / span 4 / span 5', 'a b / c', 'a 1 / b 2 / c 3 / d 4',
  '1 /', '', 'initial', 'inherit', 'unset', 'main', 'foo / bar', 'a / b / a / b', 'span a', '1 / span a', 'a / span 3 / b / span 4', 'a/b/c/d', '1/2/3', '-1 / -2', '0 / 0', 'auto / 1', '1 / auto / 2']);
P('grid-template', ['none', '"a b" "c d"', '"a b" 100px "c d" 1fr', '"a" 1fr', '"a" 100px / 1fr', '"a" 100px / 1fr 2fr', '"a b" 1fr / auto 1fr', '100px / 1fr', '100px 1fr / auto', 'auto / 1fr', 'repeat(2, 1fr) / auto', 'subgrid / 1fr', '1fr / subgrid', 'subgrid / subgrid', '[a] "x" [b] / 1fr', '[a] "x" 1fr [b] / [c] 1fr [d]', '[a] "x" 1fr [b] [c] "y" [d] / 1fr',
  '"a" "b" / 1fr', '"a" "b" / auto auto', '"a b" / 1fr', '"a" auto "b" auto / auto', '"a" [x] auto', '"a" auto [x]', '"a" auto [x] "b" auto', '[x] "a" [y] auto [z]', '"a" / 1fr 2fr', '"a . b" / 1fr 2fr 3fr', 'auto', '1fr', '1fr / 1fr / 1fr', '/', '/ 1fr', '1fr /', '"a" 1fr 2fr', '"a" minmax(1px, 1fr)', '"a" fit-content(10px)', '"a" 1fr / repeat(2, 1fr)', '"a" 1fr / repeat(auto-fill, 10px)',
  '"a" repeat(2, 1fr)', '"a b"  "c d" / 1fr 1fr', 'none / none', 'none / 1fr', '1fr / none', 'initial', 'inherit', 'unset', '"a" / none', '"a"', '"a" 1fr [x]', '[x] "a" 1fr / [y] 1fr [z]', '"a" "b" 2fr / 1fr', '"a" calc(1px + 2px)', '"a" -1px', '"a" 0', 'masonry / 1fr', '[a] [b] "x" / 1fr', '"a b" "c d" / [x] 1fr [y] 1fr [z]', '"a" 100px "b" / 1fr']);
P('grid', ['none', '1fr', '100px / 1fr', 'auto-flow / 1fr', 'auto-flow 100px / 1fr', 'auto-flow dense 100px / 1fr', 'dense auto-flow / 1fr', 'auto-flow dense / 1fr', 'auto-flow 100px / 1fr 2fr', '1fr / auto-flow', '1fr / auto-flow dense', '1fr / dense auto-flow', '1fr / auto-flow 100px', '1fr / auto-flow dense 100px', 'repeat(2, 1fr) / auto-flow 10px 20px',
  'auto-flow / auto-flow', 'auto-flow 1fr / auto-flow 1fr', '"a b" "c d"', '"a b" 100px "c d" 1fr / 1fr 2fr', 'auto-flow row / 1fr', 'row auto-flow / 1fr', 'auto-flow minmax(10px, 1fr) / 100px', '1fr / auto-flow minmax(10px, 1fr)', 'subgrid / auto-flow', 'auto-flow / subgrid', 'auto-flow [a] 10px / 1fr', 'auto-flow dense', '/', 'initial', 'inherit', 'unset',
  'auto-flow auto auto / 1fr', 'auto-flow auto / auto-flow auto', '[a] auto-flow / 1fr', 'auto-flow 10px 20px / 1fr', 'auto-flow 10px / auto-flow 20px', '1fr 1fr / auto-flow dense minmax(1px, 2px)', 'auto-flow fit-content(10px) / 1fr', 'auto-flow / repeat(2, 1fr)', 'auto-flow repeat(2, 10px) / 1fr', 'masonry', 'auto-flow dense dense / 1fr', 'column auto-flow / 1fr']);

// --- Anchor positioning (CSS Anchor Positioning 1) ---
P('anchor-name', ['none', '--a', '--a, --b', '--a --b', 'a', '--a,', ',--a', 'none, --a', 'none --a', '--a, none', 'initial', 'inherit', '--A', '"--a"', '-- a', '--', 'anchor(--a)', '--a, --a', 'default', 'auto', 'revert-layer', '--\\61']);
P('anchor-scope', ['none', 'all', '--a', '--a, --b', 'a', '--a all', 'all, --a', 'none, --a', 'initial', 'unset', '--', '--A, --a']);
P('position-anchor', ['auto', '--a', 'none', 'a', '--a --b', 'implicit', 'initial', 'normal', '--A']);
P('position-area', ['none', 'top', 'bottom', 'left', 'right', 'center', 'start', 'end', 'self-start', 'self-end', 'x-start', 'x-end', 'y-start', 'y-end', 'block-start', 'block-end', 'inline-start', 'inline-end', 'span-all', 'span-top', 'span-left', 'span-bottom', 'span-right', 'span-x-start', 'span-start', 'span-end', 'span-block-start', 'span-inline-end', 'span-self-start',
  'top left', 'left top', 'top center', 'center top', 'top span-left', 'span-left top', 'top span-all', 'span-all top', 'top right', 'bottom right', 'center center', 'span-all span-all', 'top top', 'left left', 'top bottom', 'left right', 'x-start y-start', 'y-start x-start', 'block-start inline-start', 'inline-start block-start', 'start start', 'start end', 'self-start self-end',
  'top y-start', 'x-start top', 'block-start left', 'left block-start', 'start left', 'top start', 'center span-all', 'span-all center', 'span-top span-left', 'span-top bottom', 'top span-bottom', 'span-x-start span-y-start', 'span-start span-end', 'top center left', 'foo', 'auto', 'span-top span-bottom', 'span-all span-top', 'center start', 'start center', 'inline-start center',
  'center block-end', 'end', 'span-self-end', 'self-start center', 'self-start top', 'TOP LEFT', 'initial', 'inherit', 'top / left', 'x-start x-end', 'span-x-start x-end', 'span-inline-start span-block-start', 'inline-end span-block-start']);
P('position-try-fallbacks', ['none', 'flip-block', 'flip-inline', 'flip-start', 'flip-block flip-inline', 'flip-inline flip-block', 'flip-block flip-start', 'flip-start flip-block flip-inline', 'flip-block flip-block', '--a', '--a, --b', '--a, flip-block', 'flip-block, --a', 'flip-block, flip-inline', 'top', 'left', 'top left', 'span-all', 'bottom span-left', 'position-area(top)', 'position-area(top left)', 'position-area(foo)',
  '--a flip-block', 'flip-block --a', 'flip-block --a flip-inline', 'none, flip-block', 'flip-block, none', 'flip-block,', ',flip-block', 'initial', 'inherit', 'a', 'auto', 'flip-block flip-inline flip-start', 'flip-x', 'flip-y', 'flip-block flip-x', 'flip-block flip-start flip-inline', 'flip-inline flip-block flip-start', 'flip-start flip-inline', 'flip-start flip-block', 'inset-area(top)', '--a flip-block flip-inline', 'position-area(none)',
  'position-area( top )', 'position-area(top) flip-block', 'position-area(top), position-area(left)', '--a, --a', 'flip-block flip-start, flip-inline', 'flip-start flip-start', 'flip-inline flip-inline', 'flip-block flip-inline flip-block', 'position-area(inline-start)', 'FLIP-BLOCK', '--A']);
P('position-try-order', ['normal', 'most-width', 'most-height', 'most-block-size', 'most-inline-size', 'auto', 'none', 'most-width most-height', 'initial']);
P('position-try', ['none', 'flip-block', '--a', '--a, --b', 'flip-block flip-inline', 'normal flip-block', 'most-width flip-block', 'most-width --a, --b', 'most-height flip-block flip-inline', 'normal --a', 'normal none', 'most-width none', 'flip-block, flip-inline', 'normal', 'most-width', 'top', 'position-area(top)', 'most-width position-area(top left)', 'normal, flip-block', 'most-block-size flip-start flip-block', '', 'initial', 'inherit', 'flip-block most-width', 'normal --a, flip-block', 'most-inline-size --a --b']);
P('position-visibility', ['always', 'anchors-visible', 'no-overflow', 'always no-overflow', 'anchors-visible no-overflow', 'no-overflow anchors-visible', 'no-overflow no-overflow', 'anchors-visible always', 'auto', 'none', 'initial']);

// --- Containers (CSS Containment 3, Conditional 5) ---
P('container-type', ['normal', 'size', 'inline-size', 'scroll-state', 'size scroll-state', 'inline-size scroll-state', 'scroll-state size', 'scroll-state inline-size', 'size inline-size', 'inline-size size', 'normal size', 'block-size', 'style', 'layout', 'scroll-state scroll-state', 'size size', 'initial', 'inherit', 'auto', 'none']);
P('container-name', ['none', 'a', 'a b', 'a b c', 'A', 'none a', 'a none', 'a a', 'default', 'inherit', 'initial', 'unset', 'a, b', '"a"', 'and', 'or', 'not', 'a not', 'revert', 'layer', 'style', '--a', 'a--b', 'size', 'normal', 'auto', 'a 1', '1a', 'initial a', 'inherit a', 'a revert', 'a unset']);
P('container', ['none', 'a', 'a / size', 'a / inline-size', 'a b / size', 'a b c / inline-size', 'size', '/ size', 'a /', 'a / normal', 'a / scroll-state', 'a / size scroll-state', 'a / inline-size scroll-state', 'none / size', 'a / none', 'a / a', 'a size', 'a b', 'normal', 'normal / a', 'initial', 'inherit', 'unset', 'a / inline-size / b', 'a/size', 'a /size', 'a/ size', '', 'a / size size', 'a / scroll-state size', 'A / SIZE', 'none a / size', 'default / size', 'a / style']);

// --- Wide keywords for the shorthands and a few longhands ---
for (const p of ['flex', 'flex-flow', 'gap', 'grid', 'grid-area', 'grid-template', 'place-content', 'place-items', 'place-self', 'columns', 'column-rule', 'list-style', 'position-try', 'container', 'grid-row', 'grid-column'])
  for (const w of wide) cases.push([p, w]);
for (const p of ['align-content', 'order', 'flex-basis', 'grid-template-columns', 'content', 'quotes', 'counter-reset', 'list-style-type', 'border-spacing', 'column-count', 'container-name', 'anchor-name', 'position-area'])
  for (const w of wide.concat(['var(--x)', 'var(--nope, auto)'])) cases.push([p, w]);

// --- Values that need absolutization (em at 16px) ---
cases.push(['row-gap', '2em'], ['column-gap', 'calc(2em + 1px)'], ['flex-basis', '2em'], ['grid-template-columns', 'repeat(2, 2em)'], ['grid-template-columns', 'minmax(1em, 2em) fit-content(3em)'],
  ['grid-auto-rows', 'minmax(1em, 1fr)'], ['column-width', '2em'], ['border-spacing', '2em 1em'], ['column-rule-width', '2em'], ['grid-template-rows', '[a] calc(1em + 10%) [b]']);

const out = [];
for (const [p, v] of cases) {
  el.style.cssText = '';
  sheet.textContent = '';
  const sup = CSS.supports(p, v);
  el.style.setProperty(p, v);
  const spec = el.style.getPropertyValue(p);
  let comp = '';
  if (sup) {
    if (p === 'content') {
      sheet.textContent = '#t::before{content:' + v + '}';
      comp = getComputedStyle(el, '::before').getPropertyValue(p);
    } else {
      comp = getComputedStyle(el).getPropertyValue(p);
    }
    // Resolved URLs carry the page's directory; the C++ test substitutes its own base for the placeholder.
    comp = comp.split(location.href.replace(/[^/]*$/, '')).join('%BASE%');
  }
  out.push([p, v, String(sup), spec, comp].join('\t'));
}
return out.join('\n');

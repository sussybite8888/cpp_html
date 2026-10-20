// css-selectors: Chrome's CSSStyleRule.selectorText for selectors covering every pseudo-class and pseudo-element
// name (accepted and rejected), each argument grammar, combinators, namespaces, attribute case flags, escapes,
// nesting and the pseudo-element ordering rules. null = the rule was dropped (invalid selector).
// Prefixes pick the context: "nest:" = nested in `.p { ... }`, "ns:" = after `@namespace ns url(urn:ns)`,
// "dns:" = after `@namespace url(urn:d); @namespace ns url(urn:ns)`, "nest2:" = nested two levels deep.
// Captured with: node tools/chrome/chrome_ref.mjs --probe tests/probes/css-selectors/selectors.js
//   --out tests/probes/css-selectors/selectors.chrome.json (Chrome 156).
const pseudoClasses = `root empty first-child last-child only-child first-of-type last-of-type only-of-type any-link
  -webkit-any-link link visited local-link target target-within scope hover active focus focus-visible focus-within
  -webkit-drag enabled disabled read-only read-write placeholder-shown autofill -webkit-autofill default checked
  indeterminate valid invalid in-range out-of-range required optional user-valid user-invalid blank filtered
  active-option open closed modal fullscreen -webkit-full-screen -webkit-full-screen-ancestor
  -webkit-full-screen-document -webkit-full-page-media picture-in-picture popover-open unbounded overscroll-open
  granted target-current target-before target-after playing paused seeking buffering stalled muted volume-locked
  defined host heading active-view-transition horizontal vertical decrement increment start end double-button
  single-button no-button corner-present window-inactive xr-overlay current past future interest-source
  interest-target has-slotted matches any -internal-list-box -internal-is-html first left right`.split(/\s+/);
const pseudoClassFunctions = `is(a) where(a) not(a) has(a) -webkit-any(a) dir(ltr) lang(en) nth-child(1)
  nth-last-child(1) nth-of-type(1) nth-last-of-type(1) state(x) host(.a) host-context(.a) heading(1)
  active-view-transition-type(x) current(a) nth-col(1) matches(a) any(a) scope(a) hover(a)`.split(/\s+/);
const pseudoElements = `before after marker first-line first-letter selection placeholder backdrop
  file-selector-button target-text spelling-error grammar-error cue details-content view-transition scroll-marker
  scroll-marker-group column picker-icon checkmark interest-button expand-icon overscroll-backdrop permission-icon
  slider-track slider-fill slider-thumb search-text -webkit-scrollbar -webkit-scrollbar-button
  -webkit-scrollbar-corner -webkit-scrollbar-thumb -webkit-scrollbar-track -webkit-scrollbar-track-piece
  -webkit-resizer -webkit-input-placeholder -webkit-file-upload-button -webkit-inner-spin-button
  -webkit-details-marker -internal-foo scroll-button highlight part slotted picker view-transition-group bogus`.split(/\s+/);
const pseudoElementFunctions = `highlight(x) part(x) slotted(.a) cue(.a) view-transition-group(x)
  view-transition-image-pair(x) view-transition-old(x) view-transition-new(x) view-transition-group-children(x)
  scroll-button(up) picker(select) column(a) before(a) search-text(x)`.split(/\s+/);

const grammar = [
  // combinators and whitespace
  'a>b', 'a  >  b', 'a~b', 'a+b', 'a\t\nb', 'a/**/b', 'a/**/>/**/b', ' a ', 'a > > b', '> a', 'a >', 'a,', ',a',
  'a,,b', 'a , b', 'a||b', 'a | b', '|', 'a|', '*|', 'a b c d e', 'a > b ~ c + d e',
  // type, universal, namespaces
  '*', '*.a', '*#x', '*:hover', '*::before', '* *', '*|*', '|*', '*|a', '|a', 'ns|a', 'ns:ns|a', 'ns:ns|*',
  'ns:ns|*.x', 'ns:*|a', 'ns:|a', 'ns:a', 'ns:[ns|x]', 'ns:[ns|x=y]', 'ns:NS|a', 'undeclared|a', 'dns:a', 'dns:*',
  'dns:.x', 'dns:*|a', 'dns:|a', 'dns:ns|a', 'dns:*.x', 'dns:|*', 'dns:*|*', 'dns:[x]', 'dns::hover', 'DIV',
  'Div.Foo#Bar', 'a*', '*a', 'a.b*',
  // ids and classes, escapes
  '#a', '#1a', '#-a', '#--a', '.1a', '.-1a', '.a.b.c', '#a#b', '.\\31 a', '#\\31 23', '.a\\:b', '.\\@x',
  '.\\e9 t', '.\u00e9t', '.a\\ b', '.\\-', '.\\0', '.a\\\nb', '#\\#', '.-', '.\\.', 'a\\.b', '.\\7f', '.\\1 ',
  // attribute selectors
  '[a]', '[ a ]', '[a=b]', "[a = 'b']", '[a="b" i]', '[a="b" I]', '[a="b" s]', '[a="b" x]', '[a=b i]', '[a=b  s ]',
  '[a~=b]', '[a|=b]', '[a^=b]', '[a$=b]', '[a*=b]', '[a=]', '[a=b c]', '[a=b i s]', '[*|a]', '[|a]', '[*|a=b]',
  '[x|a]', '[1a]', "[a='']", '[a="\\""]', '[a=1]', '[a=-b]', '[A]', '[A=B]', '[a ~= b]', '[a~ =b]', '[a=b]i',
  '[a="\\\\"]', '[a="x\ny"]', '[a=\'\\a\']', '[]', '[*]', '[a i]', '[a="b"i]',
  // case of pseudo names
  ':HOVER', ':Nth-Child(2N+1)', '::BEFORE', ':Before', '::-WEBKIT-SCROLLBAR', '::-webkit-Foo', ':Is(A)',
  // An+B
  ':nth-child(odd)', ':nth-child(even)', ':nth-child(ODD)', ':nth-child(  2n + 1  )', ':nth-child(-n+3)',
  ':nth-child(+n)', ':nth-child(n)', ':nth-child(0n+5)', ':nth-child(3n-0)', ':nth-child(-0n)', ':nth-child(+ n)',
  ':nth-child(2n + - 1)', ':nth-child(n- 1)', ':nth-child(-n- 1)', ':nth-child(2n- 1)', ':nth-child(+5)',
  ':nth-child(-5)', ':nth-child(N)', ':nth-child(1n)', ':nth-child(-1n+1)', ':nth-child(2n+0)', ':nth-child(0)',
  ':nth-child(0n)', ':nth-child(10000000000n)', ':nth-child(1.5)', ':nth-child()', ':nth-child(1 of .a, .b)',
  ':nth-child(2n of a b)', ':nth-child(1 of )', ':nth-child(1 of ::before)', ':nth-child(1 of :bogus, a)',
  ':nth-last-child(odd of a > b)', ':nth-of-type(1 of a)', ':nth-child(1 OF a)', ':nth-child(1of a)',
  ':nth-child(2n+1 of :is(a, b))', ':nth-child(1 of :has(a))', ':nth-child(1 of > a)',
  // :is() / :where() forgiving lists
  ':is()', ':is(,)', ':is(a,,b)', ':is(:bogus)', ':is(a, :bogus)', ':where(a, ::before)', ':is(a b > c)',
  ':is(> a)', ':is( a )', ':where()', ':is(:is(:is(a)))', ':is(*)', ':is(a)::before', ':is(::before)',
  ':is(a, ])', ':is(a, (b))',
  // :not()
  ':not(a, b)', ':not(:bogus)', ':not()', ':not(a b)', ':not(::before)', ':not(:not(a))', ':not(*)', ':not(*|*)',
  ':not(a, :bogus)', ':not(:is(a))', ':-webkit-any(a, b)', ':-webkit-any(a b)', ':-webkit-any()', ':-webkit-any(:bogus)',
  // :has()
  ':has(a)', ':has(> a, ~ b)', ':has(+ a)', ':has(:has(a))', ':has(:is(:has(a)))', ':has(::before)', ':has()',
  ':has(a, :bogus)', 'a:has(+ b c)', ':is(:has(a))', '::before:has(a)', ':has(> a > b)', ':has(:not(:has(a)))',
  ':has(:nth-child(1 of :has(a)))', ':has(:host)', ':has(> > a)', ':has(a >)', ':not(:has(a))', ':has(:is(a, :bogus))',
  ':has(::part(x))', ':has(::slotted(a))', ':has(:where(::before))',
  // shadow DOM
  ':host(a b)', ':host()', ':host(::before)', ':host(.a)::part(x)', ':host::before', ':host(*)', ':host:hover',
  ':host(:hover)', ':host(:not(.a))', ':host-context(a > b)', ':host-context()', ':host .a', '::slotted(*)',
  '::slotted(a b)', '::slotted(a):hover', '::slotted(a)::before', '::slotted(a)::marker', '::slotted()',
  'a::slotted(b)', '::slotted(:not(a))', '::slotted(a).b', '::part(a b)', '::part(a):hover', '::part(a)::before',
  '::part(a).x', '::part()', '::part(1)', '::part(a)::part(b)', '::part(a):state(x)', '::part(a)::placeholder',
  '::part(a):is(:hover)', '::part(a)::-webkit-scrollbar', '::part(a, b)', '::part( a  b )',
  // functional pseudo-element arguments
  '::highlight(a b)', '::highlight()', '::highlight(1)', '::highlight(a):hover', '::highlight(*)',
  '::view-transition-group(*)', '::view-transition-old(a.b)', '::view-transition-group(.a)',
  '::view-transition-new(*.a)', '::view-transition-image-pair(a.b.c)', '::view-transition-old(a b)',
  '::view-transition-group(*.a.b)', '::view-transition-group()', '::view-transition-group(1)', '::view-transition-group(.a .b)',
  '::view-transition-group-children(*)', '::scroll-button(down)', '::scroll-button(left)', '::scroll-button(right)',
  '::scroll-button(block-start)', '::scroll-button(inline-end)', '::scroll-button(*)', '::scroll-button(x)',
  '::scroll-button(UP)', '::picker(x)', '::picker(SELECT)', '::cue(:past)', '::cue(a b)', '::cue()', '::cue',
  // other functional pseudo-classes
  ':state(--x)', ':state(1)', ':state()', ':state(a b)', ':dir(rtl)', ':dir(auto)', ':dir(x)', ':dir(LTR)', ':dir()',
  ':lang(en, fr)', ':lang("en")', ':lang(*-CH)', ':lang("*-CH")', ':lang()', ':lang(en fr)', ':lang(EN-us)',
  ':lang(en,)', ':lang(\\*-ch)', ':active-view-transition-type(a, b)', ':active-view-transition-type()',
  ':active-view-transition-type(none)', ':active-view-transition-type(a b)', ':active-view-transition-type(*)',
  // pseudo-element ordering and trailing pseudo-classes
  'a::before:hover', 'a::before:focus', 'a::before:first-child', 'a::before:not(:hover)', 'a::before:is(:hover)',
  '::before.a', '::before::after', '::before b', '::selection:window-inactive', '::-webkit-scrollbar:horizontal',
  '::-webkit-scrollbar-button:decrement:start', '::-webkit-scrollbar:hover', '::-webkit-scrollbar:first-child',
  '::marker:hover', '::placeholder:hover', '::-webkit-foo:hover', 'input::-webkit-foo[x]', 'input::-webkit-foo.x',
  'a::after:active', '::before:-webkit-drag', '::view-transition-group(a):only-child', '::details-content:hover',
  '::file-selector-button:hover', '::file-selector-button.a', ':hover::before', '::first-line:hover',
  '::selection:hover', '::picker(select):popover-open', '::scroll-marker:target-current', '::checkmark:checked',
  '::before:state(x)', '::marker::before', '::before::marker', '::after::marker', '::column::scroll-marker',
  '::scroll-marker::before', ':horizontal', 'a:horizontal', '::-webkit-input-placeholder:hover',
  '::search-text:current', '::search-text:past',
  // -internal- and UA-only in author sheets
  ':-internal-autofill-selected', '::-internal-input-suggested', ':-internal-is-html(a)',
  // follow-up cases: what may follow each pseudo-element
  '::-webkit-foo:focus', '::-webkit-foo:focus-within', '::-webkit-foo:focus-visible', '::-webkit-foo:active',
  '::-webkit-foo:-webkit-drag', '::-webkit-foo:enabled', '::-webkit-foo:checked', '::-webkit-foo:is(:hover, .x)',
  '::-webkit-foo:not(:hover)', '::-webkit-foo::before', '::-webkit-scrollbar:is(:hover, :first-child)',
  '::-webkit-scrollbar:not(:hover, :horizontal)', '::-webkit-scrollbar:hover:horizontal', '::-webkit-scrollbar:enabled',
  '::-webkit-scrollbar:window-inactive', '::-webkit-scrollbar-thumb:vertical:hover', '::-webkit-resizer:hover',
  '::-webkit-scrollbar-corner:window-inactive', '::-webkit-scrollbar:where(:hover)', '::-webkit-scrollbar:has(a)',
  '::part(a):first-child', '::part(a):checked', '::part(a):not(.x)', '::part(a):not(:hover)', '::part(a)::marker',
  '::part(a)::selection', '::part(a)::first-line', '::part(a)::first-letter', '::part(a)::file-selector-button',
  '::part(a)::-webkit-foo', '::part(a)::target-text', '::part(a)::highlight(x)', '::part(a)::details-content',
  '::part(a)::picker(select)', '::part(a)::backdrop', '::part(a)::spelling-error', '::part(a)::column',
  '::part(a)::scroll-marker', '::part(a)::checkmark', '::part(a)::after:hover', '::part(a)::before::marker',
  '::part(a):hover::before', '::part(a):focus-visible', '::part(a):open', '::part(a):empty', '::part(a):nth-child(1)',
  '::part(a):has(b)', '::part(a):is(.x)', '::part(a):where(:first-child)', '::part(a):host', '::part(a)::slotted(b)',
  '::part(a):root', '::part(a):dir(ltr)', '::part(a):lang(en)', '::part(a):visited', '::part(a):popover-open',
  '::part(a)::scroll-button(up)', '::part(a)::view-transition', '::part(a)::cue', '::part(a)::grammar-error',
  '::slotted(a)::after', '::slotted(a)::placeholder', '::slotted(a)::file-selector-button', '::slotted(a)::first-line',
  '::slotted(a)::selection', '::slotted(a)::part(x)', '::slotted(a)::-webkit-foo', '::slotted(a)::backdrop',
  '::slotted(a)::details-content', '::slotted(a)::scroll-marker', '::slotted(a)::first-letter', '::slotted(a)::highlight(x)',
  '::slotted(a)::target-text', '::slotted(a)::picker(select)', '::slotted(a)::marker:hover', '::slotted(a)::before::marker',
  '::slotted(a)::checkmark', '::slotted(a)::column', '::slotted(a)::-webkit-scrollbar', '::slotted(a)::cue',
  '::before::scroll-marker', '::column::before', '::column:hover', '::column::scroll-marker:target-current',
  '::scroll-marker-group::before', '::checkmark::before', '::picker-icon:hover', '::marker:is(a)', '::before:hover::marker',
  '::file-selector-button:focus', '::file-selector-button:active', '::details-content:focus-visible',
  '::view-transition-old(a):only-child', '::view-transition:only-child', '::view-transition-new(a):hover',
  '::view-transition-image-pair(*):only-child', '::view-transition-group-children(a):only-child', '::picker(select):open',
  '::picker(select):hover', '::picker-icon:open', '::checkmark:hover', '::scroll-button(up):hover',
  '::scroll-button(up):disabled', '::scroll-button(up):enabled', '::scroll-marker:hover', '::scroll-marker:focus',
  '::scroll-marker:target-before', '::scroll-marker:target-after', '::scroll-marker-group:hover', '::interest-button:hover',
  '::permission-icon:hover', '::search-text:future', '::search-text:hover', '::backdrop:hover', '::target-text:hover',
  '::highlight(x)::before', '::cue:hover', '::cue(:future)', '::cue(.a:past)', '::cue:past', '::selection:window-inactive:hover',
  '::before:hover:focus', '::-webkit-input-placeholder.x', '::-webkit-file-upload-button:hover', '::grammar-error:hover',
  '::first-letter:hover', '::after:is(:hover)', '::before:where(.a)', '::before:has(a)', 'a:not(::-webkit-scrollbar)',
  ':is(::-webkit-scrollbar)', '::marker:not(:hover)',
  // follow-up cases: :has / :host nesting, cases, escapes, An+B clamping
  ':host(:host)', ':host(:has(a))', '::slotted(:has(a))', ':has(:host(a))', ':where(:has(a))', ':has(:where(:has(a)))',
  ':has(:visited)', ':has(:is(::before, a))', ':host-context(:has(a))', ':host::part(x)', ':host::slotted(a)',
  ':host(.a):hover', ':host-context(.a)::before', ':nth-child(1 of a, )', ':nth-child( 1 of a )', ':state(\\31 x)',
  '::highlight(\\31 x)', '::part(\\31 x)', ':dir(\\31 )', '::view-transition-group(A)', '::Highlight(X)', '::PART(x)',
  ':Host(.A)', ':nth-child(-2147483649)', ':nth-child(2147483648n+2147483648)', ':nth-child(-2147483648n-2147483649)',
  'linearGradient', 'ns:ns|linearGradient', '[viewBox]', '[viewBox=x]', 'nest:linearGradient', ':is(A, B)',
  ':not(DIV.Foo)', ':nth-child(1 of FOO)', ':host(FOO)', '::slotted(FOO)', ':has(> FOO)',
  ':-internal-autofill-previewed', ':-internal-shadow-host-has-non-auto-appearance', ':-internal-select-has-slotted-button',
  ':-internal-select-contains-input', ':-internal-dialog-in-top-layer', ':-internal-popover-in-top-layer',
  ':-internal-text-field', ':-internal-spatial-navigation-focus', ':-internal-multi-select-focus',
  ':-internal-menulist-popover-with-menulist-anchor', ':-internal-has-datalist', ':-internal-html-document',
  ':-internal-has-open-menuitem', ':-internal-menulist-popover-with-menubar-anchor', ':-internal-bogus',
  ':-webkit-bogus', ':-webkit-any(.a, b.c)', ':-webkit-any(:hover)', ':-webkit-any(::before)', ':-webkit-any(a, :bogus)',
  ':-webkit-any(*)', ':-webkit-any(:not(a))', ':-webkit-any(> a)', ':is(:-webkit-any(a))', ':has(:-webkit-any(a))',
  'a:visited:hover', ':is(:visited)', ':not(:visited)', '.a:not(.b):is(.c):where(.d):has(.e)', ':root:root',
  '::before:hover', '*:is(a)', '*|*:hover', 'ns:ns|*:hover', 'ns:*|*.x', 'ns:[*|x]', 'ns:[ns|x|=y i]', 'ns:ns|a|b',
  'ns:ns|', 'ns:ns| a', 'ns:ns |a', 'ns:| a', '* |a', '[a|=b i]', '[ a = b i ]', '[a=b/**/i]', '[a=b\\ i]',
  '[a="b"/**/i]', '[a="b\\\nc"]', '[a="\\0"]', '[a="\\7f"]', '[a="é"]', '[a=\\31 b]', '[\\31 a]', '[a|]',
  '[|=b]', '[a^="b"s]', '[a$=b I]', '.a:hover .b:focus', 'a:hover > b', ':is(a) :is(b)', 'a:has(b) c',
  // follow-up cases: remaining pseudo-element followers, nesting with leading combinators, argument edges
  '::slotted(a)::picker-icon', '::slotted(a)::scroll-marker-group', '::slotted(a)::-webkit-input-placeholder',
  '::slotted(a)::view-transition', '::cue(a):hover', '::scroll-marker-group:focus', '::scroll-marker:focus-visible',
  '::scroll-marker:active', '::scroll-button(up):focus-visible', '::picker(select):focus', '::permission-icon:focus',
  'nest:> &', 'nest:> .a &', 'nest:+ &', 'nest:~ & a', '::part(a):-webkit-drag', '::part(a):is(:hover, :first-child)',
  '::-webkit-foo:is(:hover :focus)', '::-webkit-foo:is(*)', '::-webkit-foo:is(:hover):hover', '::part(a)::before:is(:hover)',
  ':nth-child(1 of.a)', ':nth-child(1 of:hover)', ':has(:nth-child(1 of ::before))', ':host(:is(:has(a)))',
  '::view-transition-group(a .b)', '::view-transition-group(a. b)', '::view-transition-group(*.*)',
  '::scroll-button(block-end)', '::scroll-button(inline-start)', '::scroll-button(up down)', 'dns:*|*.x', 'dns:&',
  'dns:*::part(x)', '*::part(x)', '*|*::part(x)', 'ns:ns|*::before', 'ns:ns|*::part(x)', ':is(a):is(b)',
  '::-webkit-scrollbar:not(:first-child)', '::part(x):not(:first-child)', '::selection:not(:window-inactive)',
  '::part(a)::selection:window-inactive', ':-webkit-any(a):hover', ':where(:not(:bogus))', ':is(:not(:bogus), a)',
  ':not(:is(:bogus))', ':has(:is(:bogus))', 'a:has(> b:has(c))', ':is(a b, c > d) ~ e', ':state(--x)::part(y)',
  ':lang(\\31 )', ':dir(\\-)', ':active-view-transition-type(\\31 x)', '::cue(::before)', '::cue(:is(a))',
  '::cue(:not(.a))', '::cue(*)', '::cue(a, b c)', '::slotted(*|a)', 'ns:::slotted(ns|a)', 'dns:::slotted(a)',
  'dns::host(a)', ':host(*|a)', 'nest:::part(x):hover', 'nest:&::part(x)', ':nth-child(n of a)', ':nth-child(-n of a)',
  ':nth-child(2n+1of a)', ':nth-last-of-type(1 of a)', '::before:is()', '::before:where()', '::before:not()',
  '::marker:is(:hover)', ':is(:hover, ::before)', ':where(a, ::-webkit-scrollbar)', ':has(> ::before)',
  ':nth-child(1 of a::before)', ':nth-child(1 of a, ::part(x))', ':not(:nth-child(1 of ::before))', ':host::before:hover',
  '::part(x)::part(y)::before', '::slotted(a)::slotted(b)', ':host(.a)::slotted(b)::after', '::-webkit-scrollbar::-webkit-scrollbar-thumb',
  '::scroll-marker-group:active', '::scroll-marker-group:focus-within', '::scroll-marker-group:focus-visible',
  '::cue:focus', '::cue(a):focus', ':is(:nth-child(1 of ::before))', '::slotted(a)::view-transition-group(x)',
  '::slotted(a)::view-transition-old(x)', '::-webkit-foo:not(:hover > :focus)', 'a, b, c, d', 'a , b ,c', 'a,b', ':is(a,b)', ':has(a,b)', '.a.a.a', '#a.b#a', '[a][a]', '[a="b"][a="b" i]',
  ':root > body ~ main + footer', 'html|a', 'dns:svg|a', 'dns:[ns|a=b i]', ':not(a):not(b)', ':HAS(A)', ':WHERE(:IS(A))',
  // nesting
  'nest:a', 'nest:&', 'nest:& a', 'nest:a &', 'nest:> a', 'nest:+ a', 'nest:~ a', 'nest:&.x', 'nest:.x&', 'nest:a, > b',
  'nest:&&', 'nest::is(&)', 'nest::has(&)', 'nest:&:hover', 'nest:a:is(&)', 'nest:& > & b', 'nest:::before',
  'nest::hover', 'nest:a b', 'nest:*', 'nest:&::before', 'nest:div&', 'nest:& + &', 'nest:a, &', 'nest::not(&)',
  'nest:> a, b', 'nest:a >', 'nest:> > a', 'nest::is(> a)', 'nest::has(> &)', 'nest:&|a', 'nest:a&b', 'nest:.a & .b',
  'nest:& ', 'nest::nth-child(1 of &)', 'nest:&#x', 'nest:&[x]', 'nest:a , b', 'nest:|a', 'nest:*|a', 'nest:.x',
  'nest2:a', 'nest2:> a', 'nest2:&', '&', '& a', ':is(&)', 'a &', '> a', '&.x', 'a:has(&)', '::slotted(&)',
  ':host(&)', 'nest:::slotted(&)', 'nest::host(&)', 'nest:::part(x)', 'nest:::slotted(a)',
];

const entries = [
  ...pseudoClasses.map(n => ':' + n), ...pseudoClassFunctions.map(n => ':' + n),
  ...pseudoElements.map(n => '::' + n), ...pseudoElementFunctions.map(n => '::' + n),
  ...grammar,
];
const out = {};
for (const entry of entries) {
  let ctx = '', sel = entry;
  const m = /^(nest2|nest|ns|dns):/.exec(entry);
  if (m) { ctx = m[1]; sel = entry.slice(m[0].length); }
  let text = sel + ' {}';
  if (ctx === 'nest') text = '.p { ' + sel + ' {} }';
  if (ctx === 'nest2') text = '.p { .q { ' + sel + ' {} } }';
  if (ctx === 'ns') text = '@namespace ns url(urn:ns); ' + text;
  if (ctx === 'dns') text = '@namespace url(urn:d); @namespace ns url(urn:ns); ' + text;
  const s = new CSSStyleSheet();
  try { s.replaceSync(text); } catch (e) { out[entry] = 'throw'; continue; }
  let rules = s.cssRules;
  if (ctx === 'ns' || ctx === 'dns') rules = Array.from(rules).filter(r => r instanceof CSSStyleRule);
  let rule = rules[0];
  if (ctx === 'nest' || ctx === 'nest2') {
    rule = rule && rule.cssRules[0];
    if (ctx === 'nest2') rule = rule && rule.cssRules[0];
  }
  out[entry] = rule ? rule.selectorText : null;
}
return out;

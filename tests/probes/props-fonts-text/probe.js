// props-fonts-text: Chrome's parse, serialization and computed values for the font, text, inline and decoration
// properties (WORKPLAN §6 props-fonts-text). One row per observation, tab separated, rows joined with newlines:
//   kind, property, value, longhand, result
//   parse      CSS.supports(property, value)                                   ("true" / "false")
//   serialize  el.style.getPropertyValue(property) after el.style.setProperty  (the specified value)
//   computed   getComputedStyle(#target).getPropertyValue(longhand) with `property: value` on #target (its parent
//              #parent sets font 20px/30px, color, text-align, spacing); a shorthand yields one row per longhand
//   keysize    getComputedStyle(font-size) of a keyword with font-family `longhand` ("monospace" context or not) in
//              standards mode; quirks mode does the same inside an iframe without doctype ("quirks" kind)
const el = document.getElementById('target');
const rows = [];
const cases = [];
function add(p, ...vs) { for (const v of vs) cases.push([p, v]); }
const wide = ['inherit', 'initial', 'unset', 'revert', 'revert-layer'];
function wideFor(p) { add(p, ...wide); }

// --- font shorthand and system fonts ---
add('font', '12px serif', '12px/1.5 serif', 'italic bold 12px/20px Arial, sans-serif', 'small-caps 12px serif',
  'italic small-caps bold condensed 12px/normal serif', 'oblique 10deg 12px serif', 'oblique 12px serif',
  '600 12px "Helvetica Neue"', 'normal normal normal normal 12px serif', 'bold italic 1em/2 monospace', 'larger serif',
  'xx-small serif', 'medium/1.2 serif', '12px', 'serif', 'bold', '12px / 1.5 serif', '12px/serif', '12pt Times New Roman',
  'italic 12px Helvetica Neue, serif', '100% serif', 'calc(10px + 2px)/calc(1em) serif', 'ultra-condensed 12px serif',
  '1000 12px serif', '1001 12px serif', 'bolder 12px serif', 'lighter 12px serif', 'ultra-expanded italic 12px serif',
  'caption', 'icon', 'menu', 'message-box', 'small-caption', 'status-bar', '-webkit-small-control',
  '-webkit-mini-control', '-webkit-control', 'italic caption', 'caption 12px', 'system-ui', '12px system-ui',
  'small-caps small-caps 12px serif', 'italic italic 12px serif', '12px serif, ', '12px "a", b c', 'math 12px serif',
  'bold 12px/1.5 serif !important', '0 serif', '-1px serif', '12px/-1 serif', '12px/0 serif', '12px/10% serif',
  'italic oblique 12px serif', 'bold 700 12px serif', 'normal 12px serif', 'normal normal 12px serif',
  '50% 12px serif', 'semi-expanded 12px serif', '12px emoji', '12px fangsong, ui-serif', 'var(--x)', '12px var(--x)');
wideFor('font');
add('font-family', 'serif', 'sans-serif, serif', '"Helvetica Neue", Arial', 'Helvetica Neue', 'Arial  Black',
  '"Times New Roman"', 'monospace', 'system-ui', 'ui-monospace, ui-serif', 'cursive, fantasy', 'math', 'emoji', 'fangsong',
  '-apple-system, BlinkMacSystemFont', "'quoted'", '"with \\"escape\\""', 'a\\ b', '"" ', 'inherit, serif', 'serif,',
  ', serif', '12px', '1abc', 'a 1', 'initial', '"a" "b"', 'a, "b", c d', 'Serif', 'SERIF', '"serif"', '"sans-serif"',
  'default', 'a b, inherit', 'ui-rounded', 'generic(kai)', '"\\\\ A"', 'Ünïcode', '\\31 23', 'x\\,y', 'a!b');
wideFor('font-family');
add('font-size', '12px', '1.5em', '150%', 'larger', 'smaller', 'xx-small', 'x-small', 'small', 'medium', 'large', 'x-large',
  'xx-large', 'xxx-large', 'math', 'calc(10px + 1em)', 'calc(50% + 2px)', '0', '-1px', '0px', '1e3px', '12', '2rem', '3ex',
  '1ch', '10pt', '1in', 'calc(1em * 2)', 'min(10px, 2em)', 'max(1em, 5%)', 'clamp(10px, 5vw, 30px)', '1.5em !important',
  'xx-large larger', 'calc(100% + 1px)', '1000000px', '0.5px', '0.001px', '200%', '0%', 'calc(-5px)', 'calc(5px - 10px)',
  '1vw', '1lh', '1cap', '1ic', '1rlh', 'calc(2 * 3px)', 'calc(1em + 1ex)');
wideFor('font-size');
add('font-weight', 'normal', 'bold', 'bolder', 'lighter', '100', '400', '700', '900', '1', '1000', '0', '1001', '550.5',
  'calc(300 + 400)', 'calc(100 * 20)', '-1', 'calc(-5)', '600.4', '1e2', 'bold bold', '50%', '100px', 'calc(1500)', 'calc(0)',
  'calc(100 + 1px)');
wideFor('font-weight');
add('font-style', 'normal', 'italic', 'oblique', 'oblique 0deg', 'oblique 10deg', 'oblique -10deg', 'oblique 14deg',
  'oblique 90deg', 'oblique -90deg', 'oblique 91deg', 'oblique 100grad', 'oblique 0.25turn', 'oblique 1rad',
  'oblique 10deg 20deg', 'oblique 10', 'oblique 0', 'oblique calc(5deg + 5deg)', 'italic 10deg', 'oblique 10px', 'ITALIC',
  'oblique 14.5deg', 'oblique 100deg', 'oblique -100deg', 'oblique 1e1deg', 'left');
wideFor('font-style');
add('font-stretch', 'normal', 'ultra-condensed', 'extra-condensed', 'condensed', 'semi-condensed', 'semi-expanded',
  'expanded', 'extra-expanded', 'ultra-expanded', '50%', '100%', '200%', '49%', '201%', '0%', '75.5%', 'calc(50% + 10%)',
  '100', '1', 'calc(100% * 2)', 'calc(300%)', 'condensed expanded', '-10%', '87.5%', '62.5%', '112.5%', '125%', '150%');
wideFor('font-stretch');
add('font-variant', 'normal', 'none', 'small-caps', 'all-small-caps', 'petite-caps', 'unicase', 'titling-caps', 'all-petite-caps',
  'common-ligatures', 'no-common-ligatures', 'discretionary-ligatures historical-ligatures', 'contextual no-contextual',
  'oldstyle-nums tabular-nums', 'lining-nums proportional-nums diagonal-fractions', 'ordinal slashed-zero',
  'jis78 full-width', 'simplified proportional-width', 'ruby', 'super', 'sub', 'text', 'emoji', 'unicode',
  'historical-forms', 'stylistic(a)', 'swash(1) ornaments(2) annotation(3)', 'styleset(1, 2) character-variant(3)',
  'small-caps oldstyle-nums', 'small-caps small-caps', 'small-caps normal', 'common-ligatures no-common-ligatures',
  'none common-ligatures', 'super sub', 'ruby jis78', 'all-small-caps super', 'stylistic(a) stylistic(b)',
  'historical-forms swash(1)', 'normal small-caps', 'foo', 'jis78 jis83', 'text emoji', 'tabular-nums oldstyle-nums',
  'ordinal small-caps', 'no-contextual', 'normal normal');
wideFor('font-variant');
add('font-variant-ligatures', 'normal', 'none', 'common-ligatures', 'no-common-ligatures', 'discretionary-ligatures',
  'no-discretionary-ligatures', 'historical-ligatures', 'no-historical-ligatures', 'contextual', 'no-contextual',
  'common-ligatures discretionary-ligatures', 'no-common-ligatures historical-ligatures contextual',
  'common-ligatures no-common-ligatures', 'none common-ligatures', 'normal contextual', 'contextual common-ligatures',
  'no-contextual no-historical-ligatures no-discretionary-ligatures no-common-ligatures', 'foo', 'common-ligatures common-ligatures');
wideFor('font-variant-ligatures');
add('font-variant-caps', 'normal', 'small-caps', 'all-small-caps', 'petite-caps', 'all-petite-caps', 'unicase', 'titling-caps',
  'small-caps all-small-caps', 'foo');
add('font-variant-numeric', 'normal', 'lining-nums', 'oldstyle-nums', 'proportional-nums', 'tabular-nums',
  'diagonal-fractions', 'stacked-fractions', 'ordinal', 'slashed-zero', 'ordinal slashed-zero', 'slashed-zero ordinal',
  'tabular-nums oldstyle-nums', 'lining-nums oldstyle-nums', 'diagonal-fractions stacked-fractions',
  'oldstyle-nums proportional-nums diagonal-fractions ordinal slashed-zero', 'slashed-zero slashed-zero', 'none',
  'proportional-nums lining-nums', 'stacked-fractions tabular-nums lining-nums');
add('font-variant-east-asian', 'normal', 'jis78', 'jis83', 'jis90', 'jis04', 'simplified', 'traditional', 'full-width',
  'proportional-width', 'ruby', 'jis78 full-width ruby', 'ruby full-width jis90', 'simplified traditional',
  'proportional-width full-width', 'full-width simplified', 'ruby ruby', 'none');
add('font-variant-alternates', 'normal', 'historical-forms', 'stylistic(alt-a)', 'styleset(a, b)', 'styleset(1)',
  'character-variant(x, y)', 'swash(s)', 'ornaments(o)', 'annotation(a)', 'swash(a) historical-forms',
  'annotation(a) stylistic(b) historical-forms styleset(c) swash(d) ornaments(e) character-variant(f)', 'stylistic()',
  'styleset()', 'stylistic(a, b)', 'swash(a) swash(b)', 'historical-forms historical-forms', 'ornaments(a, b)',
  'stylistic("a")', 'styleset(a b)', 'none');
add('font-variant-position', 'normal', 'sub', 'super', 'sub super', 'none');
add('font-variant-emoji', 'normal', 'text', 'emoji', 'unicode', 'text emoji', 'none');
add('font-feature-settings', 'normal', '"liga"', '"liga" 0', '"liga" 1', '"liga" on', '"liga" off', '"liga", "kern"',
  '"liga" 2, "kern" 0', '"abcd" 5', '"abc"', '"abcde"', 'liga', '"liga" -1', '"smcp" on, "liga" off', '"LIGA"', '"liga" 1.5',
  '"liga" calc(1)', '"\\x41bcd"', '"liga" 0 "kern"', '"é123"', '"a b c"', '"liga" 4294967295', '"liga" 4294967296', '"  ab"',
  '"liga", "liga" 0', '"zzzz", "aaaa"', 'none', '"liga" true', '"ab c"', '"liga",');
wideFor('font-feature-settings');
add('font-variation-settings', 'normal', '"wght" 400', '"wght" 400, "wdth" 75', '"wght" 400.5', '"wght" -10', '"WGHT" 400',
  '"wght"', 'wght 400', '"wght" 400 "wdth" 75', '"abcde" 1', '"abc" 1', '"wght" calc(100 + 200)', '"wght" 1e2', '"opsz" 16, "opsz" 20',
  '"slnt" -10, "wght" 700', '"wght" 400,', '"wght" 400px', '"wght" infinity', '"wght" 0', '"wght" 99999999999');
add('font-kerning', 'auto', 'normal', 'none', 'foo', 'normal none');
add('font-optical-sizing', 'auto', 'none', 'normal');
add('font-palette', 'normal', 'light', 'dark', '--custom', '--a', 'foo', 'palette-mix(in srgb, --a, --b)',
  'palette-mix(in lch, --a 30%, --b 70%)', 'palette-mix(in srgb, light, dark)', '"string"', 'inherit', 'none',
  'palette-mix(in oklch longer hue, --a, --b)', 'palette-mix(in srgb, --a 0%, --b)', 'palette-mix(in srgb, --a)');
add('font-synthesis', 'auto', 'none', 'weight', 'style', 'small-caps', 'position', 'weight style', 'style weight',
  'weight style small-caps', 'small-caps weight', 'weight style small-caps position', 'weight weight', 'auto none',
  'weight none', 'position style', 'weight position', 'style position small-caps weight');
add('font-synthesis-weight', 'auto', 'none', 'weight');
add('font-synthesis-style', 'auto', 'none', 'oblique-only', 'style');
add('font-synthesis-small-caps', 'auto', 'none');
add('font-synthesis-position', 'auto', 'none');
add('font-language-override', 'normal', '"ENG"', '"eng"', '"ABCDE"', 'foo', '"x"', '""', '"abcd"', 'normal normal', '"é"');
add('font-size-adjust', 'none', 'from-font', '0.5', '1', '0', '-1', 'ex-height 0.5', 'cap-height 0.7', 'ch-width 0.5',
  'ic-width 0.5', 'ic-height 0.5', 'ex-height from-font', 'cap-height from-font', 'ex-height', 'from-font 0.5',
  'ex-height 0.5 0.5', 'calc(0.5 + 0.1)', '50%', '2', '0.001', 'ex-height none', 'cap 0.5');
wideFor('font-size-adjust');
add('font-smooth', 'auto', 'always');
add('-webkit-font-smoothing', 'auto', 'none', 'antialiased', 'subpixel-antialiased', 'foo');
add('text-rendering', 'auto', 'optimizeSpeed', 'optimizeLegibility', 'geometricPrecision', 'OPTIMIZELEGIBILITY', 'foo', 'optimizeQuality');
wideFor('text-rendering');

// --- line-height, spacing, indent, transform, alignment ---
add('line-height', 'normal', '1.5', '2', '0', '-1', '150%', '0%', '-10%', '20px', '1.5em', '2em', 'calc(1.5em + 2px)', 'calc(1.5)',
  'calc(150%)', 'calc(10px + 50%)', 'calc(2 * 3)', '1e2', '1.5px', 'normal !important', '5vw', '1lh', 'calc(-5px)', '0px',
  '0.5', 'calc(0.5 + 0.5)', 'max(10px, 1em)', 'min(1.5, 2)', '100000px', '2rem', '10pt', 'x');
wideFor('line-height');
add('letter-spacing', 'normal', '0', '1px', '-1px', '0.1em', '1em', '10%', '2rem', 'calc(1px + 2px)', 'calc(1em + 1px)',
  'calc(10% + 1px)', 'auto', '1', 'min(1px, 2px)', '0px', '-0', '1.5pt', '1ex', 'normal normal', '1e1px', '-0.05em');
wideFor('letter-spacing');
add('word-spacing', 'normal', '0', '1px', '-1px', '0.1em', '10%', '-50%', 'calc(1px + 2px)', 'calc(10% + 1px)', 'auto', '1',
  '2em', '1ch', '0px', 'calc(2em + 3px)', '5vw');
wideFor('word-spacing');
add('text-indent', '0', '10px', '-10px', '10%', '1em', 'each-line', 'hanging', '10px each-line', 'each-line hanging 10px',
  '10px hanging each-line', 'hanging each-line', '10px each-line hanging', 'calc(10px + 5%)', 'each-line 10%',
  'each-line each-line', '1', 'auto', 'calc(5em)', '10px hanging hanging', 'hanging 5%', '-1em hanging');
wideFor('text-indent');
add('text-transform', 'none', 'capitalize', 'uppercase', 'lowercase', 'full-width', 'full-size-kana', 'math-auto', 'capitalize full-width',
  'full-width full-size-kana', 'uppercase full-width full-size-kana', 'full-size-kana capitalize', 'uppercase lowercase',
  'none full-width', 'foo', 'full-width capitalize full-size-kana', 'capitalize capitalize', 'math-auto uppercase');
wideFor('text-transform');
add('text-align', 'start', 'end', 'left', 'right', 'center', 'justify', 'match-parent', '-webkit-left', '-webkit-right',
  '-webkit-center', 'justify-all', 'auto', '-webkit-match-parent', '-moz-center', 'center left', '"x"', 'start end',
  '-internal-center', '-webkit-auto');
wideFor('text-align');
add('text-align-last', 'auto', 'start', 'end', 'left', 'right', 'center', 'justify', 'match-parent', '-webkit-left', 'foo');
add('text-justify', 'auto', 'none', 'inter-word', 'inter-character', 'distribute', 'foo', 'inter-word inter-character');
add('text-justify', 'auto');
add('white-space', 'normal', 'pre', 'nowrap', 'pre-wrap', 'pre-line', 'break-spaces', 'collapse', 'preserve', 'preserve nowrap',
  'collapse wrap', 'preserve-breaks wrap', 'preserve-spaces nowrap', 'wrap', 'discard', 'discard nowrap', 'break-spaces nowrap',
  'nowrap collapse', 'collapse collapse', 'wrap preserve', 'normal pre', 'pre-wrap nowrap', 'preserve wrap', 'collapse nowrap',
  'preserve-breaks', 'pre wrap', 'nowrap nowrap', 'preserve-spaces', 'wrap break-spaces', 'trim-inner', 'collapse trim-inner');
wideFor('white-space');
add('white-space-collapse', 'collapse', 'preserve', 'preserve-breaks', 'preserve-spaces', 'break-spaces', 'discard',
  'normal', 'nowrap', 'preserve preserve');
wideFor('white-space-collapse');
add('text-wrap-mode', 'wrap', 'nowrap', 'balance', 'normal', 'wrap nowrap');
add('text-wrap-style', 'auto', 'balance', 'stable', 'pretty', 'avoid-orphans', 'wrap');
add('text-wrap', 'wrap', 'nowrap', 'balance', 'stable', 'pretty', 'auto', 'wrap balance', 'balance wrap', 'nowrap pretty',
  'stable nowrap', 'wrap wrap', 'balance pretty', 'nowrap nowrap', 'avoid-orphans', 'normal', 'wrap auto', 'auto nowrap');
wideFor('text-wrap');
add('text-autospace', 'normal', 'no-autospace', 'auto', 'ideograph-alpha', 'ideograph-numeric', 'punctuation',
  'insert', 'replace', 'ideograph-alpha ideograph-numeric', 'ideograph-numeric ideograph-alpha', 'insert ideograph-alpha',
  'ideograph-alpha insert', 'ideograph-alpha ideograph-numeric punctuation', 'punctuation ideograph-alpha',
  'ideograph-alpha ideograph-alpha', 'auto ideograph-alpha', 'normal insert', 'no-autospace ideograph-alpha');
add('hyphenate-limit-chars', 'auto', '5', '5 2', '5 2 3', '5 auto', 'auto 3', 'auto auto auto', 'auto auto', '0', '-1',
  '5 2 3 4', '1.5', 'calc(5)', '5px', '2 auto 1', 'auto 2 1');
add('hyphenate-character', 'auto', '"-"', '"\\2010"', '"abc"', '""', 'none', '"a" "b"', 'foo');
add('hyphens', 'manual', 'none', 'auto', 'foo');
add('text-size-adjust', 'auto', 'none', '100%', '50%', '200%', '0%', '-1%', '1', 'calc(50% + 10%)', '150.5%');
add('-webkit-text-size-adjust', 'auto', 'none', '100%');
add('tab-size', '8', '4', '0', '-1', '1.5', '2px', '1em', '10px', 'calc(4)', 'calc(2px + 3px)', '0px', '1e1', '-1px', '5%', 'auto');
wideFor('tab-size');
add('math-depth', '0', '1', '-1', 'auto-add', 'add(1)', 'add(-2)', 'add(0)', 'calc(1)', 'add(calc(2))', '1.5', 'add(1.5)', 'auto', 'add()',
  'add(1 2)', '2147483647', '-2147483648', '4000000000', 'calc(1 + 2)', 'add(2147483647)');
add('math-style', 'normal', 'compact', 'inline', 'display', 'foo');
add('math-shift', 'normal', 'compact', 'inline', 'foo');
add('-webkit-text-decorations-in-effect', 'none', 'underline', 'overline', 'line-through', 'blink', 'underline overline');

// --- breaks and wrapping ---
add('word-break', 'normal', 'break-all', 'keep-all', 'break-word', 'auto-phrase', 'foo', 'break-all keep-all');
add('overflow-wrap', 'normal', 'anywhere', 'break-word', 'foo', 'break-spaces', 'anywhere break-word');
add('word-wrap', 'normal', 'anywhere', 'break-word');
add('line-break', 'auto', 'loose', 'normal', 'strict', 'anywhere', 'foo');
add('-webkit-line-break', 'auto', 'after-white-space', 'normal');
add('-webkit-nbsp-mode', 'normal', 'space');
add('text-overflow', 'clip', 'ellipsis', '"x"', '"x" "y"', 'clip ellipsis', 'ellipsis clip', 'ellipsis ellipsis', "'x'", 'fade',
  'fade(10px)', 'fade(50%)', '"x" ellipsis', 'ellipsis "x"', '"x" "y" "z"', 'fade 10px', 'fade(calc(1px + 2px))', 'clip clip',
  'ellipsis ""', '""', 'fade(-1px)');
wideFor('text-overflow');
add('text-combine-upright', 'none', 'all', 'digits', 'digits 2', 'digits 4', 'digits 1', 'digits 5', 'digits 0', 'digits 3', 'foo',
  'all digits', 'digits 2.5', 'digits calc(2)');
add('-webkit-text-combine', 'none', 'horizontal');
add('text-orientation', 'mixed', 'upright', 'sideways', 'sideways-right', 'use-glyph-orientation');
add('line-clamp', 'none', '3', 'auto', '3 -webkit-legacy', '0', '-1', 'none none', '3 3', '3 auto', 'auto 3', 'auto -webkit-legacy', 'calc(3)',
  '3.5', '3px', 'auto auto', 'none auto', '3 "..."', '"x"', '3 -webkit-legacy "x"');
add('-webkit-line-clamp', 'none', '3', '1', '0', '-1', '50%', '10%', '100%', '0%', '3px', 'auto', 'calc(3)', '2.5');
add('max-lines', 'none', '3');
add('initial-letter', 'normal', '3', '3 2', '2.5', '2.5 1', '3 drop', '3 raise', '3 2 drop', '2 3', 'drop', '0', '-1', '1', '1 1', '0.5',
  '3 normal', 'normal 3', '3 1.5', '3 0', 'calc(3)', '3 raise 2', '3 2 raise', '3 2 3', '1.5 2.5');
add('hanging-punctuation', 'none', 'first', 'last', 'force-end', 'allow-end', 'first last', 'first force-end last', 'first allow-end',
  'last first', 'force-end allow-end', 'first first', 'force-end last first', 'allow-end last', 'allow-end force-end');
add('text-spacing-trim', 'normal', 'space-all', 'space-first', 'trim-start', 'trim-both', 'trim-all', 'auto', 'space-all trim-start',
  'normal trim-both', 'foo', 'allow-end');
add('text-spacing', 'normal', 'none', 'auto', 'space-first', 'trim-start ideograph-alpha', 'auto ideograph-alpha');
add('text-box-trim', 'none', 'trim-start', 'trim-end', 'trim-both', 'trim-start trim-end', 'foo');
add('text-box-edge', 'auto', 'leading', 'text', 'cap', 'ex', 'alphabetic', 'text alphabetic', 'cap alphabetic', 'ex text', 'text text',
  'leading alphabetic', 'cap cap', 'text cap', 'alphabetic alphabetic', 'alphabetic text', 'ideographic', 'ideographic-ink',
  'text ideographic-ink', 'auto auto', 'cap text', 'ex ideographic');
add('text-box', 'normal', 'trim-both', 'trim-start cap alphabetic', 'trim-both text', 'trim-end ex alphabetic', 'cap alphabetic',
  'trim-both text text', 'trim-both cap alphabetic', 'none', 'trim-both auto', 'text trim-both', 'trim-start text alphabetic',
  'trim-both leading', 'trim-both ex', 'trim-both cap cap', 'trim-start trim-end cap', 'normal trim-both', 'auto',
  'text ideographic', 'trim-both ideographic');
add('text-fit', 'none', 'grow', 'shrink');
add('ruby-position', 'over', 'under', 'alternate', 'inter-character', 'alternate over', 'alternate under', 'over alternate', 'foo',
  'under alternate', 'inter-character alternate', 'over over');
add('-webkit-ruby-position', 'before', 'after', 'over');
add('ruby-align', 'space-around', 'start', 'center', 'space-between', 'foo', 'space-evenly');
add('ruby-overhang', 'auto', 'none');
add('line-height-step', '0px');

// --- vertical-align and baselines ---
add('vertical-align', 'baseline', 'sub', 'super', 'top', 'text-top', 'middle', 'bottom', 'text-bottom', '10px', '-10px', '10%', '-10%',
  '1em', 'calc(10px + 5%)', 'alphabetic', 'central', 'mathematical', 'hanging', 'ideographic', 'first baseline', 'last baseline', '0',
  '-webkit-baseline-middle', 'baseline 10px', 'text-bottom 5px', 'first', 'center', 'middle 10px', 'top bottom', '10px 20px', 'sub 3px',
  'text-top baseline', 'central 10px', 'alphabetic 5%', 'hanging 5px', '5px alphabetic', 'before-edge', 'after-edge',
  'text-before-edge', 'text-after-edge', 'auto', 'reset-size', 'use-script', 'no-change');
wideFor('vertical-align');
add('baseline-shift', '0px', 'sub', 'super', 'baseline', '10px', '-10px', '50%', 'top', 'center', 'bottom', '1em', 'calc(1px + 1%)', '0', 'foo');
add('alignment-baseline', 'auto', 'baseline', 'alphabetic', 'middle', 'central', 'mathematical', 'ideographic', 'hanging', 'text-top',
  'text-bottom', 'before-edge', 'after-edge', 'text-before-edge', 'text-after-edge', 'top', '-webkit-baseline-middle', 'foo', 'center');
add('dominant-baseline', 'auto', 'alphabetic', 'middle', 'central', 'mathematical', 'ideographic', 'hanging', 'text-top', 'text-bottom',
  'text-before-edge', 'text-after-edge', 'use-script', 'no-change', 'reset-size', 'foo', 'baseline');
add('baseline-source', 'auto', 'first', 'last', 'foo');

// --- color, text decoration, emphasis, shadow, stroke ---
add('color', 'red', '#f00', '#ff000080', 'rgb(1, 2, 3)', 'rgb(1 2 3 / 50%)', 'transparent', 'currentcolor', 'currentColor',
  'hsl(120 100% 50%)', 'lab(50% 20 30)', 'color(display-p3 1 0 0)', 'color-mix(in srgb, red, blue)',
  'color-mix(in srgb, currentcolor, blue)', 'canvastext', 'LinkText', 'Highlight', 'AccentColor', 'light-dark(red, blue)',
  'rgb(from red r g b)', 'oklch(0.5 0.1 100)', 'rgba(0,0,0,0)', 'activeborder', '-webkit-link', '-webkit-activelink', '-webkit-focus-ring-color',
  '-internal-quirk-inherit', 'red !important', 'rgb(1 2)', 'blue red', 'inherit', 'initial', 'unset', 'revert', 'none', '#12', 'hwb(0 0% 0%)',
  'rgb(300, -5, 1000)', 'rgb(1.5, 2.5, 3.5)', 'color(srgb 1 0.5 0)', 'color(xyz 0.1 0.2 0.3)', 'lch(50% 30 40 / 0.5)', 'oklab(0.5 0.1 0.1)',
  'color-mix(in lab, red 30%, blue)', 'light-dark(red, currentcolor)', 'Canvas', 'buttonface', 'GrayText', 'Mark', 'MarkText', 'SelectedItem');
add('-webkit-text-fill-color', 'red', 'currentcolor', 'transparent', 'rgb(1, 2, 3)', '#abc', 'inherit', 'initial', 'foo');
add('-webkit-text-stroke-color', 'red', 'currentcolor', 'transparent', 'rgb(1, 2, 3)', 'foo');
add('-webkit-text-stroke-width', '0', '1px', 'thin', 'medium', 'thick', '2px', '-1px', '0.5px', '1em', 'calc(1px + 1px)', '5%', '1', 'auto', '1.5px');
add('-webkit-text-stroke', '1px red', 'red', '2px', 'thick blue', 'red 1px', 'currentcolor 1px', '1px 1px', 'red blue', 'thin', 'medium', '1px',
  'none', '#fff 3px');
wideFor('-webkit-text-stroke');
add('-webkit-text-security', 'none', 'disc', 'circle', 'square', 'foo');
add('-webkit-locale', 'auto', '"en"', '"en-US"', 'en', '""');
add('-webkit-text-emphasis', 'none', 'dot red');
add('-webkit-text-emphasis-style', 'none', 'dot');
add('-webkit-text-emphasis-color', 'red');
add('-webkit-text-emphasis-position', 'over right');
add('-webkit-font-feature-settings', '"liga" 0');
add('text-decoration', 'none', 'underline', 'overline', 'line-through', 'blink', 'underline overline', 'underline line-through overline',
  'underline red', 'underline wavy', 'underline wavy red', 'underline dotted blue 2px', 'dashed', 'double', 'solid', 'dotted', 'wavy',
  'red', '2px', '10%', 'underline 2px', 'underline from-font', 'auto', 'from-font', 'underline solid red 3px', 'underline underline',
  'none underline', 'grammar-error', 'spelling-error', 'underline spelling-error', 'red underline dashed 1em', 'underline overline blink',
  'currentcolor', 'underline currentcolor', 'solid solid', 'red blue', '1px 2px', 'underline wavy red 2px !important', 'none none',
  'underline calc(1px + 2px)', 'underline 5%', 'blink line-through', 'overline underline', 'line-through blink underline overline');
wideFor('text-decoration');
add('text-decoration-line', 'none', 'underline', 'overline', 'line-through', 'blink', 'underline overline', 'overline underline',
  'underline overline line-through', 'line-through blink', 'grammar-error', 'spelling-error', 'underline grammar-error', 'none underline',
  'underline underline', 'blink underline', 'foo', 'line-through overline underline blink', 'spelling-error grammar-error');
wideFor('text-decoration-line');
add('text-decoration-style', 'solid', 'double', 'dotted', 'dashed', 'wavy', 'foo');
add('text-decoration-color', 'red', 'currentcolor', 'transparent', 'rgb(1 2 3 / 50%)', 'color-mix(in srgb, red, blue)', 'foo');
add('text-decoration-thickness', 'auto', 'from-font', '2px', '10%', '1em', '0', '-1px', 'calc(1px + 10%)', 'thin', 'medium', '0.5px', '1', 'min(1px, 2px)');
add('text-decoration-skip-ink', 'auto', 'none', 'all', 'foo');
add('text-decoration-skip', 'objects');
add('text-underline-position', 'auto', 'under', 'left', 'right', 'from-font', 'under left', 'left under', 'under right', 'right under',
  'from-font under', 'under from-font', 'left right', 'auto under', 'under under', 'from-font left');
add('text-underline-offset', 'auto', '2px', '10%', '1em', '-2px', '0', 'from-font', 'calc(1px + 10%)', '1', 'thin', '0.5em');
add('text-emphasis', 'none', 'dot', 'circle red', 'filled dot', 'open circle', 'double-circle blue', 'triangle', 'sesame', '"x"', '"x" red',
  'red', 'filled', 'open', 'filled open', 'dot dot', 'red blue', 'red "x"', '"xy"', '"" red', 'filled red', 'sesame open red', 'currentcolor',
  'open dot currentcolor', 'none red', 'over', 'dot over');
wideFor('text-emphasis');
add('text-emphasis-style', 'none', 'dot', 'circle', 'double-circle', 'triangle', 'sesame', 'filled', 'open', 'filled dot', 'dot filled',
  'open triangle', 'triangle open', '"x"', '"xy"', '""', "'*'", 'filled open', 'dot dot', '"a" "b"', 'filled sesame', 'open filled dot', 'foo', 'none dot');
add('text-emphasis-color', 'red', 'currentcolor', 'transparent', 'rgb(1 2 3)');
add('text-emphasis-position', 'over', 'under', 'left', 'right', 'over right', 'right over', 'under left', 'left under', 'over left',
  'under right', 'left over', 'over under', 'left right', 'over right over', 'over left right', 'auto', 'left under over');
add('text-shadow', 'none', '1px 1px', '1px 1px red', 'red 1px 1px', '1px 1px 2px red', '1px 1px 2px', '1px 1px, 2px 2px', '1px 1px 2px red, 3px 3px blue',
  '1px', '1px 1px 1px 1px', 'red', '0 0 0', '1px 1px 2px currentcolor', '1px 1px -2px', 'calc(1px + 1px) 1px', '1em 1em 1em',
  '1px 1px red blue', 'none, 1px 1px', '1px 1px,', 'inset 1px 1px', '1px 1px rgb(1 2 3 / 50%)', '1px 1px 0px 0px', 'blue 1px 1px 1px',
  '1px red 1px', '1px 1px color-mix(in srgb, red, blue)', 'rgb(0,0,0) 0 0 5px', '#fff 1px 1px 1px, #000 2px 2px', '1ex 1ch');
wideFor('text-shadow');

// invalid/edge for the shorthand-ish pairs
add('text-align', 'LEFT', 'Center');
add('white-space', 'PRE');
add('font-weight', 'BOLD');
add('font-family', 'Arial, serif !important');
add('font-variant-ligatures', 'NORMAL');

const ctxFonts = [['monospace'], ['serif'], ['sans-serif'], ['monospace, serif'], ['serif, monospace'], ['ui-monospace'], ['"Courier New"'],
  ['system-ui'], ['Courier'], ['MONOSPACE'], ['cursive'], ['fantasy'], ['math'], ['"monospace"'], ['monospace, monospace'], ['emoji'],
  ['Menlo'], ['ui-serif'], ['Arial'], ['-apple-system'], ['fangsong'], ['ui-rounded'], ['ui-sans-serif']];
const keywords = ['xx-small', 'x-small', 'small', 'medium', 'large', 'x-large', 'xx-large', 'xxx-large', 'larger', 'smaller', 'math'];

function setStyle(e, css) { e.style.cssText = ''; e.style.cssText = css; }
const target = document.getElementById('target');
const parentEl = document.getElementById('parent');

for (const [p, v] of cases) {
  const sup = CSS.supports(p, v);
  rows.push(['parse', p, v, '', String(sup)].join('\t'));
  el.style.cssText = '';
  el.style.setProperty(p, v);
  rows.push(['serialize', p, v, '', el.style.getPropertyValue(p)].join('\t'));
  if (!sup) continue;
  if (p.startsWith('-webkit-text-emphasis') || p === 'font-smooth' || p === 'max-lines' || p === 'line-height-step') continue;
  // computed values: the declaration on #target inside #parent
  const longhands = [];
  for (let i = 0; i < el.style.length; i++) longhands.push(el.style.item(i));
  if (longhands.length === 0) continue;
  const cs = getComputedStyle(target);
  const set = longhands.length ? longhands : [p];
  const style = el.style.cssText;
  for (const lh of set) {
    target.style.cssText = style;
    rows.push(['computed', p, v, lh, cs.getPropertyValue(lh)].join('\t'));
  }
  target.style.cssText = '';
}

// Computed font-size of each keyword for font-family lists (standards mode). The element sits in #plain, so the
// parent size is the 16px medium.
const plain = document.getElementById('plaintarget');
const csp = getComputedStyle(plain);
for (const [fam] of ctxFonts) {
  for (const k of keywords) {
    plain.style.cssText = 'font-family: ' + fam + '; font-size: ' + k;
    rows.push(['keysize', 'font-size', k, fam, csp.getPropertyValue('font-size')].join('\t'));
  }
  // inheritance across a family change: parent keyword size, child changes the family only
  plain.parentElement.style.cssText = 'font-size: large';
  plain.style.cssText = 'font-family: ' + fam;
  rows.push(['keyinherit', 'font-family', 'large', fam, csp.getPropertyValue('font-size')].join('\t'));
  plain.parentElement.style.cssText = 'font-size: 20px';
  plain.style.cssText = 'font-family: ' + fam;
  rows.push(['keyinherit', 'font-family', '20px', fam, csp.getPropertyValue('font-size')].join('\t'));
  plain.parentElement.style.cssText = 'font-size: 150%; font-family: monospace';
  plain.style.cssText = 'font-family: ' + fam;
  rows.push(['keyinherit', 'font-family', '150% mono', fam, csp.getPropertyValue('font-size')].join('\t'));
  plain.parentElement.style.cssText = '';
  plain.style.cssText = '';
}
// math-depth and font-size: math.
plain.parentElement.style.cssText = 'font-size: 20px';
for (const css of ['font-size: math', 'math-depth: 1; font-size: math', 'math-depth: 2; font-size: math', 'math-depth: add(1); font-size: math',
  'math-depth: 3; font-size: math', 'math-depth: -1; font-size: math', 'math-depth: 5; font-size: math', 'math-style: compact; math-depth: 1; font-size: math',
  'math-depth: auto-add; font-size: math', 'math-depth: add(-1); font-size: math', 'math-depth: 1', 'math-depth: 2', 'math-depth: 4',
  'math-depth: auto-add']) {
  plain.style.cssText = css;
  rows.push(['mathsize', css, '', '', csp.getPropertyValue('font-size') + ' ' + csp.getPropertyValue('math-depth')].join('\t'));
}
plain.parentElement.style.cssText = '';
plain.style.cssText = '';

// Quirks mode: an iframe without a doctype.
const frame = document.createElement('iframe');
document.body.appendChild(frame);
const fd = frame.contentDocument;
fd.open();
fd.write('<html><body><div id="m"><div id="t"></div></div></body></html>');
fd.close();
const qt = fd.getElementById('t');
const qs = frame.contentWindow.getComputedStyle(qt);
rows.push(['quirksmode', 'compatMode', '', '', fd.compatMode].join('\t'));
for (const [fam] of ctxFonts) {
  for (const k of keywords) {
    qt.style.cssText = 'font-family: ' + fam + '; font-size: ' + k;
    rows.push(['quirks', 'font-size', k, fam, qs.getPropertyValue('font-size')].join('\t'));
  }
}
// Quirks: unitless line-height and the quirky em/length inheritance are layout matters; the `font: ` shorthand's
// system fonts and lengths resolve the same way.
return rows.join('\n');

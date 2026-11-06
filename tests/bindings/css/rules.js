// Rule interfaces: CSSStyleRule, CSSMediaRule, CSSSupportsRule, CSSContainerRule, CSSLayer*Rule, CSSScopeRule,
// CSSStartingStyleRule, CSSNestedDeclarations, CSSKeyframes/KeyframeRule, CSSFontFaceRule, CSSNamespaceRule,
// CSSPageRule/CSSMarginRule, CSSCounterStyleRule, CSSPropertyRule (cssom.idl, css-conditional*, css-cascade*,
// css-nesting, css-animations, css-fonts*, css-counter-styles, css-properties-values-api). Hand-written after
// web-platform-tests css/cssom/*-rule*.html, css/css-conditional/js/*, css/css-cascade/layer-cssom.html,
// css/css-nesting/cssom.html, css/css-animations/CSSKeyframesRule*.html.
function rulesOf(text) {
  var s = new CSSStyleSheet();
  s.replaceSync(text);
  return s.cssRules;
}
function one(text) { return rulesOf(text)[0]; }

test(function() {
  var r = one('div.a > p, #b { color: red; margin: 0 !important }');
  assert_true(r instanceof CSSStyleRule);
  assert_true(r instanceof CSSGroupingRule);
  assert_equals(r.type, CSSRule.STYLE_RULE);
  assert_equals(r.selectorText, 'div.a > p, #b');
  assert_equals(r.style.color, 'red');
  assert_equals(r.style.getPropertyPriority('margin'), 'important');
  assert_equals(r.style, r.style, '[SameObject]');
  assert_true(r.style instanceof CSSStyleProperties);
  assert_equals(r.style.parentRule, r);
  assert_equals(r.parentRule, null);
  assert_equals(r.cssText, 'div.a > p, #b { color: red; margin: 0px !important; }');
  assert_equals(r.cssRules.length, 0);
}, 'CSSStyleRule');

test(function() {
  var r = one('a { color: red }');
  r.selectorText = 'b > i';
  assert_equals(r.selectorText, 'b > i');
  r.selectorText = '!!!';
  assert_equals(r.selectorText, 'b > i', 'an invalid selector is ignored');
  r.selectorText = '';
  assert_equals(r.selectorText, 'b > i');
  r.style = 'width: 5px';
  assert_equals(r.style.cssText, 'width: 5px;', '[PutForwards=cssText]');
  r.style.color = 'blue';
  assert_equals(r.cssText, 'b > i { width: 5px; color: blue; }');
  r.cssText = 'x { y: z }';
  assert_equals(r.selectorText, 'b > i', 'setting CSSRule.cssText does nothing');
}, 'CSSStyleRule mutation');

test(function() {
  var r = one('.p { color: red; & .c { color: blue } color: green; &:hover { color: pink } }');
  assert_equals(r.cssRules.length, 3);
  assert_true(r.cssRules[0] instanceof CSSStyleRule);
  assert_equals(r.cssRules[0].selectorText, '& .c');
  assert_equals(r.cssRules[0].parentRule, r);
  assert_true(r.cssRules[1] instanceof CSSNestedDeclarations);
  assert_equals(r.cssRules[1].style.color, 'green');
  assert_equals(r.cssRules[1].style, r.cssRules[1].style);
  r.cssRules[1].style = 'width: 1px';
  assert_equals(r.cssRules[1].style.cssText, 'width: 1px;');
  r.insertRule('& .d { color: red }', 0);
  assert_equals(r.cssRules[0].selectorText, '& .d');
  r.deleteRule(0);
  assert_equals(r.cssRules.length, 3);
  assert_throws_dom('IndexSizeError', function() { r.deleteRule(9); });
  assert_throws_dom('IndexSizeError', function() { r.insertRule('& x { }', 9); });
  assert_throws_dom('HierarchyRequestError', function() { r.insertRule('@import url(x);', 0); });
}, 'nested rules and CSSNestedDeclarations');

test(function() {
  var r = one('@media screen and (min-width: 1px) { a { color: red } @media print { b { } } }');
  assert_true(r instanceof CSSMediaRule);
  assert_true(r instanceof CSSConditionRule);
  assert_true(r instanceof CSSGroupingRule);
  assert_equals(r.type, CSSRule.MEDIA_RULE);
  assert_equals(r.conditionText, 'screen and (min-width: 1px)');
  assert_equals(r.media.mediaText, 'screen and (min-width: 1px)');
  assert_equals(r.media, r.media);
  assert_equals(r.cssRules.length, 2);
  assert_equals(r.cssRules[0].parentRule, r);
  assert_equals(r.cssRules[1].parentRule, r);
  assert_equals(r.cssRules[1].conditionText, 'print');
  r.media.mediaText = 'tv';
  assert_equals(r.conditionText, 'tv');
  r.media = 'all';
  assert_equals(r.media.mediaText, 'all');
  assert_equals(typeof r.matches, 'boolean');
  assert_equals(r.cssText, '@media all {\n  a { color: red; }\n  @media print {\n  b { }\n}\n}', 'Blink formats nested rule text one per line');
  assert_equals(r.insertRule('c { }', 1), 1);
  assert_equals(r.cssRules[1].selectorText, 'c');
  r.deleteRule(1);
  assert_throws_dom('IndexSizeError', function() { r.insertRule('d { }', 5); });
  assert_throws_dom('SyntaxError', function() { r.insertRule('', 0); });
  assert_throws_dom('HierarchyRequestError', function() { r.insertRule('@import url(x);', 0); }) ;
}, 'CSSMediaRule');

test(function() {
  assert_equals(one('@media all { }').matches, true);
  assert_equals(one('@media not all { }').matches, false);
  assert_equals(one('@media (min-width: 99999px) { }').matches, false);
  assert_equals(one('@media (min-width: 0px) { }').matches, true);
}, 'CSSMediaRule.matches');

test(function() {
  var r = one('@supports (display: grid) and (not (foo: bar)) { a { display: grid } }');
  assert_true(r instanceof CSSSupportsRule);
  assert_true(r instanceof CSSConditionRule);
  assert_equals(r.type, CSSRule.SUPPORTS_RULE);
  assert_equals(r.conditionText, '(display: grid) and (not (foo: bar))');
  assert_equals(r.matches, true);
  assert_equals(r.cssRules.length, 1);
  assert_equals(one('@supports (foo: bar) { }').matches, false);
  assert_equals(r.cssText, '@supports (display: grid) and (not (foo: bar)) {\n  a { display: grid; }\n}');
}, 'CSSSupportsRule');

test(function() {
  var r = one('@container card (min-width: 100px) { a { color: red } }');
  assert_true(r instanceof CSSContainerRule);
  assert_true(r instanceof CSSConditionRule);
  assert_equals(r.containerName, 'card');
  assert_equals(r.containerQuery, '(min-width: 100px)');
  assert_equals(r.conditionText, 'card (min-width: 100px)');
  assert_equals(r.cssRules.length, 1);
  var c = r.conditions;
  assert_true(Array.isArray(c));
  assert_true(Object.isFrozen(c));
  assert_equals(c.length, 1);
  assert_equals(c[0].name, 'card');
  assert_equals(c[0].query, '(min-width: 100px)');
  var u = one('@container (min-width: 100px) { }');
  assert_equals(u.containerName, '');
}, 'CSSContainerRule');

test(function() {
  var rs = rulesOf('@layer base, theme.dark; @layer base { a { color: red } } @layer { b { } }');
  assert_true(rs[0] instanceof CSSLayerStatementRule);
  assert_array_equals(rs[0].nameList, ['base', 'theme.dark']);
  assert_true(Object.isFrozen(rs[0].nameList));
  assert_equals(rs[0].cssText, '@layer base, theme.dark;');
  assert_true(rs[1] instanceof CSSLayerBlockRule);
  assert_true(rs[1] instanceof CSSGroupingRule);
  assert_equals(rs[1].name, 'base');
  assert_equals(rs[1].cssRules.length, 1);
  assert_equals(rs[2].name, '');
  rs[1].insertRule('c { }', 0);
  assert_equals(rs[1].cssRules.length, 2);
}, 'CSSLayerStatementRule and CSSLayerBlockRule');

test(function() {
  var r = one('@scope (.a) to (.b) { img { border: 1px solid } }');
  assert_true(r instanceof CSSScopeRule);
  assert_equals(r.start, '.a');
  assert_equals(r.end, '.b');
  assert_equals(r.cssRules.length, 1);
  var r2 = one('@scope { p { } }');
  assert_equals(r2.start, null);
  assert_equals(r2.end, null);
  var r3 = one('@scope (.x) { p { } }');
  assert_equals(r3.start, '.x'); assert_equals(r3.end, null);
}, 'CSSScopeRule');

test(function() {
  var r = one('@starting-style { a { opacity: 0 } }');
  assert_true(r instanceof CSSStartingStyleRule);
  assert_true(r instanceof CSSGroupingRule);
  assert_equals(r.cssRules.length, 1);
  assert_equals(r.cssText, '@starting-style {\n  a { opacity: 0; }\n}');
}, 'CSSStartingStyleRule');

test(function() {
  var r = one('@keyframes spin { from { opacity: 0 } 50%, 60% { opacity: .5 } to { opacity: 1 } }');
  assert_true(r instanceof CSSKeyframesRule);
  assert_equals(r.type, CSSRule.KEYFRAMES_RULE);
  assert_equals(r.name, 'spin');
  assert_equals(r.length, 3);
  assert_equals(r.cssRules.length, 3);
  assert_true(r[0] instanceof CSSKeyframeRule);
  assert_equals(r[0], r.cssRules[0]);
  assert_equals(r[3], undefined);
  assert_equals(r[1].keyText, '50%, 60%');
  assert_equals(r[0].keyText, '0%');
  assert_equals(r[0].type, CSSRule.KEYFRAME_RULE);
  assert_equals(r[0].style.opacity, '0');
  assert_equals(r[0].style.parentRule, r[0]);
  assert_equals(r[0].parentRule, r);
  assert_equals(r.findRule('50%, 60%'), r[1]);
  assert_equals(r.findRule('100%'), r[2], 'to == 100%');
  assert_equals(r.findRule('20%'), null);
  r.appendRule('75% { opacity: .75 }');
  assert_equals(r.length, 4);
  assert_equals(r[3].keyText, '75%');
  r.deleteRule('75%');
  assert_equals(r.length, 3);
  r.deleteRule('99%');
  assert_equals(r.length, 3, 'deleting a missing keyframe does nothing');
  r.name = 'other';
  assert_equals(r.name, 'other');
  r[0].keyText = '10%';
  assert_equals(r[0].keyText, '10%');
  assert_throws_dom('SyntaxError', function() { r[0].keyText = 'foo'; });
  assert_throws_dom('SyntaxError', function() { r[0].keyText = '200%'; });
  assert_equals(r[0].keyText, '10%');
  r[0].style = 'color: red';
  assert_equals(r[0].style.cssText, 'color: red;', '[PutForwards=cssText]');
  assert_equals(r.cssText.indexOf('@keyframes other {'), 0);
  assert_equals(Array.prototype.map.call(r, function(k) { return k.keyText; }).length, 3, 'array-like through the indexed getter');
}, 'CSSKeyframesRule and CSSKeyframeRule');

test(function() {
  var r = one('@font-face { font-family: Foo; src: url(a.woff2) format("woff2"); font-weight: 400 700 }');
  assert_true(r instanceof CSSFontFaceRule);
  assert_equals(r.type, CSSRule.FONT_FACE_RULE);
  assert_equals(r.style.fontFamily, 'Foo');
  assert_equals(r.style.getPropertyValue('font-weight'), '400 700');
  assert_equals(r.style.getPropertyValue('src'), 'url("a.woff2") format("woff2")');
  assert_equals(r.style.parentRule, r);
  assert_equals(r.style.length, 3);
  assert_equals(r.style, r.style);
  r.style.setProperty('font-style', 'italic');
  assert_equals(r.style.getPropertyValue('font-style'), 'italic');
  r.style = 'font-family: Bar; src: local(x)';
  assert_equals(r.style.getPropertyValue('font-family'), 'Bar');
  assert_equals(r.style.getPropertyValue('font-weight'), '');
}, 'CSSFontFaceRule');

test(function() {
  var s = new CSSStyleSheet();
  s.replaceSync('@namespace svg url(http://www.w3.org/2000/svg); @namespace url(http://www.w3.org/1999/xhtml);');
  var a = s.cssRules[0], b = s.cssRules[1];
  assert_true(a instanceof CSSNamespaceRule);
  assert_equals(a.type, CSSRule.NAMESPACE_RULE);
  assert_equals(a.prefix, 'svg');
  assert_equals(a.namespaceURI, 'http://www.w3.org/2000/svg');
  assert_equals(b.prefix, '');
  assert_equals(a.cssText, '@namespace svg url("http://www.w3.org/2000/svg");');
}, 'CSSNamespaceRule');

test(function() {
  var r = one('@page :first { margin: 1in; @top-left { content: "x" } size: A4 }');
  assert_true(r instanceof CSSPageRule);
  assert_equals(r.type, CSSRule.PAGE_RULE);
  assert_equals(r.selectorText, ':first');
  assert_equals(r.style.marginTop, '1in');
  assert_equals(r.cssRules.length, 1);
  assert_true(r.cssRules[0] instanceof CSSMarginRule);
  assert_equals(r.cssRules[0].name, 'top-left');
  assert_equals(r.cssRules[0].type, CSSRule.MARGIN_RULE);
  assert_equals(r.cssRules[0].style.content, '"x"');
  r.selectorText = ':left';
  assert_equals(r.selectorText, ':left');
  r.selectorText = 'bogus bogus';
  assert_equals(r.selectorText, ':left');
}, 'CSSPageRule and CSSMarginRule');

test(function() {
  var r = one('@counter-style thumbs { system: cyclic; symbols: "\\1F44D"; suffix: " "; speak-as: bullets }');
  assert_true(r instanceof CSSCounterStyleRule);
  assert_equals(r.type, CSSRule.COUNTER_STYLE_RULE);
  assert_equals(r.name, 'thumbs');
  assert_equals(r.system, 'cyclic');
  assert_equals(r.suffix, '" "');
  assert_equals(r.speakAs, 'bullets');
  assert_equals(r.pad, '');
  assert_equals(r.fallback, '');
  assert_equals(r.cssText.indexOf('@counter-style thumbs {'), 0);
}, 'CSSCounterStyleRule');

test(function() {
  var r = one('@property --my-color { syntax: "<color>"; inherits: false; initial-value: #c0ffee }');
  assert_true(r instanceof CSSPropertyRule);
  assert_equals(r.name, '--my-color');
  assert_true(/<color>/.test(r.syntax), r.syntax);
  assert_equals(r.inherits, false);
  assert_equals(r.initialValue, '#c0ffee');
  var r2 = one('@property --x { syntax: "*"; inherits: true }');
  assert_equals(r2.initialValue, null);
  assert_equals(r2.inherits, true);
}, 'CSSPropertyRule');

test(function() {
  var r = one('@font-palette-values --p { font-family: Foo; base-palette: 1; override-colors: 0 red }');
  assert_true(r instanceof CSSFontPaletteValuesRule);
  assert_equals(r.name, '--p');
  assert_equals(r.fontFamily, 'Foo');
  assert_equals(r.basePalette, '1');
  assert_equals(r.overrideColors, '0 red');
}, 'CSSFontPaletteValuesRule');

test(function() {
  var r = one('@font-feature-values Foo { @swash { fancy: 1 } }');
  assert_true(r instanceof CSSFontFeatureValuesRule);
  assert_equals(r.type, CSSRule.FONT_FEATURE_VALUES_RULE);
  assert_equals(r.fontFamily, 'Foo');
  r.fontFamily = 'Bar';
}, 'CSSFontFeatureValuesRule');

test(function() {
  var rs = rulesOf('@position-try --pt { top: anchor(bottom); width: 5px } @view-transition { navigation: auto }');
  assert_true(rs[0] instanceof CSSPositionTryRule);
  assert_equals(rs[0].name, '--pt');
  assert_equals(rs[0].style.width, '5px');
  assert_true(rs[1] instanceof CSSViewTransitionRule);
  assert_equals(rs[1].navigation, 'auto');
  assert_equals(rs[1].types.length, 0);
}, 'CSSPositionTryRule and CSSViewTransitionRule');

test(function() {
  var rs = rulesOf('@function --f(--a <length>, --b: 1px) returns <length> { --c: 2; result: calc(var(--a) + var(--b)); }');
  var f = rs[0];
  assert_true(f instanceof CSSFunctionRule);
  assert_true(f instanceof CSSGroupingRule);
  assert_equals(f.name, '--f');
  assert_equals(f.returnType, '<length>');
  var p = f.getParameters();
  assert_equals(p.length, 2);
  assert_equals(p[0].name, '--a');
  assert_equals(p[0].type, '<length>');
  assert_false('defaultValue' in p[0]);
  assert_equals(p[1].name, '--b');
  assert_equals(p[1].defaultValue, '1px');
  assert_true(f.cssRules.length >= 1);
  assert_true(f.cssRules[f.cssRules.length - 1] instanceof CSSFunctionDeclarations);
  assert_equals(f.cssRules[f.cssRules.length - 1].style.getPropertyValue('--c'), '2');
}, 'CSSFunctionRule and CSSFunctionDeclarations');

test(function() {
  var rs = rulesOf('a { } @media print { } @unknown foo; @import url(x); b { }');
  assert_equals(rs.length, 3, 'unknown at-rules are dropped, a late @import too');
  var cssTexts = Array.prototype.map.call(rs, function(r) { return r.type; });
  assert_array_equals(cssTexts, [1, 4, 1]);
}, 'rule list with dropped rules');

test(function() {
  var r = one('a { color: red }');
  var d = Object.getOwnPropertyDescriptor(CSSRule.prototype, 'parentStyleSheet');
  assert_throws_js(TypeError, function() { d.get.call({}); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(CSSStyleRule.prototype, 'selectorText').get.call(one('@media all {}')); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(CSSConditionRule.prototype, 'conditionText').get.call(r); });
  assert_equals(Object.getOwnPropertyDescriptor(CSSConditionRule.prototype, 'conditionText').get.call(one('@media print {}')), 'print');
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(CSSKeyframesRule.prototype, 'length').get.call(r); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(CSSStyleRule.prototype, 'style').get.call({}); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(CSSStyleRule.prototype, 'style').set.call({}, 'a:b'); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'style').get.call(r); });
}, 'brand checks on rule members');

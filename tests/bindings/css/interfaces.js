// CSSOM interface objects, prototype chains and legacy constants (cssom.idl, css-conditional*, css-animations,
// css-cascade*, css-counter-styles, css-fonts*, css-properties-values-api). Hand-written; shaped after
// web-platform-tests css/cssom/interfaces.html, css/css-conditional/js/*-interfaces.
var chains = {
  StyleSheet: null, CSSStyleSheet: 'StyleSheet', StyleSheetList: null, MediaList: null, CSSRuleList: null,
  CSSRule: null, CSSStyleRule: 'CSSGroupingRule', CSSGroupingRule: 'CSSRule', CSSImportRule: 'CSSRule',
  CSSMediaRule: 'CSSConditionRule', CSSConditionRule: 'CSSGroupingRule', CSSSupportsRule: 'CSSConditionRule',
  CSSContainerRule: 'CSSConditionRule', CSSPageRule: 'CSSGroupingRule', CSSMarginRule: 'CSSRule',
  CSSNamespaceRule: 'CSSRule', CSSLayerBlockRule: 'CSSGroupingRule', CSSLayerStatementRule: 'CSSRule',
  CSSScopeRule: 'CSSGroupingRule', CSSStartingStyleRule: 'CSSGroupingRule', CSSNestedDeclarations: 'CSSRule',
  CSSKeyframesRule: 'CSSRule', CSSKeyframeRule: 'CSSRule', CSSFontFaceRule: 'CSSRule',
  CSSFontFeatureValuesRule: 'CSSRule', CSSFontPaletteValuesRule: 'CSSRule', CSSCounterStyleRule: 'CSSRule',
  CSSPropertyRule: 'CSSRule', CSSViewTransitionRule: 'CSSRule', CSSPositionTryRule: 'CSSRule',
  CSSFunctionRule: 'CSSGroupingRule', CSSFunctionDeclarations: 'CSSRule',
  CSSStyleDeclaration: null, CSSStyleProperties: 'CSSStyleDeclaration', CSSPageDescriptors: 'CSSStyleDeclaration',
  CSSFontFaceDescriptors: 'CSSStyleDeclaration', CSSPositionTryDescriptors: 'CSSStyleDeclaration',
  CSSFunctionDescriptors: 'CSSStyleDeclaration',
};

Object.keys(chains).forEach(function(name) {
  test(function() {
    var ctor = self[name];
    assert_equals(typeof ctor, 'function', name + ' is exposed');
    assert_equals(ctor.name, name);
    assert_equals(Object.prototype.toString.call(ctor.prototype), '[object ' + name + ']');
    var d = Object.getOwnPropertyDescriptor(self, name);
    assert_true(d.writable); assert_false(d.enumerable); assert_true(d.configurable);
    assert_equals(Object.getOwnPropertyDescriptor(ctor, 'prototype').writable, false);
    if (chains[name]) {
      assert_equals(Object.getPrototypeOf(ctor), self[chains[name]], 'interface object parent');
      assert_equals(Object.getPrototypeOf(ctor.prototype), self[chains[name]].prototype, 'prototype parent');
    } else {
      assert_equals(Object.getPrototypeOf(ctor), Function.prototype);
    }
  }, name + ' interface object and prototype chain');
});

test(function() {
  ['CSSRule', 'CSSRuleList', 'CSSStyleDeclaration', 'CSSStyleProperties', 'MediaList', 'StyleSheet', 'StyleSheetList',
   'CSSGroupingRule', 'CSSStyleRule', 'CSSMediaRule', 'CSSFontFaceDescriptors'].forEach(function(n) {
    assert_throws_js(TypeError, function() { new self[n](); }, 'new ' + n);
    assert_throws_js(TypeError, function() { self[n](); }, n + '()');
  });
}, 'interfaces without constructors throw');

test(function() {
  var sheet = new CSSStyleSheet();
  assert_true(sheet instanceof CSSStyleSheet);
  assert_true(sheet instanceof StyleSheet);
  assert_throws_js(TypeError, function() { CSSStyleSheet(); }, 'CSSStyleSheet() without new');
  assert_equals(CSSStyleSheet.length, 0);
}, 'CSSStyleSheet is constructible');

test(function() {
  var expected = {STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4, FONT_FACE_RULE: 5, PAGE_RULE: 6,
                  KEYFRAMES_RULE: 7, KEYFRAME_RULE: 8, MARGIN_RULE: 9, NAMESPACE_RULE: 10, COUNTER_STYLE_RULE: 11,
                  SUPPORTS_RULE: 12, FONT_FEATURE_VALUES_RULE: 14};
  Object.keys(expected).forEach(function(k) {
    assert_equals(CSSRule[k], expected[k], 'CSSRule.' + k);
    assert_equals(CSSRule.prototype[k], expected[k], 'CSSRule.prototype.' + k);
    var d = Object.getOwnPropertyDescriptor(CSSRule, k);
    assert_false(d.writable); assert_true(d.enumerable); assert_false(d.configurable);
  });
}, 'CSSRule constants');

test(function() {
  var protoNames = Object.getOwnPropertyNames(CSSStyleSheet.prototype);
  ['ownerRule', 'cssRules', 'insertRule', 'deleteRule', 'replace', 'replaceSync', 'rules', 'addRule', 'removeRule']
    .forEach(function(n) { assert_true(protoNames.indexOf(n) >= 0, n); });
  var sp = Object.getOwnPropertyNames(StyleSheet.prototype);
  ['type', 'href', 'ownerNode', 'parentStyleSheet', 'title', 'media', 'disabled'].forEach(function(n) {
    assert_true(sp.indexOf(n) >= 0, n);
    var d = Object.getOwnPropertyDescriptor(StyleSheet.prototype, n);
    assert_equals(typeof d.get, 'function'); assert_true(d.enumerable); assert_true(d.configurable);
    // [PutForwards=mediaText] gives `media` a setter.
    assert_equals(typeof d.set, (n === 'disabled' || n === 'media') ? 'function' : 'undefined', n + ' setter');
  });
}, 'attributes live on the prototypes as accessors');

test(function() {
  assert_equals(typeof CSS, 'object');
  assert_equals(Object.prototype.toString.call(CSS), '[object CSS]');
  ['escape', 'supports', 'registerProperty'].forEach(function(n) {
    var d = Object.getOwnPropertyDescriptor(CSS, n);
    assert_equals(typeof d.value, 'function', n);
    assert_true(d.enumerable); assert_true(d.writable); assert_true(d.configurable);
  });
  assert_equals(CSS.escape.length, 1);
  assert_equals(CSS.supports.length, 1);
  assert_equals(CSS.registerProperty.length, 1);
}, 'CSS namespace object');

test(function() {
  var e = Object.getOwnPropertyDescriptor(Document.prototype, 'styleSheets');
  assert_equals(typeof e.get, 'function'); assert_equals(e.set, undefined);
  var a = Object.getOwnPropertyDescriptor(Document.prototype, 'adoptedStyleSheets');
  assert_equals(typeof a.get, 'function'); assert_equals(typeof a.set, 'function');
  assert_equals(typeof Object.getOwnPropertyDescriptor(ShadowRoot.prototype, 'styleSheets').get, 'function');
  assert_equals(typeof Object.getOwnPropertyDescriptor(ShadowRoot.prototype, 'adoptedStyleSheets').get, 'function');
  assert_equals(typeof Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'style').get, 'function');
  assert_equals(typeof Object.getOwnPropertyDescriptor(HTMLLinkElement.prototype, 'sheet').get, 'function');
  assert_equals(typeof Object.getOwnPropertyDescriptor(HTMLStyleElement.prototype, 'sheet').get, 'function');
}, 'members of the DocumentOrShadowRoot, ElementCSSInlineStyle and LinkStyle mixins');

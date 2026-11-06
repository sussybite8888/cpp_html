// CSSStyleSheet, StyleSheet, StyleSheetList, document.styleSheets, LinkStyle.sheet, MediaList and CSSRuleList
// (CSSOM sections 4.2, 6.1-6.3). Hand-written after web-platform-tests css/cssom/CSSStyleSheet.html,
// cssom/StyleSheet-*.html, cssom/MediaList.html, cssom/insertRule-*.html.
function styleEl(text, attrs) {
  var s = document.createElement('style');
  if (attrs) for (var k in attrs) s.setAttribute(k, attrs[k]);
  s.textContent = text;
  document.head.appendChild(s);
  return s;
}
var added = [];
function sheetOf(text, attrs) { var s = styleEl(text, attrs); added.push(s); return s.sheet; }
add_completion_callback(function() { added.forEach(function(s) { s.remove(); }); });

test(function() {
  var before = document.styleSheets.length;
  var el = styleEl('a { color: red } b { color: blue }');
  added.push(el);
  var sheet = el.sheet;
  assert_true(sheet instanceof CSSStyleSheet);
  assert_equals(document.styleSheets.length, before + 1);
  assert_equals(document.styleSheets[before], sheet);
  assert_equals(document.styleSheets.item(before), sheet);
  assert_equals(document.styleSheets.item(before + 1), null);
  assert_equals(document.styleSheets[before + 1], undefined);
  assert_equals(document.styleSheets, document.styleSheets, '[SameObject]');
  assert_true(document.styleSheets instanceof StyleSheetList);
  assert_equals(sheet.ownerNode, el);
  assert_equals(sheet.type, 'text/css');
  assert_equals(sheet.href, null);
  assert_equals(sheet.title, null);
  assert_equals(sheet.parentStyleSheet, null);
  assert_equals(sheet.ownerRule, null);
  assert_equals(sheet.disabled, false);
  assert_equals(sheet.cssRules.length, 2);
  assert_equals(sheet.cssRules, sheet.cssRules, '[SameObject]');
  assert_equals(sheet.rules, sheet.cssRules.length === 2 ? sheet.rules : null);
  assert_equals(sheet.rules.length, 2);
}, 'a style element creates a style sheet in document.styleSheets');

test(function() {
  var el = styleEl('a { color: red }');
  var sheet = el.sheet;
  el.remove();
  assert_equals(sheet.ownerNode, null, 'removed owner');
  assert_equals(el.sheet, null);
  assert_equals(sheet.cssRules.length, 1, 'rules stay accessible');
  var n = document.styleSheets.length;
  document.head.appendChild(el);
  assert_equals(document.styleSheets.length, n + 1);
  assert_true(el.sheet !== sheet, 'a new sheet is created on re-insertion');
  el.remove();
}, 'removal and re-insertion of the owner node');

test(function() {
  var s = sheetOf('a { color: red }', {title: 'T', media: 'screen and (min-width: 1px)'});
  assert_equals(s.title, 'T');
  assert_equals(s.media.mediaText, 'screen and (min-width: 1px)');
  assert_equals(s.media.length, 1);
  assert_equals(s.media[0], 'screen and (min-width: 1px)');
  assert_equals(s.media, s.media, '[SameObject]');
  assert_true(s.media instanceof MediaList);
  s.media = 'print';
  assert_equals(s.media.mediaText, 'print', '[PutForwards=mediaText]');
  s.media.mediaText = null;
  assert_equals(s.media.mediaText, '', '[LegacyNullToEmptyString]');
  s.media.appendMedium('screen');
  s.media.appendMedium('print');
  s.media.appendMedium('screen');
  assert_equals(s.media.mediaText, 'screen, print', 'a duplicate is not appended');
  assert_equals(String(s.media), 'screen, print', 'stringifier');
  s.media.deleteMedium('SCREEN');
  assert_equals(s.media.mediaText, 'print');
  assert_throws_dom('NotFoundError', function() { s.media.deleteMedium('tv'); });
  assert_equals(s.media.item(0), 'print');
  assert_equals(s.media.item(1), null);
  assert_equals(s.media[1], undefined);
  assert_throws_js(TypeError, function() { s.media.appendMedium(); });
}, 'media and title');

test(function() {
  var s = sheetOf('a { color: red }');
  s.disabled = true;
  assert_equals(s.disabled, true);
  s.disabled = false;
  assert_equals(s.disabled, false);
  s.disabled = 'yes';
  assert_equals(s.disabled, true);
  assert_equals(s.ownerNode.sheet, s);
}, 'disabled');

test(function() {
  var s = sheetOf('a { color: red } b { color: blue }');
  assert_equals(s.insertRule('c { color: green }', 1), 1);
  assert_equals(s.cssRules.length, 3);
  assert_equals(s.cssRules[1].selectorText, 'c');
  assert_equals(s.insertRule('d { }'), 0, 'index defaults to 0');
  assert_equals(s.cssRules[0].selectorText, 'd');
  assert_equals(s.cssRules.length, 4);
  s.deleteRule(0);
  assert_equals(s.cssRules.length, 3);
  assert_equals(s.cssRules.item(0).selectorText, 'a');
  assert_equals(s.cssRules.item(3), null);
  assert_equals(s.cssRules[3], undefined);
  s.deleteRule(2);
  assert_equals(s.cssRules.length, 2);
  s.insertRule('@media print { e { color: red } }', 2);
  assert_equals(s.cssRules[2].type, CSSRule.MEDIA_RULE);
  assert_equals(s.cssRules[2].cssRules[0].selectorText, 'e');
}, 'insertRule and deleteRule');

test(function() {
  var s = sheetOf('a { color: red }');
  assert_throws_dom('IndexSizeError', function() { s.insertRule('b { }', 2); });
  assert_throws_dom('IndexSizeError', function() { s.deleteRule(1); });
  assert_throws_dom('IndexSizeError', function() { s.deleteRule(4294967295); });
  assert_throws_dom('SyntaxError', function() { s.insertRule('', 0); });
  assert_throws_dom('SyntaxError', function() { s.insertRule('a { } b { }', 0); }, 'two rules');
}, 'insertRule / deleteRule errors');

test(function() {
  var s = sheetOf('@import url(x.css); @namespace svg url(http://www.w3.org/2000/svg); a { }');
  assert_throws_dom('HierarchyRequestError', function() { s.insertRule('@import url(y.css);', 3); }, '@import after a style rule');
  assert_throws_dom('InvalidStateError', function() { s.insertRule('@namespace q url(z);', 3); }, '@namespace after a style rule');
}, 'insertRule HierarchyRequestError / InvalidStateError');

test(function() {
  var s = sheetOf('a { color: red }');
  assert_throws_js(TypeError, function() { s.insertRule(); });
  assert_throws_js(TypeError, function() { s.deleteRule(); });
  assert_equals(s.addRule('b', 'color: blue'), -1);
  assert_equals(s.cssRules.length, 2);
  assert_equals(s.cssRules[1].cssText, 'b { color: blue; }');
  assert_equals(s.addRule('c', 'color: red', 0), -1);
  assert_equals(s.cssRules[0].selectorText, 'c');
  s.removeRule(0);
  assert_equals(s.cssRules.length, 2);
  s.removeRule();
  assert_equals(s.cssRules.length, 1);
}, 'addRule and removeRule (legacy)');

test(function() {
  var s = sheetOf('a { color: red }');
  var list = s.cssRules;
  var rule = list[0];
  s.insertRule('b { }', 0);
  assert_equals(list.length, 2, 'the list is live');
  assert_equals(s.cssRules, list);
  assert_equals(list[1], rule, 'rule objects keep identity');
  assert_equals(rule.parentStyleSheet, s);
  s.deleteRule(1);
  assert_equals(rule.parentStyleSheet, null, 'a removed rule has no parent sheet');
  assert_equals(rule.parentRule, null);
  assert_equals(list.length, 1);
}, 'CSSRuleList is live and removed rules are detached');

test(function() {
  var l = document.styleSheets;
  var n = l.length;
  var a = styleEl('a{}'), b = styleEl('b{}');
  added.push(a, b);
  assert_equals(l.length, n + 2, 'the list is live');
  document.head.insertBefore(b, a);
  assert_equals(l[n], b.sheet, 'tree order');
  assert_equals(l[n + 1], a.sheet);
  a.remove();
  assert_equals(l.length, n + 1);
}, 'document.styleSheets is live and in tree order');

test(function() {
  var host = document.createElement('div');
  document.body.appendChild(host);
  var root = host.attachShadow({mode: 'open'});
  assert_equals(root.styleSheets.length, 0);
  var s = document.createElement('style');
  s.textContent = ':host { color: red }';
  root.appendChild(s);
  assert_equals(root.styleSheets.length, 1);
  assert_equals(root.styleSheets[0], s.sheet);
  assert_equals(root.styleSheets, root.styleSheets);
  assert_true(root.styleSheets !== document.styleSheets);
  host.remove();
}, 'shadowRoot.styleSheets');

test(function() {
  var link = document.createElement('link');
  link.rel = 'stylesheet';
  assert_equals(link.sheet, null, 'not connected: no sheet');
  var other = document.createElement('div');
  assert_equals(other.sheet, undefined, 'only link and style have LinkStyle');
  var pi = document.createProcessingInstruction('xml-stylesheet', 'href="x.css"');
  assert_equals(pi.sheet, null, 'ProcessingInstruction includes LinkStyle');
}, 'LinkStyle.sheet');

test(function() {
  var s = sheetOf('a { color: red }');
  var p = Object.getOwnPropertyDescriptor(StyleSheet.prototype, 'ownerNode').get;
  assert_throws_js(TypeError, function() { p.call({}); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(StyleSheet.prototype, 'media').get.call(document); });
  assert_throws_js(TypeError, function() { CSSStyleSheet.prototype.insertRule.call({}, 'a{}', 0); });
  assert_throws_js(TypeError, function() { CSSRuleList.prototype.item.call(s, 0); });
  assert_throws_js(TypeError, function() { StyleSheetList.prototype.item.call(s, 0); });
  assert_throws_js(TypeError, function() { MediaList.prototype.item.call(s, 0); });
}, 'brand checks');

test(function() {
  var s = sheetOf('@import url("data:text/css,a%7Bcolor%3Ared%7D"); b { }');
  var imp = s.cssRules[0];
  assert_true(imp instanceof CSSImportRule);
  assert_equals(imp.href, 'data:text/css,a%7Bcolor%3Ared%7D');
  assert_equals(imp.parentStyleSheet, s);
  assert_true(imp.media instanceof MediaList);
  assert_equals(imp.media.mediaText, '');
  assert_equals(imp.layerName, null);
  assert_equals(imp.supportsText, null);
}, 'CSSImportRule');

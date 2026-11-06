// Reflected content attributes of the html-elements-core interfaces (HTML §2.6.1). The table is generated from the
// IDL: every [Reflect] attribute of HTMLElement, the metadata, sectioning, text-level, table and obsolete interfaces and
// ARIAMixin as [tag, IDL name, content attribute, kind], kind = s string, n nullable string, b boolean, l long, u unsigned long.
var REFLECT = [
  ['span','title','title','s'],['span','lang','lang','s'],['span','inert','inert','b'],['span','accessKey','accesskey','s'],
  ['span','autofocus','autofocus','b'],
  ['html','version','version','s'],
  ['base','target','target','s'],
  ['link','rel','rel','s'],['link','media','media','s'],['link','integrity','integrity','s'],['link','hreflang','hreflang','s'],['link','type','type','s'],
  ['link','imageSrcset','imagesrcset','s'],['link','imageSizes','imagesizes','s'],['link','disabled','disabled','b'],['link','charset','charset','s'],['link','rev','rev','s'],
  ['link','target','target','s'],
  ['meta','name','name','s'],['meta','httpEquiv','http-equiv','s'],['meta','content','content','s'],['meta','media','media','s'],['meta','scheme','scheme','s'],
  ['style','media','media','s'],['style','type','type','s'],
  ['body','text','text','s'],['body','link','link','s'],['body','vLink','vlink','s'],['body','aLink','alink','s'],['body','bgColor','bgcolor','s'],['body','background','background','s'],
  ['h1','align','align','s'],
  ['p','align','align','s'],
  ['hr','align','align','s'],['hr','color','color','s'],['hr','noShade','noshade','b'],['hr','size','size','s'],['hr','width','width','s'],
  ['pre','width','width','l'],
  ['ol','reversed','reversed','b'],['ol','type','type','s'],['ol','compact','compact','b'],
  ['ul','compact','compact','b'],['ul','type','type','s'],
  ['menu','compact','compact','b'],
  ['li','value','value','l'],['li','type','type','s'],
  ['dl','compact','compact','b'],
  ['div','align','align','s'],
  ['a','download','download','s'],['a','ping','ping','s'],['a','rel','rel','s'],['a','coords','coords','s'],['a','charset','charset','s'],['a','name','name','s'],
  ['a','rev','rev','s'],['a','shape','shape','s'],['a','hreflang','hreflang','s'],['a','type','type','s'],['a','target','target','s'],
  ['data','value','value','s'],
  ['time','dateTime','datetime','s'],
  ['br','clear','clear','s'],
  ['ins','dateTime','datetime','s'],
  ['table','align','align','s'],['table','border','border','s'],['table','frame','frame','s'],['table','rules','rules','s'],['table','summary','summary','s'],
  ['table','width','width','s'],['table','bgColor','bgcolor','s'],['table','cellPadding','cellpadding','s'],['table','cellSpacing','cellspacing','s'],
  ['caption','align','align','s'],
  ['col','align','align','s'],['col','ch','char','s'],['col','chOff','charoff','s'],['col','vAlign','valign','s'],['col','width','width','s'],
  ['tbody','align','align','s'],['tbody','ch','char','s'],['tbody','chOff','charoff','s'],['tbody','vAlign','valign','s'],
  ['tr','align','align','s'],['tr','ch','char','s'],['tr','chOff','charoff','s'],['tr','vAlign','valign','s'],['tr','bgColor','bgcolor','s'],
  ['td','headers','headers','s'],['td','abbr','abbr','s'],['td','align','align','s'],['td','axis','axis','s'],['td','height','height','s'],['td','width','width','s'],
  ['td','ch','char','s'],['td','chOff','charoff','s'],['td','noWrap','nowrap','b'],['td','vAlign','valign','s'],['td','bgColor','bgcolor','s'],
  ['marquee','behavior','behavior','s'],['marquee','bgColor','bgcolor','s'],['marquee','direction','direction','s'],['marquee','height','height','s'],['marquee','hspace','hspace','u'],
  ['marquee','trueSpeed','truespeed','b'],['marquee','vspace','vspace','u'],['marquee','width','width','s'],
  ['frameset','cols','cols','s'],['frameset','rows','rows','s'],
  ['dir','compact','compact','b'],
  ['font','color','color','s'],['font','face','face','s'],['font','size','size','s'],
  ['param','name','name','s'],['param','value','value','s'],['param','type','type','s'],['param','valueType','valuetype','s'],
  ['div','role','role','n'],['div','ariaAtomic','aria-atomic','n'],['div','ariaAutoComplete','aria-autocomplete','n'],['div','ariaBrailleLabel','aria-braillelabel','n'],
  ['div','ariaBrailleRoleDescription','aria-brailleroledescription','n'],['div','ariaBusy','aria-busy','n'],['div','ariaChecked','aria-checked','n'],['div','ariaColCount','aria-colcount','n'],
  ['div','ariaColIndex','aria-colindex','n'],['div','ariaColIndexText','aria-colindextext','n'],['div','ariaColSpan','aria-colspan','n'],['div','ariaCurrent','aria-current','n'],
  ['div','ariaDescription','aria-description','n'],['div','ariaDisabled','aria-disabled','n'],['div','ariaExpanded','aria-expanded','n'],['div','ariaHasPopup','aria-haspopup','n'],
  ['div','ariaHidden','aria-hidden','n'],['div','ariaInvalid','aria-invalid','n'],['div','ariaKeyShortcuts','aria-keyshortcuts','n'],['div','ariaLabel','aria-label','n'],
  ['div','ariaLevel','aria-level','n'],['div','ariaLive','aria-live','n'],['div','ariaModal','aria-modal','n'],['div','ariaMultiLine','aria-multiline','n'],
  ['div','ariaMultiSelectable','aria-multiselectable','n'],['div','ariaOrientation','aria-orientation','n'],['div','ariaPlaceholder','aria-placeholder','n'],
  ['div','ariaPosInSet','aria-posinset','n'],['div','ariaPressed','aria-pressed','n'],['div','ariaReadOnly','aria-readonly','n'],['div','ariaRelevant','aria-relevant','n'],
  ['div','ariaRequired','aria-required','n'],['div','ariaRoleDescription','aria-roledescription','n'],['div','ariaRowCount','aria-rowcount','n'],['div','ariaRowIndex','aria-rowindex','n'],
  ['div','ariaRowIndexText','aria-rowindextext','n'],['div','ariaRowSpan','aria-rowspan','n'],['div','ariaSelected','aria-selected','n'],['div','ariaSetSize','aria-setsize','n'],
  ['div','ariaSort','aria-sort','n'],['div','ariaValueMax','aria-valuemax','n'],['div','ariaValueMin','aria-valuemin','n'],['div','ariaValueNow','aria-valuenow','n'],
  ['div','ariaValueText','aria-valuetext','n'],
];

REFLECT.forEach(function(r) {
  var tag = r[0], prop = r[1], attr = r[2], kind = r[3];
  test(function() {
    var e = document.createElement(tag);
    assert_true(prop in e, prop + ' exists');
    if (kind === 'b') {
      assert_equals(e[prop], false, 'default');
      e[prop] = true;
      assert_equals(e.getAttribute(attr), '', 'true sets the empty string');
      assert_equals(e[prop], true);
      e[prop] = false;
      assert_false(e.hasAttribute(attr), 'false removes it');
      e.setAttribute(attr, 'anything');
      assert_equals(e[prop], true, 'any value is true');
    } else if (kind === 's' || kind === 'n') {
      assert_equals(e[prop], kind === 'n' ? null : '', 'default');
      e[prop] = 'abc';
      assert_equals(e.getAttribute(attr), 'abc');
      assert_equals(e[prop], 'abc');
      e.setAttribute(attr, ' x  y ');
      assert_equals(e[prop], ' x  y ', 'no whitespace processing');
      if (kind === 'n') {
        e[prop] = null;
        assert_equals(e.getAttribute(attr), null, 'null removes it');
        assert_equals(e[prop], null);
      }
    } else {
      assert_equals(e[prop], 0, 'default');
      e[prop] = 5;
      assert_equals(e.getAttribute(attr), '5');
      assert_equals(e[prop], 5);
      e.setAttribute(attr, '7');
      assert_equals(e[prop], 7);
      e.setAttribute(attr, 'junk');
      assert_equals(e[prop], 0, 'unparsable value: the default');
      e.setAttribute(attr, '-3');
      assert_equals(e[prop], kind === 'l' ? -3 : 0, 'negative value');
    }
  }, tag + '.' + prop + ' reflects ' + attr);
});

// [ReflectDefault] / [ReflectRange] attributes.
test(function() {
  var ol = document.createElement('ol');
  assert_equals(ol.start, 1);
  ol.start = -4; assert_equals(ol.getAttribute('start'), '-4'); assert_equals(ol.start, -4);
  ol.setAttribute('start', 'x'); assert_equals(ol.start, 1);
}, 'ol.start defaults to 1');

test(function() {
  var td = document.createElement('td');
  assert_equals(td.colSpan, 1); assert_equals(td.rowSpan, 1);
  td.setAttribute('colspan', '0'); assert_equals(td.colSpan, 1);
  td.setAttribute('colspan', '1001'); assert_equals(td.colSpan, 1000);
  td.setAttribute('colspan', '-2'); assert_equals(td.colSpan, 1);
  td.setAttribute('rowspan', '0'); assert_equals(td.rowSpan, 0);
  td.setAttribute('rowspan', '65535'); assert_equals(td.rowSpan, 65534);
  td.colSpan = 3; assert_equals(td.getAttribute('colspan'), '3');
  var col = document.createElement('col');
  assert_equals(col.span, 1);
  col.setAttribute('span', '2000'); assert_equals(col.span, 1000);
}, 'colSpan, rowSpan and span are clamped');

test(function() {
  var m = document.createElement('marquee');
  assert_equals(m.scrollAmount, 6); assert_equals(m.scrollDelay, 85);
  m.scrollAmount = 10; assert_equals(m.getAttribute('scrollamount'), '10');
  assert_equals(m.loop, -1);
  m.loop = 4; assert_equals(m.loop, 4);
  assert_throws_dom('IndexSizeError', function() { m.loop = 0; });
  m.start(); m.stop();
}, 'marquee defaults');

test(function() {
  // webref's IDL has headingOffset, headingReset and accessKeyLabel; Chrome 156 does not: the manifest hides them.
  var e = document.createElement('div');
  ['headingOffset', 'headingReset', 'accessKeyLabel'].forEach(function(n) { assert_false(n in e, n); });
}, 'members Chrome does not ship are hidden');

// The generated setter stores 0, not the default, for an unsigned long above 2147483647 (HTML §2.6.1 stores the default).
test(function() {
  var td = document.createElement('td');
  td.colSpan = 4294967295; assert_equals(td.getAttribute('colspan'), '1');
}, 'colSpan out of range of long stores the default');

// Enumerated attributes: missing and invalid value defaults, canonical keywords (HTML §2.6.1).
function enumerated(tag, prop, attr, cases, name) {
  test(function() {
    var e = document.createElement(tag);
    cases.forEach(function(c) {
      if (c[0] === null) e.removeAttribute(attr); else e.setAttribute(attr, c[0]);
      assert_equals(e[prop], c[1], prop + ' for ' + JSON.stringify(c[0]));
    });
  }, name || (tag + '.' + prop + ' enumerated'));
}
enumerated('div', 'dir', 'dir', [[null, ''], ['LTR', 'ltr'], ['rtl', 'rtl'], ['Auto', 'auto'], ['x', ''], ['', '']]);
enumerated('div', 'inputMode', 'inputmode', [[null, ''], ['Numeric', 'numeric'], ['decimal', 'decimal'], ['bad', '']]);
enumerated('div', 'enterKeyHint', 'enterkeyhint', [[null, ''], ['SEND', 'send'], ['previous', 'previous'], ['bad', '']]);
enumerated('div', 'autocapitalize', 'autocapitalize', [[null, ''], ['off', 'none'], ['On', 'sentences'], ['words', 'words'], ['characters', 'characters'], ['bad', 'sentences']]);
enumerated('div', 'writingSuggestions', 'writingsuggestions', [[null, 'true'], ['false', 'false'], ['', 'true'], ['bad', 'true']]);
enumerated('div', 'contentEditable', 'contenteditable', [[null, 'inherit'], ['', 'true'], ['TRUE', 'true'], ['false', 'false'], ['plaintext-only', 'plaintext-only'], ['bad', 'inherit']]);
enumerated('div', 'popover', 'popover', [[null, null], ['', 'auto'], ['AUTO', 'auto'], ['manual', 'manual'], ['hint', 'hint'], ['bad', 'manual']]);
enumerated('td', 'scope', 'scope', [[null, ''], ['ROW', 'row'], ['colgroup', 'colgroup'], ['auto', ''], ['bad', '']]);
enumerated('link', 'crossOrigin', 'crossorigin', [[null, null], ['', 'anonymous'], ['use-credentials', 'use-credentials'], ['bad', 'anonymous']]);
enumerated('link', 'as', 'as', [[null, ''], ['STYLE', 'style'], ['font', 'font'], ['worker', ''], ['bad', '']]);
enumerated('link', 'referrerPolicy', 'referrerpolicy', [[null, ''], ['ORIGIN', 'origin'], ['unsafe-url', 'unsafe-url'], ['bad', '']]);
enumerated('link', 'fetchPriority', 'fetchpriority', [[null, 'auto'], ['HIGH', 'high'], ['low', 'low'], ['bad', 'auto']]);
enumerated('a', 'referrerPolicy', 'referrerpolicy', [[null, ''], ['no-referrer', 'no-referrer'], ['bad', '']]);

test(function() {
  var e = document.createElement('div');
  assert_equals(e.hidden, false);
  e.hidden = true; assert_equals(e.getAttribute('hidden'), ''); assert_equals(e.hidden, true);
  e.hidden = 'until-found'; assert_equals(e.getAttribute('hidden'), 'until-found'); assert_equals(e.hidden, 'until-found');
  e.hidden = 'UNTIL-FOUND'; assert_equals(e.getAttribute('hidden'), 'until-found');
  e.hidden = false; assert_false(e.hasAttribute('hidden'));
  e.hidden = 'x'; assert_equals(e.getAttribute('hidden'), '');
  e.hidden = 0; assert_false(e.hasAttribute('hidden'));
  e.hidden = NaN; assert_false(e.hasAttribute('hidden'));
  e.hidden = 3; assert_true(e.hasAttribute('hidden'));
  e.hidden = null; assert_false(e.hasAttribute('hidden'));
  e.hidden = ''; assert_false(e.hasAttribute('hidden'));
}, 'hidden is (boolean or number or string)?');

test(function() {
  var e = document.createElement('div');
  assert_equals(e.draggable, false); e.draggable = true; assert_equals(e.getAttribute('draggable'), 'true');
  e.draggable = false; assert_equals(e.getAttribute('draggable'), 'false');
  var a = document.createElement('a'); a.setAttribute('href', 'x'); assert_equals(a.draggable, true);
  var img = document.createElement('img'); assert_equals(img.draggable, true);
  assert_equals(e.spellcheck, true); e.spellcheck = false; assert_equals(e.getAttribute('spellcheck'), 'false');
  var child = document.createElement('span'); e.appendChild(child); assert_equals(child.spellcheck, false, 'inherited');
  assert_equals(e.translate, true); e.translate = false; assert_equals(e.getAttribute('translate'), 'no');
  assert_equals(child.translate, false, 'inherited');
  e.autocorrect = false; assert_equals(e.getAttribute('autocorrect'), 'off'); assert_equals(e.autocorrect, false);
  assert_equals(e.isContentEditable, false); e.contentEditable = 'true'; assert_equals(e.isContentEditable, true);
  assert_equals(child.isContentEditable, true, 'inherited');
  assert_throws_dom('SyntaxError', function() { e.contentEditable = 'sometimes'; });
}, 'boolean enumerated attributes');

test(function() {
  var e = document.createElement('div');
  assert_equals(e.tabIndex, -1);
  e.tabIndex = 4; assert_equals(e.getAttribute('tabindex'), '4'); assert_equals(e.tabIndex, 4);
  var a = document.createElement('a'); assert_equals(a.tabIndex, 0, 'a defaults to 0 even without href');
  a.setAttribute('tabindex', '-1'); assert_equals(a.tabIndex, -1);
  var b = document.createElement('button');
  e.nonce = 'abc'; assert_equals(e.nonce, 'abc'); assert_false(e.hasAttribute('nonce'), 'the IDL attribute does not reflect');
  e.setAttribute('nonce', 'xyz'); assert_equals(e.nonce, 'xyz');
  e.accessKey = 'k'; assert_equals(e.getAttribute('accesskey'), 'k');
}, 'tabIndex, nonce and accessKey');

// ARIAMixin
test(function() {
  var e = document.createElement('div');
  assert_equals(e.role, null); e.role = 'button'; assert_equals(e.getAttribute('role'), 'button');
  assert_equals(e.ariaLabel, null); e.ariaLabel = 'x'; assert_equals(e.getAttribute('aria-label'), 'x');
  e.setAttribute('aria-hidden', 'true'); assert_equals(e.ariaHidden, 'true');
  e.ariaHidden = null; assert_false(e.hasAttribute('aria-hidden'));
  e.ariaValueNow = 5; assert_equals(e.getAttribute('aria-valuenow'), '5');
  var x = document.createElementNS('urn:x-test', 'x');
  x.ariaLabel = 'ns label'; assert_equals(x.getAttribute('aria-label'), 'ns label', 'every Element has ARIAMixin');
}, 'ARIAMixin string attributes');

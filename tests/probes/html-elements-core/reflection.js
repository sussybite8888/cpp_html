// html-elements-core: IDL attribute reflection (HTML 2.6.1) of HTMLElement, the metadata, sectioning, text-level, table and obsolete
// elements: the default, then for each test value [value, value read back, first content attribute]. One string per property keeps the
// capture small. Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-elements-core/reflection.js --out tests/probes/html-elements-core/reflection.chrome.json
// html_render matches Chrome on 200 of 209 properties. Expected differences: span.headingOffset, span.headingReset and span.accessKeyLabel
// (webref's IDL has them, Chrome 156 does not ship them: undefined there); col.span, td/th.colSpan, td.rowSpan and marquee.scrollAmount/
// scrollDelay store 0 instead of the default for an out-of-range unsigned long (the generated reflectSet ignores [ReflectDefault]).
const kinds = {
  str: ['', 'x', 'Hello World', null, undefined, 5],
  bool: [true, false, 0, 1, '', 'x'],
  long: [0, 1, -7, 3.7, '12', 'x', NaN, 2147483647, 2147483648, -2147483649],
  uint: [0, 1, 7, 3.7, -1, 2147483647, 2147483648, 4294967295, '12', 'x', NaN],
  span: [0, 1, 5, 1000, 1001, 65534, 65535, -1, '12', 'x', 2147483648],
  url: ['', 'a.css', ' b.css ', 'http://h.test/p?q#f', 'http://[bad', 'javascript:1'],
  cors: ['anonymous', 'use-credentials', 'USE-CREDENTIALS', '', 'x', null],
  hidden: [true, false, 'until-found', 'UNTIL-FOUND', 'x', '', 0, 1, NaN, null],
  enumDir: ['ltr', 'RTL', 'auto', '', 'x', null],
  enumInputMode: ['none', 'Text', 'tel', 'url', 'email', 'numeric', 'decimal', 'search', 'x', ''],
  enumEnter: ['enter', 'DONE', 'go', 'next', 'previous', 'search', 'send', 'x', ''],
  enumCap: ['none', 'off', 'on', 'sentences', 'WORDS', 'characters', 'x', ''],
  enumWS: ['true', 'false', 'FALSE', '', 'x'],
  enumCE: ['true', 'false', 'plaintext-only', 'PLAINTEXT-ONLY', 'inherit', 'x'],
  enumPopover: ['auto', 'manual', 'hint', 'AUTO', '', 'x', null],
  enumAs: ['style', 'script', 'image', 'font', 'fetch', 'worker', 'STYLE', 'x', ''],
  enumReferrer: ['no-referrer', 'origin', 'ORIGIN', 'unsafe-url', 'bogus', '', 'strict-origin-when-cross-origin'],
  enumPriority: ['high', 'low', 'auto', 'HIGH', 'x'],
  enumScope: ['row', 'col', 'rowgroup', 'colgroup', 'auto', 'ROW', 'x', ''],
  ro: [],
};
const table = {
  span: {'title': 'str', 'lang': 'str', 'inert': 'bool', 'accessKey': 'str', 'headingReset': 'bool', 'autofocus': 'bool', 'dir': 'enumDir', 'inputMode': 'enumInputMode', 'enterKeyHint': 'enumEnter', 'autocapitalize': 'enumCap', 'writingSuggestions': 'enumWS', 'contentEditable': 'enumCE', 'popover': 'enumPopover', 'hidden': 'hidden', 'draggable': 'bool', 'spellcheck': 'bool', 'translate': 'bool', 'autocorrect': 'bool', 'tabIndex': 'long', 'headingOffset': 'uint', 'nonce': 'str', 'accessKeyLabel': 'ro'},
  html: {'version': 'str'},
  base: {'target': 'str', 'href': 'url'},
  link: {'rel': 'str', 'media': 'str', 'integrity': 'str', 'hreflang': 'str', 'type': 'str', 'imageSrcset': 'str', 'imageSizes': 'str', 'disabled': 'bool', 'charset': 'str', 'rev': 'str', 'target': 'str', 'href': 'url', 'crossOrigin': 'cors', 'as': 'enumAs', 'referrerPolicy': 'enumReferrer', 'fetchPriority': 'enumPriority'},
  meta: {'name': 'str', 'httpEquiv': 'str', 'content': 'str', 'media': 'str', 'scheme': 'str'},
  style: {'media': 'str', 'type': 'str'},
  body: {'text': 'str', 'link': 'str', 'vLink': 'str', 'aLink': 'str', 'bgColor': 'str', 'background': 'str'},
  h1: {'align': 'str'},
  p: {'align': 'str'},
  hr: {'align': 'str', 'color': 'str', 'noShade': 'bool', 'size': 'str', 'width': 'str'},
  pre: {'width': 'long'},
  ol: {'reversed': 'bool', 'type': 'str', 'compact': 'bool', 'start': 'long'},
  ul: {'compact': 'bool', 'type': 'str'},
  menu: {'compact': 'bool'},
  li: {'value': 'long', 'type': 'str'},
  dl: {'compact': 'bool'},
  div: {'align': 'str', 'role': 'str', 'ariaAtomic': 'str', 'ariaAutoComplete': 'str', 'ariaBrailleLabel': 'str', 'ariaBrailleRoleDescription': 'str', 'ariaBusy': 'str', 'ariaChecked': 'str', 'ariaColCount': 'str', 'ariaColIndex': 'str', 'ariaColIndexText': 'str', 'ariaColSpan': 'str', 'ariaCurrent': 'str', 'ariaDescription': 'str', 'ariaDisabled': 'str', 'ariaExpanded': 'str', 'ariaHasPopup': 'str', 'ariaHidden': 'str', 'ariaInvalid': 'str', 'ariaKeyShortcuts': 'str', 'ariaLabel': 'str', 'ariaLevel': 'str', 'ariaLive': 'str', 'ariaModal': 'str', 'ariaMultiLine': 'str', 'ariaMultiSelectable': 'str', 'ariaOrientation': 'str', 'ariaPlaceholder': 'str', 'ariaPosInSet': 'str', 'ariaPressed': 'str', 'ariaReadOnly': 'str', 'ariaRelevant': 'str', 'ariaRequired': 'str', 'ariaRoleDescription': 'str', 'ariaRowCount': 'str', 'ariaRowIndex': 'str', 'ariaRowIndexText': 'str', 'ariaRowSpan': 'str', 'ariaSelected': 'str', 'ariaSetSize': 'str', 'ariaSort': 'str', 'ariaValueMax': 'str', 'ariaValueMin': 'str', 'ariaValueNow': 'str', 'ariaValueText': 'str'},
  a: {'download': 'str', 'ping': 'str', 'rel': 'str', 'coords': 'str', 'charset': 'str', 'name': 'str', 'rev': 'str', 'shape': 'str', 'hreflang': 'str', 'type': 'str', 'target': 'str', 'href': 'url', 'referrerPolicy': 'enumReferrer', 'text': 'str', 'protocol': 'str', 'username': 'str', 'password': 'str', 'host': 'str', 'hostname': 'str', 'port': 'str', 'pathname': 'str', 'search': 'str', 'hash': 'str'},
  data: {'value': 'str'},
  time: {'dateTime': 'str'},
  br: {'clear': 'str'},
  ins: {'dateTime': 'str', 'cite': 'url'},
  table: {'align': 'str', 'border': 'str', 'frame': 'str', 'rules': 'str', 'summary': 'str', 'width': 'str', 'bgColor': 'str', 'cellPadding': 'str', 'cellSpacing': 'str'},
  caption: {'align': 'str'},
  col: {'align': 'str', 'ch': 'str', 'chOff': 'str', 'vAlign': 'str', 'width': 'str', 'span': 'span'},
  tbody: {'align': 'str', 'ch': 'str', 'chOff': 'str', 'vAlign': 'str'},
  tr: {'align': 'str', 'ch': 'str', 'chOff': 'str', 'vAlign': 'str', 'bgColor': 'str'},
  td: {'headers': 'str', 'abbr': 'str', 'align': 'str', 'axis': 'str', 'height': 'str', 'width': 'str', 'ch': 'str', 'chOff': 'str', 'noWrap': 'bool', 'vAlign': 'str', 'bgColor': 'str', 'scope': 'enumScope', 'colSpan': 'span', 'rowSpan': 'span'},
  marquee: {'behavior': 'str', 'bgColor': 'str', 'direction': 'str', 'height': 'str', 'hspace': 'uint', 'trueSpeed': 'bool', 'vspace': 'uint', 'width': 'str', 'loop': 'long', 'scrollAmount': 'uint', 'scrollDelay': 'uint'},
  frameset: {'cols': 'str', 'rows': 'str'},
  dir: {'compact': 'bool'},
  font: {'color': 'str', 'face': 'str', 'size': 'str'},
  param: {'name': 'str', 'value': 'str', 'type': 'str', 'valueType': 'str'},
  blockquote: {'cite': 'url'},
  th: {'scope': 'enumScope', 'colSpan': 'span'},
  title: {'text': 'str'},
};
const out = {};
const dir = document.URL.replace(/[^/]*$/, '');
const show = (v) => (typeof v === 'number' && Number.isNaN(v) ? 'NaN' : v === undefined ? 'undefined' : typeof v === 'string' ? v.split(dir).join('<dir>/') : v);
for (const [tag, props] of Object.entries(table)) {
  out[tag] = {};
  for (const [prop, kind] of Object.entries(props)) {
    const el = document.createElement(tag);
    const sets = [];
    for (const value of kinds[kind]) {
      const e = document.createElement(tag);
      let r;
      try { e[prop] = value; r = show(e[prop]); } catch (err) { r = 'throws:' + err.name; }
      const attrName = [...e.getAttributeNames()][0];
      sets.push(JSON.stringify([show(value), r, attrName === undefined ? null : e.getAttribute(attrName)]));
    }
    out[tag][prop] = JSON.stringify(show(el[prop])) + ' ' + sets.join(' ');
  }
}
return out;

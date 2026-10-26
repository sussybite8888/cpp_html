// dom-core-shadow-custom: Chrome behaviours the C++ DOM must match where the
// specs changed recently or leave room (name validation, collection identity,
// custom element names, shadow host list, uninitialized events).
const out = {};
const tryIt = (f) => { try { const v = f(); return v === undefined ? 'ok' : v; } catch (e) { return 'throws ' + e.name; } };
const names = ['div', '1a', 'a b', 'a/b', 'a>b', 'a=b', 'ä', 'aä', ':a', '_a', '-a', '.a', 'a:b', 'a:b:c', '·a', 'a\u0000', '#x', 'a#x', 'a@b', 'a-😀', ''];
out.createElement = {};
out.setAttribute = {};
out.createAttribute = {};
out.createElementNS = {};
out.setAttributeNS = {};
for (const n of names) {
  out.createElement[n] = tryIt(() => document.createElement(n).localName);
  out.setAttribute[n] = tryIt(() => { const e = document.createElement('div'); e.setAttribute(n, 'v'); return e.attributes[0].name; });
  out.createAttribute[n] = tryIt(() => document.createAttribute(n).name);
  out.createElementNS[n] = tryIt(() => { const e = document.createElementNS('http://x', n); return [e.prefix, e.localName].join('|'); });
  out.setAttributeNS[n] = tryIt(() => { const e = document.createElement('div'); e.setAttributeNS('http://x', n, 'v'); return [e.attributes[0].prefix, e.attributes[0].localName].join('|'); });
}
out.nsErrors = {
  xmlnsNoNs: tryIt(() => document.createElementNS(null, 'xmlns')),
  prefixNullNs: tryIt(() => document.createElementNS(null, 'a:b')),
  xmlWrongNs: tryIt(() => document.createElementNS('http://x', 'xml:b')),
  xmlnsWrong: tryIt(() => document.createElementNS('http://www.w3.org/2000/xmlns/', 'a')),
  emptyPrefix: tryIt(() => document.createElementNS('http://x', ':b').localName),
  emptyLocal: tryIt(() => document.createElementNS('http://x', 'b:').localName),
};
out.doctype = {};
for (const n of ['html', 'a b', 'a>b', '1a', '', 'a\u0000']) out.doctype[n] = tryIt(() => document.implementation.createDocumentType(n, '', '').name);
out.pi = {};
for (const n of ['xml-stylesheet', '1a', 'a b', 'ä']) out.pi[n] = tryIt(() => new DOMParser().parseFromString('<x/>', 'text/xml').createProcessingInstruction(n, 'd').target);
out.identity = {
  byTag: document.getElementsByTagName('div') === document.getElementsByTagName('div'),
  byTagCase: document.getElementsByTagName('div') === document.getElementsByTagName('DIV'),
  byTagNS: document.getElementsByTagNameNS('*', 'div') === document.getElementsByTagNameNS('*', 'div'),
  byClass: document.getElementsByClassName('a b') === document.getElementsByClassName('a b'),
  byClassReordered: document.getElementsByClassName('a b') === document.getElementsByClassName('b a'),
  byName: document.getElementsByName('x') === document.getElementsByName('x'),
  byNameIsNodeList: document.getElementsByName('x') instanceof NodeList,
  children: document.body.children === document.body.children,
  childNodes: document.body.childNodes === document.body.childNodes,
  images: document.images === document.images,
};
out.ceNames = {};
for (const n of ['a-b', 'a-ä', 'a-😀', 'a-.', 'a-B', 'a- b', 'a-/', 'a-·', 'font-face', 'a-b\u0000', '1-a', 'a', 'ab-', 'a-b:c']) {
  out.ceNames[n] = tryIt(() => { customElements.define(n, class extends HTMLElement {}); });
}
out.shadowHosts = {};
for (const n of ['article', 'aside', 'blockquote', 'body', 'div', 'footer', 'h1', 'h6', 'header', 'main', 'nav', 'p', 'section', 'span', 'search', 'a', 'button', 'img', 'input', 'x-y', 'details', 'video', 'form', 'li', 'td']) {
  out.shadowHosts[n] = tryIt(() => { document.createElement(n).attachShadow({ mode: 'open' }); });
}
out.shadowHosts.svg = tryIt(() => { document.createElementNS('http://www.w3.org/2000/svg', 'div').attachShadow({ mode: 'open' }); });
out.events = {
  createEventType: document.createEvent('Event').type,
  dispatchUninit: tryIt(() => document.body.dispatchEvent(document.createEvent('Event'))),
  eventTimeStampPositive: new Event('x').timeStamp > 0,
};
out.features = {
  moveBefore: typeof Element.prototype.moveBefore,
  scopedRegistry: tryIt(() => { new CustomElementRegistry(); return 'constructible'; }),
  initialize: typeof customElements.initialize,
  getName: typeof customElements.getName,
  referenceTarget: 'referenceTarget' in ShadowRoot.prototype,
  connectedMove: 'connectedMoveCallback',
};
{
  // DOMTokenList update steps: removing from an absent attribute adds nothing.
  const e = document.createElement('div');
  e.classList.remove('a');
  out.tokenListRemoveNoAttr = e.hasAttribute('class');
  e.classList.toggle('a', false);
  out.tokenListToggleFalseNoAttr = e.hasAttribute('class');
  e.setAttribute('class', ' a  a b ');
  e.classList.remove('c');
  out.tokenListRemoveSerializes = e.getAttribute('class');
  e.classList.replace('a', 'b');
  out.tokenListReplace = e.getAttribute('class');
}
{
  // Slot change and mutation observer ordering in one microtask.
  const log = [];
  const host = document.createElement('div');
  document.body.appendChild(host);
  const root = host.attachShadow({ mode: 'open' });
  const slot = document.createElement('slot');
  root.appendChild(slot);
  await Promise.resolve();
  slot.addEventListener('slotchange', () => log.push('slotchange'));
  new MutationObserver(() => log.push('mo')).observe(host, { childList: true });
  host.appendChild(document.createElement('span'));
  queueMicrotask(() => log.push('micro'));
  await new Promise((r) => setTimeout(r, 0));
  out.slotchangeOrder = log.join(',');
  host.remove();
}
{
  // Closed shadow root: composedPath from the light tree.
  const host = document.createElement('div');
  document.body.appendChild(host);
  const root = host.attachShadow({ mode: 'closed' });
  const inner = document.createElement('span');
  root.appendChild(inner);
  let seen = null;
  document.body.addEventListener('x', (e) => { seen = e.composedPath().map((n) => n.nodeName || 'window').join(','); e.stopPropagation(); }, { once: true });
  inner.dispatchEvent(new Event('x', { bubbles: true, composed: true }));
  out.closedComposedPath = seen;
  host.remove();
}
{
  // Element interface of a failed custom element construction.
  class Bad extends HTMLElement { constructor() { super(); throw new Error('no'); } }
  customElements.define('bad-el', Bad);
  const onerror = window.onerror;
  let reported = 0;
  window.onerror = () => { reported++; return true; };
  const e = document.createElement('bad-el');
  window.onerror = onerror;
  out.failedCreate = [Object.prototype.toString.call(e), e.matches(':defined'), reported].join('|');
}
return JSON.stringify(out);  // one line, so the reference file is data rather than lines of code

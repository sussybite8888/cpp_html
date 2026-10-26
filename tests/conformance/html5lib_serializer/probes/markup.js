// html-serializer: Chrome's output for HTML fragment serialization (innerHTML/outerHTML/getHTML), XML
// serialization (XMLSerializer, innerHTML/outerHTML in XML documents) and the markup setters. The result is
// the list of cases with Chrome's output ("out") or exception name ("err"); src/html/test/serializer_test.cpp
// replays the same cases against the engine.
// Run: node tools/chrome/chrome_ref.mjs --probe tests/conformance/html5lib_serializer/probes/markup.js --out tests/conformance/html5lib_serializer/probes/markup.chrome.json
const H = 'http://www.w3.org/1999/xhtml', S = 'http://www.w3.org/2000/svg', X = 'http://www.w3.org/XML/1998/namespace',
      N = 'http://www.w3.org/2000/xmlns/', L = 'http://www.w3.org/1999/xlink', M = 'http://www.w3.org/1998/Math/MathML';
const E = (ns, q, a, ...c) => ({k: 'e', ns, q, a: a || [], c});
const T = s => ({k: 't', s}), C = s => ({k: 'c', s}), PI = (t, d) => ({k: 'pi', t, d}), CD = s => ({k: 'cd', s});
const DT = (n, p, s) => ({k: 'dt', n, p, s}), F = (...c) => ({k: 'f', c}), D = (...c) => ({k: 'd', c});
const xml = (name, root) => ({name, m: 'xml', root});
const cases = [
  xml('xhtml-div-text', E(H, 'div', [], T('a & b < c > d "q"'))),
  xml('xhtml-void-br', E(H, 'p', [], E(H, 'br'), E(H, 'img', [[null, 'src', 'a.png']]))),
  xml('xhtml-empty-nonvoid', E(H, 'div')),
  xml('svg-empty', E(S, 'circle', [[null, 'r', '5']])),
  xml('same-default-ns-children', E(H, 'ul', [], E(H, 'li', [], T('1')), E(H, 'li', [], T('2')))),
  xml('child-other-default-ns', E(H, 'div', [], E(S, 'svg', [], E(S, 'g')), T('x'))),
  xml('ns-null-child-of-ns', E(H, 'div', [], E(null, 'plain', [], T('t')))),
  xml('prefixed-declared', E('urn:a', 'p:a', [[N, 'xmlns:p', 'urn:a']], E('urn:a', 'p:b'))),
  xml('prefixed-undeclared', E('urn:a', 'p:a', [], E('urn:a', 'p:b'))),
  xml('prefixed-undeclared-sibling', E(null, 'r', [], E('urn:a', 'p:a'), E('urn:a', 'p:b'))),
  xml('prefix-conflict-local', E('urn:a', 'p:a', [[N, 'xmlns:p', 'urn:other']])),
  xml('default-decl-attr-matching', E('urn:a', 'a', [[N, 'xmlns', 'urn:a']], E('urn:a', 'b'))),
  xml('default-decl-attr-mismatch', E('urn:a', 'a', [[N, 'xmlns', 'urn:b']])),
  xml('prefix-reuse-parent-decl', E(null, 'r', [[N, 'xmlns:p', 'urn:a']], E('urn:a', 'p:b'), E('urn:a', 'q:c'))),
  xml('child-redundant-xmlns', E(null, 'r', [[N, 'xmlns:p', 'urn:a']], E('urn:a', 'p:b', [[N, 'xmlns:p', 'urn:a']]))),
  xml('child-redeclares-prefix', E(null, 'r', [[N, 'xmlns:p', 'urn:a']], E('urn:b', 'p:b', [[N, 'xmlns:p', 'urn:b']], E('urn:a', 'p:c')))),
  xml('attr-ns-undeclared', E(null, 'r', [['urn:z', 'z:k', 'v']])),
  xml('attr-xlink-undeclared', E(S, 'use', [[L, 'xlink:href', '#a']])),
  xml('attr-xlink-no-prefix', E(S, 'use', [[L, 'href', '#a']])),
  xml('attr-xml-lang', E(H, 'p', [[X, 'xml:lang', 'en']])),
  xml('attr-two-prefixes-same-ns', E(null, 'r', [['urn:z', 'a:k', '1'], ['urn:z', 'b:j', '2']])),
  xml('attr-value-escapes', E(null, 'r', [[null, 'v', 'a&b<c>d"e\tf\ng\rh i']])),
  xml('attr-xmlns-xml', E(null, 'r', [[N, 'xmlns:xml', X]])),
  xml('text-nbsp-and-markup', E(null, 'r', [], T('a b ]]> <&>'))),
  xml('comment-pi-cdata', E(null, 'r', [], C(' c '), PI('t', 'd e'), CD('x<y]]'))),
  xml('mathml-xlink', E(M, 'math', [], E(M, 'mi', [], T('x')))),
  xml('element-ns-xml', E(X, 'xml:foo')),
  xml('template-xhtml', E(H, 'template', [], E(H, 'p'))),
  xml('doctype-html', D(DT('html', '', ''), E(H, 'html'))),
  xml('doctype-public', D(DT('svg', '-//W3C//DTD SVG 1.1//EN', 'http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd'), E(S, 'svg'))),
  xml('doctype-system', D(DT('a', '', 'x.dtd'), E(null, 'a'))),
  xml('doctype-system-quote', D(DT('a', '', 'x"y.dtd'), E(null, 'a'))),
  xml('fragment-two', F(E(null, 'a'), T('t'), E(null, 'b'))),
  xml('document-pi-comment', D(PI('xml-stylesheet', 'href="a.css"'), C('top'), E(null, 'a'))),
  xml('generated-prefix-collision', E(null, 'r', [[N, 'xmlns:ns1', 'urn:q']], E('urn:a', 'x:a', [['urn:z', 'k', 'v']]))),
  xml('prefix-null-same-ns-as-ancestor-prefixed', E('urn:a', 'p:a', [[N, 'xmlns:p', 'urn:a']], E('urn:a', 'b'))),
  xml('empty-default-decl', E(H, 'div', [[N, 'xmlns', '']])),
  // XML-document innerHTML/outerHTML (require well-formed flag set)
  {name: 'xml-inner-simple', m: 'xmlinner', root: E(null, 'r', [], E(null, 'a', [], T('x')), T('y'))},
  {name: 'xml-inner-default-ns', m: 'xmlinner', root: E('urn:a', 'r', [[N, 'xmlns', 'urn:a']], E('urn:a', 'a'), E('urn:b', 'b'))},
  {name: 'xml-inner-prefixed', m: 'xmlinner', root: E('urn:a', 'p:r', [[N, 'xmlns:p', 'urn:a']], E('urn:a', 'p:a'))},
  {name: 'xml-inner-empty', m: 'xmlinner', root: E(null, 'r')},
  {name: 'xml-inner-bad-comment', m: 'xmlinner', root: E(null, 'r', [], C('a--b'))},
  {name: 'xml-inner-bad-text', m: 'xmlinner', root: E(null, 'r', [], T('a\u0001b'))},
  {name: 'xml-outer-simple', m: 'xmlouter', root: E(null, 'r', [[null, 'a', '1']], E(null, 'b'))},
  {name: 'xml-outer-html', m: 'xmlouter', root: E(H, 'html', [], E(H, 'body', [], E(H, 'br')))},
  {name: 'xml-outer-bad-attr', m: 'xmlouter', root: E(null, 'r', [[null, 'a', 'x\u0001']])},
  // HTML fragments through innerHTML on a div in an HTML document
  ...[
    'plain <b>bold</b> &amp; &lt;x&gt; &nbsp;| |', '<p title="a&quot;b&amp;c&lt;d&gt;e&nbsp;f">x</p>', '<a href=x onclick=\'y"z\'>l</a>',
    '<br><hr><img src=a><input value=v><wbr><embed src=e><col><area><base><link><meta><param><source><track>',
    '<basefont><bgsound><frame><keygen>', '<script>if (a<b && c>d) x="&amp;";</script>', '<style>a>b{c:"&"}</style>',
    '<xmp><b>&amp;</xmp>', '<iframe><b>&amp;</iframe>', '<noembed><b>&amp;</noembed>', '<noframes><b>&amp;</noframes>',
    '<plaintext><b>&amp;', '<noscript><b>&amp;</b></noscript>', '<textarea>\n<b>&amp;</textarea>', '<pre>\n\nx</pre>', '<listing>\nx</listing>',
    '<title>a&lt;b</title>', '<!-- c --><!---->', '<![CDATA[x]]>', '<?php echo 1 ?>', '<template><p>t&amp;</p></template>',
    '<template><template>n</template></template>', '<svg viewBox="0 0 1 1"><use xlink:href="#a" xml:lang="en"/><foreignObject><p>h</p></foreignObject></svg>',
    '<svg><a xlink:href=x xlink:title=t xmlns:xlink="http://www.w3.org/1999/xlink"/></svg>', '<math><mi>x</mi><annotation-xml encoding="text/html"><b>q</b></annotation-xml></math>',
    '<svg><style>a>b{}</style><script>a<b</script></svg>', '<svg><title><b>x</b></title><desc>&amp;</desc></svg>', '<table><tr><td>1</td></tr></table>',
    '<select><option selected>a<option>b</select>', '<div a=1 b=2 A=3 B=4>x</div>', '<custom-el some-attr>c</custom-el>', '<p>a</p>\n  <p>b</p>',
    '<img alt="<>& ">', '<a title=\'<script>\'>x</a>', '<input disabled=""><input disabled=disabled>',
    '<div data-x="1\t2\n3\r4">q</div>', '<ul><li>a<li>b</ul>', '😀 &amp; é', '<b><i>mis</b>nested</i>',
  ].map((h, i) => ({name: 'html-' + i, m: 'html', html: h})),
  ...[
    '<div id=a><span>x</span></div>', '<br>', '<p>a</p>', '<svg><circle r=1 /></svg>', '<template><b>x</b></template>', '<textarea>\nx</textarea>',
  ].map((h, i) => ({name: 'html-outer-' + i, m: 'htmlouter', html: h})),
  // declarative shadow roots through setHTMLUnsafe / getHTML
  ...[
    ['<div><template shadowrootmode=open shadowrootserializable><p>s</p></template><b>l</b></div>', {serializableShadowRoots: true}],
    ['<div><template shadowrootmode=open shadowrootserializable><p>s</p></template><b>l</b></div>', {}],
    ['<div><template shadowrootmode=closed shadowrootserializable shadowrootdelegatesfocus shadowrootclonable>c</template></div>', {serializableShadowRoots: true}],
    ['<div><template shadowrootmode=open>not serializable</template></div>', {serializableShadowRoots: true}],
    ['<div><template shadowrootmode=open shadowrootserializable><i>n</i></template></div>', {serializableShadowRoots: true, wantRoots: [0]}],
    ['<div><template shadowrootmode=open><i>n</i></template></div>', {wantRoots: [0]}],
    ['<div><template shadowrootmode=open shadowrootserializable><div><template shadowrootmode=open shadowrootserializable>deep</template></div></template></div>', {serializableShadowRoots: true}],
  ].map(([h, o], i) => ({name: 'gethtml-' + i, m: 'gethtml', html: h, opts: o})),
  // setter behaviours: operation list on a fixture
  ...[
    ['innerHTML on div', 'div', 'inner', '<b>x</b>'], ['innerHTML on template', 'template', 'inner', '<b>x</b>'], ['innerHTML table context', 'table', 'inner', '<tr><td>1'],
    ['innerHTML select context', 'select', 'inner', '<option>1</option><div>x</div>'], ['innerHTML on tbody', 'tbody', 'inner', '<tr><td>1'],
    ['outerHTML replace', 'div', 'outer', '<i>1</i><i>2</i>'], ['outerHTML in td', 'td', 'outer', '<b>x</b>'], ['outerHTML on body parent html', 'body', 'outer', '<p>q</p>'],
    ['outerHTML html root', 'html', 'outer', '<p>q</p>'],
    ['beforebegin', 'div', 'beforebegin', '<i>1</i>'], ['afterbegin', 'div', 'afterbegin', '<i>1</i>'], ['beforeend', 'div', 'beforeend', '<i>1</i>'], ['afterend', 'div', 'afterend', '<i>1</i>'],
    ['BeforeEnd case', 'div', 'BeforeEnd', '<i>1</i>'], ['bad position', 'div', 'inside', '<i>1</i>'], ['beforebegin on html', 'html', 'beforebegin', 'x'],
    ['afterbegin on html', 'html', 'afterbegin', '<i>1</i>'], ['beforeend on html', 'html', 'beforeend', '<p>x</p>'],
    ['setHTMLUnsafe dsd', 'div', 'unsafe', '<p>a</p><div><template shadowrootmode=open shadowrootserializable>s</template></div>'],
    ['range ctx in table', 'table', 'range', '<tr><td>1</td></tr>'], ['range ctx html', 'html', 'range', '<p>1</p><head>'],
  ].map(([n, ctx, op, markup], i) => ({name: 'op-' + i, desc: n, m: 'op', ctx, op, markup})),
];

function build(doc, n) {
  switch (n.k) {
    case 'e': {
      const el = doc.createElementNS(n.ns, n.q);
      for (const [ans, aq, v] of n.a) el.setAttributeNS(ans, aq, v);
      for (const c of n.c) el.appendChild(build(doc, c));
      return el;
    }
    case 't': return doc.createTextNode(n.s);
    case 'c': return doc.createComment(n.s);
    case 'pi': return doc.createProcessingInstruction(n.t, n.d);
    case 'cd': return doc.createCDATASection(n.s);
    case 'dt': return doc.implementation.createDocumentType(n.n, n.p, n.s);
    case 'f': { const f = doc.createDocumentFragment(); for (const c of n.c) f.appendChild(build(doc, c)); return f; }
  }
}

function fixture(ctxName) {
  const d = document.implementation.createHTMLDocument('');
  d.body.innerHTML = '';
  const html = d.documentElement;
  let el;
  if (ctxName === 'html') el = html;
  else if (ctxName === 'body') el = d.body;
  else {
    el = d.createElement(ctxName);
    if (ctxName === 'td') { const t = d.createElement('table'), r = d.createElement('tbody'), tr = d.createElement('tr'); t.append(r); r.append(tr); tr.append(el); d.body.append(t); }
    else if (ctxName === 'tbody') { const t = d.createElement('table'); t.append(el); d.body.append(t); }
    else d.body.append(el);
  }
  return {d, el};
}

const out = [];
for (const c of cases) {
  const r = {name: c.name};
  try {
    if (c.m === 'xml') {
      const doc = new Document();
      const n = build(doc, c.root.k === 'd' ? {k: 'f', c: []} : c.root);
      let target = n;
      if (c.root.k === 'd') { for (const k of c.root.c) doc.appendChild(build(doc, k)); target = doc; }
      r.out = new XMLSerializer().serializeToString(target);
    } else if (c.m === 'xmlinner' || c.m === 'xmlouter') {
      const doc = new Document();
      const n = build(doc, c.root);
      doc.appendChild(n);
      r.out = c.m === 'xmlinner' ? n.innerHTML : n.outerHTML;
    } else if (c.m === 'html') {
      const d = document.implementation.createHTMLDocument('').createElement('div');
      d.innerHTML = c.html;
      r.out = d.innerHTML;
    } else if (c.m === 'htmlouter') {
      const doc = document.implementation.createHTMLDocument('');
      const d = doc.createElement('div');
      d.innerHTML = c.html;
      r.out = d.firstElementChild.outerHTML;
    } else if (c.m === 'gethtml') {
      const doc = document.implementation.createHTMLDocument('');
      const d = doc.createElement('div');
      doc.body.append(d);
      d.setHTMLUnsafe(c.html);
      const roots = [];
      if (c.opts.wantRoots) { const h = d.firstElementChild; if (h && h.shadowRoot) roots.push(h.shadowRoot); }
      const o = {};
      if (c.opts.serializableShadowRoots) o.serializableShadowRoots = true;
      if (c.opts.wantRoots) o.shadowRoots = roots;
      r.out = d.getHTML(o);
    } else if (c.m === 'op') {
      const {d, el} = fixture(c.ctx);
      const wrap = () => d.documentElement.outerHTML;
      if (c.op === 'inner') el.innerHTML = c.markup;
      else if (c.op === 'outer') el.outerHTML = c.markup;
      else if (c.op === 'unsafe') el.setHTMLUnsafe(c.markup);
      else if (c.op === 'range') { const rg = d.createRange(); rg.selectNodeContents(el); r.out2 = rg.createContextualFragment(c.markup).childNodes.length; r.frag = [...rg.createContextualFragment(c.markup).childNodes].map(n => n.nodeType === 1 ? n.outerHTML : '#' + n.nodeType).join('|'); }
      else el.insertAdjacentHTML(c.op, c.markup);
      r.out = c.op === 'inner' && c.ctx === 'template' ? el.content.firstChild.outerHTML + '|' + el.childNodes.length : wrap();
      if (c.op === 'unsafe') r.out = el.getHTML({serializableShadowRoots: true});
      if (c.op === 'range') r.out = r.frag;
    }
  } catch (e) { r.err = e.name; }
  out.push(Object.assign({}, c, r));
}
return JSON.stringify(out);

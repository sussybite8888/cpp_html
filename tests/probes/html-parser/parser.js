// Chrome references for the HTML parser (html-parser package). Run:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-parser/parser.js --out tests/probes/html-parser/parser.chrome.json
// Output keys (dumps in the html5lib tree format, as html::dumpTreeForTests prints them):
//   tree:<file>#<index>#data|on|off  html5lib tree-construction tests whose expectation differs from Chrome 156
//                                    (found by parsing all 1612 tests in Chrome; the runner compares these with Chrome)
//   doc:<markup>                     DOMParser (scripting disabled, no declarative shadow roots)
//   frag:<context>|<markup>          innerHTML on a context element of a DOMParser document
//   dsd:<markup>, dsdflags:<markup>  Document.parseHTMLUnsafe (declarative shadow roots) and the attached roots' flags
//   dsdfrag:<markup>                 setHTMLUnsafe on a <div>
//   selectedcontent:<markup>         <selectedcontent> cloning (element behaviour of html-forms-dom)
//   depth:<n>                        n nested <div>s then "x<span>y</span>z" (Blink's 512 depth limit)
//   textnodes:<n>                    Text children of "<p>" + n "a"s (Chrome no longer splits long text)
//   reconstruct:<k>                  <b> elements after k "<div><b a=i>x</div>" (reconstruction recreates
//                                    every earlier <b>: k(k+1)/2; the parser's robustness bounds start above)
const TREE = [
  ["foreign-fragment.dat", 0, "<nobr>X", "svg path", null],
  ["foreign-fragment.dat", 1, "<font color></font>X", "svg path", null],
  ["foreign-fragment.dat", 38, "<div></div>", "math annotation-xml", null],
  ["foreign-fragment.dat", 40, "<div></div>", "math math", null],
  ["foreign-fragment.dat", 47, "<div><h1>X</h1></div>", "svg svg", null],
  ["foreign-fragment.dat", 48, "<div></div>", "svg svg", null],
  ["html5test-com.dat", 11, "<?import namespace=\"foo\" implementation=\"#bar\">", null, null],
  ["menuitem-element.dat", 3, "<!DOCTYPE html><body><menuitem>A<menuitem>B", null, null],
  ["menuitem-element.dat", 4, "<!DOCTYPE html><body><menuitem>A<menu>B</menu>", null, null],
  ["menuitem-element.dat", 5, "<!DOCTYPE html><body><menuitem>A<hr>B", null, null],
  ["menuitem-element.dat", 9, "<!DOCTYPE html><menuitem><asdf></menuitem>x", null, null],
  ["menuitem-element.dat", 13, "<!DOCTYPE html><select><menuitem></select>", null, null],
  ["tests1.dat", 29, "<select><b><option><select><option></b></select>X", null, null],
  ["tests1.dat", 39, "<?", null, null],
  ["tests1.dat", 43, "<?COMMENT?>", null, null],
  ["tests1.dat", 46, "<?COM--MENT?>", null, null],
  ["tests1.dat", 101, "<select><b><option><select><option></b></select>", null, null],
  ["tests10.dat", 3, "<!DOCTYPE html><body><select><svg></svg></select>", null, null],
  ["tests10.dat", 4, "<!DOCTYPE html><body><select><option><svg></svg></option></select>", null, null],
  ["tests10.dat", 16, "<!DOCTYPE html><body><table><tr><td><select><svg><g>foo</g><g>bar</g><p>baz</table><p>quux", null, null],
  ["tests10.dat", 17, "<!DOCTYPE html><body><table><select><svg><g>foo</g><g>bar</g><p>baz</table><p>quux", null, null],
  ["tests7.dat", 30, "<select><keygen>", null, null],
  ["tests9.dat", 4, "<!DOCTYPE html><body><select><math></math></select>", null, null],
  ["tests9.dat", 5, "<!DOCTYPE html><body><select><option><math></math></option></select>", null, null],
  ["tests9.dat", 17, "<!DOCTYPE html><body><table><tr><td><select><math><mi>foo</mi><mi>bar</mi><p>baz</table><p>quux", null, null],
  ["tests9.dat", 18, "<!DOCTYPE html><body><table><select><math><mi>foo</mi><mi>bar</mi><p>baz</table><p>quux", null, null],
  ["tests_innerHTML_1.dat", 79, "<input><option>", "select", null],
  ["tests_innerHTML_1.dat", 80, "<keygen><option>", "select", null],
  ["tests_innerHTML_1.dat", 81, "<textarea><option>", "select", null],
  ["webkit02.dat", 17, "<option><XH<optgroup></optgroup>", "select", null]
];
const DOCS = [
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?><p>x",
  "<?php echo 1 ?>",
  "<?>",
  "<? >",
  "<?a?b>",
  "<?a b?>",
  "<?a>",
  "<?a b c>",
  "<?a\nb>",
  "<?1abc>",
  "<?-x>",
  "<?a-b.c:d>",
  "<p><?a b></p>",
  "<table><?a b></table>",
  "<svg><?a b></svg>",
  "<?a b?",
  "<?a",
  "<?A B>",
  "<?a/b>",
  "<?a??>",
  "<?a b??>",
  "<?\u00e9t b>",
  "<?a\u0000b c\u0000d>",
  "<?a b\u0000c>",
  "<?a?\u0000>",
  "<?a b-->",
  "<?a <b>",
  "<?xml-stylesheet href=\"a\"?>",
  "<!--x--><?a b><!DOCTYPE html>",
  "<head><?a b></head>",
  "<?XML a>",
  "<?xmlx a>",
  "<?_a b>",
  "<?a1 b>",
  "<title><?a b></title>",
  "<?a b\r\nc>",
  "<?a b>c?>",
  "</p><?a b>",
  "<frameset><?a b></frameset><?c d>",
  "<html><body></body></html><?a b>",
  "<table><tr><?a b><td>x",
  "<select><div>A</div><span>B</span></select>",
  "<select><b>x</b><i>y</select>z",
  "<select><table><tr><td>x</td></tr></table></select>",
  "<select><input>X",
  "<select><keygen>X",
  "<select><textarea>T</textarea>X",
  "<select><button>B</button><option>O</select>",
  "<select><hr><option>O<hr></select>",
  "<select><optgroup><option>a<optgroup><option>b</select>",
  "<select><option>a<option>b</select>",
  "<select><option>a<div>b<option>c</select>",
  "<select><optgroup>x<hr>y</optgroup></select>",
  "<select><select>X",
  "<select><option>a</select><option>b",
  "<option>a<option>b<optgroup>c<option>d",
  "<div><option>a</div>b",
  "<select><datalist><option>a</datalist></select>",
  "<select><script>s</script><template><option>t</template><option>o</select>",
  "<select><svg><circle/></svg><math><mi>x</mi></math></select>",
  "<table><select><option>A</option></select></table>",
  "<table><tr><select><option>A</select></tr></table>",
  "<select>text<option>x</option>more</select>",
  "<select><p>p<option>o</select>",
  "<select><option><b>bold</b> <i>it</option></select>",
  "<select><a href=x>link</a></select>",
  "<select><label>l</label><select>",
  "<select></option><option>x</optgroup>y</select>",
  "<select><frameset>",
  "<select><body>x",
  "<select><plaintext>x</select>",
  "<select><option><select><option>x",
  "<button><select><option>x</select></button>",
  "<p><select><option>x</p>y</select>",
  "<select><caption>c</select>",
  "<select><tr><td>x</select>",
  "<table><td><select><td>x</table>",
  "<select><input type=hidden>X",
  "<select><li>x<li>y</select>",
  "<select><p>x<p>y</select>",
  "<select><pre>\nx</pre></select>",
  "<select><menuitem>x</select>",
  "<select><math><mtext><option>x</option></mtext></math></select>",
  "<select><svg><foreignObject><option>x</option></foreignObject></svg></select>",
  "<select><optgroup><hr></optgroup><option>a</select>",
  "<select><option><optgroup>x</select>",
  "<select><nobr>a<nobr>b</select>",
  "<p>a<search>b</search>c",
  "<p><hgroup>x</hgroup>",
  "<menuitem>a<menuitem>b",
  "<image src=x>"
];
const FRAGS = [
  ["title", "a</title>b"],
  ["textarea", "a</textarea>b"],
  ["style", "a</style>b"],
  ["script", "a</script>b"],
  ["xmp", "a</xmp>b"],
  ["iframe", "a</iframe>b"],
  ["noembed", "a</noembed>b"],
  ["plaintext", "a</plaintext>b"],
  ["noscript", "<p>x</p>"],
  ["select", "<option>a<select>b"],
  ["select", "<input>x"],
  ["select", "<hr>x<optgroup>y"],
  ["select", "<div>d</div>"],
  ["select", "<select>x"],
  ["select", "<button>b</button>"],
  ["option", "<option>a<option>b"],
  ["optgroup", "<option>a<optgroup>b"],
  ["div", "<?a b>"],
  ["template", "<?a b>"],
  ["svg svg", "<?a b>"],
  ["div", "<select><svg></svg></select>"],
  ["td", "<td>x<tr>y"],
  ["tr", "<td>x</table>y"],
  ["table", "<tr><td>x"],
  ["svg desc", "<div>x</div><g>"],
  ["math mtext", "<mglyph><b>x"],
  ["template", "<td>x</td><tr>"],
  ["html", "<head><title>t</title><body>x"]
];
const DSD = [
  "<div><template shadowrootmode=open><p>x</p></template></div>",
  "<div><template shadowrootmode=OPEN><p>x</p></template></div>",
  "<div><template shadowrootmode=bogus><p>x</p></template></div>",
  "<div><template shadowrootmode=open shadowrootclonable shadowrootserializable shadowrootdelegatesfocus><p>x</p></template></div>",
  "<div><template shadowrootmode=open shadowrootslotassignment=manual><slot></slot></template></div>",
  "<div><template shadowrootmode=open>a</template><template shadowrootmode=open>b</template></div>",
  "<a href=x><template shadowrootmode=open>a</template></a>",
  "<template shadowrootmode=open>top</template>",
  "<div><template shadowrootmode=open><template shadowrootmode=open>inner</template></template></div>",
  "<div><template shadowrootmode=open><span><template shadowrootmode=open>nested</template></span></template></div>",
  "<table><template shadowrootmode=open>t</template></table>",
  "<my-el><template shadowrootmode=open shadowrootcustomelementregistry>x</template></my-el>",
  "<div><span></span><template shadowrootmode=open>late</template></div>",
  "<div><template shadowrootmode=open><b>x</template>y</div>",
  "<svg><template shadowrootmode=open>s</template></svg>"
];
const SELECTED = [
  "<select><selectedcontent></selectedcontent><option>A</option></select>",
  "<select><button><selectedcontent></selectedcontent></button><option>A</option><option selected>B</option></select>",
  "<select><button><selectedcontent></selectedcontent></button><option><b>A</b>a</option></select>"
];
const NS = {html: 'http://www.w3.org/1999/xhtml', svg: 'http://www.w3.org/2000/svg', math: 'http://www.w3.org/1998/Math/MathML',
  xlink: 'http://www.w3.org/1999/xlink', xml: 'http://www.w3.org/XML/1998/namespace', xmlns: 'http://www.w3.org/2000/xmlns/'};
const pad = (d) => '| ' + '  '.repeat(d);
function dumpChildren(parent, depth, lines) { for (let c = parent.firstChild; c; c = c.nextSibling) dumpNode(c, depth, lines); }
function dumpNode(n, depth, lines) {
  if (n.nodeType === 1) {
    const prefix = n.namespaceURI === NS.svg ? 'svg ' : n.namespaceURI === NS.math ? 'math ' : '';
    lines.push(pad(depth) + '<' + prefix + n.localName + '>');
    const attrs = [];
    for (const a of n.attributes) {
      const p = a.namespaceURI === NS.xlink ? 'xlink ' : a.namespaceURI === NS.xml ? 'xml ' : a.namespaceURI === NS.xmlns ? 'xmlns ' : '';
      attrs.push([p + a.localName, a.value]);
    }
    attrs.sort((x, y) => (x[0] < y[0] ? -1 : x[0] > y[0] ? 1 : 0));
    for (const [k, v] of attrs) lines.push(pad(depth + 1) + k + '="' + v + '"');
    if (n.namespaceURI === NS.html && n.localName === 'template') {
      lines.push(pad(depth + 1) + 'content');
      dumpChildren(n.content, depth + 2, lines);
    }
    if (n.shadowRoot) {
      lines.push(pad(depth + 1) + 'shadow-root (' + n.shadowRoot.mode + ')');
      dumpChildren(n.shadowRoot, depth + 2, lines);
    }
    dumpChildren(n, depth + 1, lines);
  } else if (n.nodeType === 3 || n.nodeType === 4) {
    lines.push(pad(depth) + '"' + n.data + '"');
  } else if (n.nodeType === 8) {
    lines.push(pad(depth) + '<!-- ' + n.data + ' -->');
  } else if (n.nodeType === 7) {
    lines.push(pad(depth) + '<?' + n.target + ' ' + n.data + '>');
  } else if (n.nodeType === 10) {
    let s = '<!DOCTYPE ' + n.name;
    if (n.publicId || n.systemId) s += ' "' + n.publicId + '" "' + n.systemId + '"';
    lines.push(pad(depth) + s + '>');
  }
}
function dump(root) { const lines = []; dumpChildren(root, 0, lines); return lines.join('\n'); }
function context(doc, spec) {
  if (spec.startsWith('svg ')) return doc.createElementNS(NS.svg, spec.slice(4));
  if (spec.startsWith('math ')) return doc.createElementNS(NS.math, spec.slice(5));
  return doc.createElementNS(NS.html, spec);
}
function fragmentDump(doc, spec, markup) {
  const c = context(doc, spec);
  c.innerHTML = markup;
  return dump(c.namespaceURI === NS.html && c.localName === 'template' ? c.content : c);
}
const blank = () => new DOMParser().parseFromString('', 'text/html');
const out = {};
for (const [file, index, data, fragment, scripting] of TREE) {
  out['tree:' + file + '#' + index + '#data'] = data;
  for (const on of [true, false]) {
    if ((scripting === 'on' && !on) || (scripting === 'off' && on)) continue;
    let d;
    if (fragment !== null) {
      d = fragmentDump(on ? document : blank(), fragment, data);
    } else if (!on) {
      d = dump(new DOMParser().parseFromString(data, 'text/html'));
    } else {
      const iframe = document.createElement('iframe');
      document.body.appendChild(iframe);
      const w = iframe.contentDocument;
      w.open();
      w.write(data);
      w.close();
      d = dump(w);
      iframe.remove();
    }
    out['tree:' + file + '#' + index + '#' + (on ? 'on' : 'off')] = d;
  }
}
for (const m of DOCS) out['doc:' + m] = dump(new DOMParser().parseFromString(m, 'text/html'));
for (const [c, m] of FRAGS) out['frag:' + c + '|' + m] = fragmentDump(blank(), c, m);
for (const m of DSD) {
  const doc = Document.parseHTMLUnsafe(m);
  out['dsd:' + m] = dump(doc);
  const flags = [];
  const walk = (n) => {
    for (let c = n.firstElementChild; c; c = c.nextElementSibling) {
      const s = c.shadowRoot;
      if (s) { flags.push([c.localName, s.mode, s.clonable, s.serializable, s.delegatesFocus, s.slotAssignment]); walk(s); }
      if (c.content) walk(c.content);
      walk(c);
    }
  };
  walk(doc);
  out['dsdflags:' + m] = JSON.stringify(flags);
  const host = document.createElement('div');
  host.setHTMLUnsafe(m);
  out['dsdfrag:' + m] = dump(host);
}
for (const m of SELECTED) out['selectedcontent:' + m] = dump(new DOMParser().parseFromString(m, 'text/html'));
for (const n of [511, 512, 513, 515]) out['depth:' + n] = dump(new DOMParser().parseFromString('<div>'.repeat(n) + 'x<span>y</span>z', 'text/html'));
for (const n of [65536, 70000, 140000])
  out['textnodes:' + n] = new DOMParser().parseFromString('<p>' + 'a'.repeat(n), 'text/html').querySelector('p').childNodes.length;
for (const k of [3, 50, 200]) {
  let m = '';
  for (let i = 0; i < k; i++) m += '<div><b a=' + i + '>x</div>';
  out['reconstruct:' + k] = new DOMParser().parseFromString(m, 'text/html').getElementsByTagName('b').length;
}
return out;

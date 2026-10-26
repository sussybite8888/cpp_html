// xml-parser probe: well-formed documents (prolog, content, CDATA, references, comments, PIs, DOCTYPE, encodings of text)
// Each case is [DOMParser type, source]; the result is one string with a row per case: type, source, the tree dump
// (see dump() below) and the XMLSerializer output, tab separated with \\, \n, \t and \r escaped. Captured with
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/wellformed.js --out tests/probes/xml-parser/wellformed.chrome.json
const cases = [
  ["application/xml", "<?xml version='1.0' encoding='UTF-8' standalone='yes'?><a/>"],
  ["application/xml", "<?xml version=\"1.0\"?>\n<!-- c -->\n<?pi data  here ?>\n<!DOCTYPE a PUBLIC 'pub' 'sys' [<!ENTITY e 'v'>]>\n<a>x<![CDATA[<y>]]>z&amp;&#65;&e;</a>\n<!-- after -->"],
  ["application/xml", "<a xmlns='u' xmlns:p='v' p:q='1' r='2' xml:lang='en'><b/><p:c/></a>"],
  ["application/xml", "<svg xmlns='http://www.w3.org/2000/svg'><script>1</script></svg>"],
  ["application/xml", "<a>\n  <b>  </b>\n</a>"],
  ["application/xml", "<a b='x&#10;y&#9;z\ny\tz' c='&lt;&amp;&quot;&apos;&gt;'/>"],
  ["application/xml", "<a><b/></a>   \n"],
  ["application/xml", "<a>\u00e9</a>"],
  ["application/xml", "\ufeff<a/>"],
  ["application/xml", "<html xmlns='http://www.w3.org/1999/xhtml'><body><p>x</p></body></html>"],
  ["application/xml", "<a/>"],
  ["application/xml", "<a></a>"],
  ["application/xml", "<a>text</a>"],
  ["application/xml", "<a b='1' c=\"2\"/>"],
  ["application/xml", "<root><child>one</child><child>two</child></root>"],
  ["application/xml", "<a>\n  <b>  </b>\n  <c/>\n</a>\n"],
  ["application/xml", "<?xml version='1.0' encoding='UTF-8'?>\n<a>x</a>"],
  ["application/xml", "<!-- lead --><a/><!-- trail -->"],
  ["application/xml", "<a><![CDATA[<not markup> & ]]]]><![CDATA[>]]></a>"],
  ["application/xml", "<a>&lt;&gt;&amp;&quot;&apos;&#65;&#x42;&#x1F600;</a>"],
  ["application/xml", "<a b=\"&lt;&amp;&#10;&#9;&#13;\"/>"],
  ["application/xml", "<a xml:lang='en' xml:space='preserve'>x</a>"],
  ["application/xml", "<a><?target some data?></a>"],
  ["application/xml", "<!DOCTYPE a SYSTEM 'a.dtd'><a/>"],
  ["application/xml", "<!DOCTYPE a PUBLIC '-//X//Y//EN' 'http://x/y.dtd'><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ELEMENT a (#PCDATA)>]><a>x</a>"],
  ["application/xml", "<a>\u00e9\u4e2d\ud83d\ude00</a>"],
  ["application/xml", "<\u00e9l\u00e9ment \u00e0='1'/>"],
  ["application/xml", "<a\r\n b='1'\r\n/>"],
  ["application/xml", "<a>line1\r\nline2\rline3\nline4</a>"],
  ["application/xml", "\ufeff<a/>"],
  ["application/xml", "<?xml version='1.0'?>\n\n<a/>\n\n"],
  ["application/xml", "<a><b><c><d><e/></d></c></b></a>"],
  ["application/xml", "<a b='x&#10;y' c='x\ny' d='x\ty'/>"],
  ["application/xml", "<a b='  spaced   '/>"],
  ["application/xml", "<a><b/>text<c/>more<!--c--><?p d?></a>"],
  ["application/xml", "<_a-b.c/>"],
  ["application/xml", "<a:b xmlns:a='urn:x'/>"],
  ["application/xml", "<a x='\"'/>"],
  ["application/xml", "<a x=\"'\"/>"]
];
function esc(s) { return s.replace(/\\/g, '\\\\').replace(/\n/g, '\\n').replace(/\r/g, '\\r').replace(/\t/g, '\\t'); }
function nm(n) { return (n.namespaceURI || '') + '|' + (n.prefix || '') + '|' + n.localName; }
function dump(n, depth, out) {
  const ind = ' '.repeat(depth);
  switch (n.nodeType) {
    case 1:
      if (n.namespaceURI === 'http://www.w3.org/1999/xhtml' && n.localName === 'parsererror') {
        // The fixed structure of the report (style, h3, div, h3) is checked by the unit tests; the dump keeps the message.
        out.push(ind + 'PARSERERROR "' + esc(n.getElementsByTagName('div')[0].textContent) + '"');
        break;
      }
      out.push(ind + 'E ' + nm(n));
      for (const a of n.attributes) out.push(ind + ' A ' + nm(a) + '="' + esc(a.value) + '"');
      for (const c of n.childNodes) dump(c, depth + 1, out);
      break;
    case 3: out.push(ind + 'T "' + esc(n.data) + '"'); break;
    case 4: out.push(ind + 'K "' + esc(n.data) + '"'); break;
    case 7: out.push(ind + 'P ' + n.target + ' "' + esc(n.data) + '"'); break;
    case 8: out.push(ind + 'C "' + esc(n.data) + '"'); break;
    case 10: out.push(ind + 'D ' + n.name + '|' + n.publicId + '|' + n.systemId); break;
    case 9: for (const c of n.childNodes) dump(c, depth, out); break;
  }
}
const parser = new DOMParser(), serializer = new XMLSerializer();
const rows = cases.map(([type, src]) => {
  const d = parser.parseFromString(src, type);
  const lines = [];
  dump(d, 0, lines);
  return [type, src, lines.join('\n'), serializer.serializeToString(d)].map(esc).join('\t');
});
return rows.join('\n');

// xml-parser probe: namespace declarations, prefixes, default namespaces, reserved prefixes and names
// Each case is [DOMParser type, source]; the result is one string with a row per case: type, source, the tree dump
// (see dump() below) and the XMLSerializer output, tab separated with \\, \n, \t and \r escaped. Captured with
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/namespaces.js --out tests/probes/xml-parser/namespaces.chrome.json
const cases = [
  ["application/xml", "<a>\ufffe</a>"],
  ["application/xml", "<a>\b</a>"],
  ["application/xml", "<a>\u000b</a>"],
  ["application/xml", "<a>\u007f\u0080</a>"],
  ["application/xml", "<a>\r</a>"],
  ["application/xml", "<a>\r\r\n\n\r</a>"],
  ["application/xml", "<a b='\r\r\n\t\n'/>"],
  ["application/xml", "<a>\ud83d\ude00</a>"],
  ["application/xml", "<a>x\u0000y</a>"],
  ["application/xml", "<\u00e9/>"],
  ["application/xml", "<a\u00b7/>"],
  ["application/xml", "<\u00b7a/>"],
  ["application/xml", "<a\u0300/>"],
  ["application/xml", "<\u0300a/>"],
  ["application/xml", "<a.b-c_d/>"],
  ["application/xml", "<_a/>"],
  ["application/xml", "<a:b:c/>"],
  ["application/xml", "<\u4e2d\u6587/>"],
  ["application/xml", "<a \u00e9='1'/>"],
  ["application/xml", "<xml/>"],
  ["application/xml", "<xmlns/>"],
  ["application/xml", "<xml:a xmlns:xml='http://www.w3.org/XML/1998/namespace'/>"],
  ["application/xml", "<xml:a/>"],
  ["application/xml", "<a xmlns:xml='http://www.w3.org/XML/1998/namespace'/>"],
  ["application/xml", "<a xmlns:xmlns='x'/>"],
  ["application/xml", "<a xmlns:xmlns='http://www.w3.org/2000/xmlns/'/>"],
  ["application/xml", "<a xmlns:p='http://www.w3.org/XML/1998/namespace'/>"],
  ["application/xml", "<a xmlns:p='http://www.w3.org/2000/xmlns/'/>"],
  ["application/xml", "<a xmlns='http://www.w3.org/XML/1998/namespace'/>"],
  ["application/xml", "<a xmlns:p='x' p:b='1' xmlns:q='x' q:b='2'/>"],
  ["application/xml", "<p:a xmlns:p='x' p:b='1' p:b='2'/>"],
  ["application/xml", "<a xmlns:p='x'><b xmlns:p='y'><p:c/></b><p:d/></a>"],
  ["application/xml", "<a xmlns='x'><b xmlns=''/></a>"],
  ["application/xml", "<a xmlns='x'><b xmlns=''><c xmlns='y'/></b></a>"],
  ["application/xml", "<a xml:space='preserve' xmlns:xlink='http://www.w3.org/1999/xlink' xlink:href='#x'/>"],
  ["application/xml", "<p:a xmlns:p='x'></p:a>"],
  ["application/xml", "<p:a xmlns:p='x'></q:a>"],
  ["application/xml", "<p:a xmlns:p='x'></a>"],
  ["application/xml", "<a></p:a>"],
  ["application/xml", "<a ></a >"],
  ["application/xml", "<a></a\n>"],
  ["application/xml", "<a></ a>"],
  ["application/xml", "<a><b></b ></a>"],
  ["application/xml", "<a b='1'\n\tc=\"2\"\r\nd=\"3\"/>"],
  ["application/xml", "<a b='x\"y'/>"],
  ["application/xml", "<a b=\"x'y\"/>"],
  ["application/xml", "<a b='a>b'/>"],
  ["application/xml", "<a>a>b</a>"],
  ["application/xml", "<a>a]]b</a>"],
  ["application/xml", "<a>a]>b</a>"],
  ["application/xml", "<a>]]]></a>"],
  ["application/xml", "<a>>]]></a>"],
  ["application/xml", "<a b=\"]]>\"/>"],
  ["application/xml", "<a b='\u0001'/>"],
  ["application/xml", "<a b='a\tb'/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a x CDATA 'd' y CDATA #IMPLIED>]><a y='1'/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a x CDATA 'd'>]><a x='1'/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a x NMTOKEN 'd'>]><a x='  1   2 '/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a x CDATA #FIXED 'd'>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST b x CDATA 'd'>]><a><b/></a>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a xmlns CDATA 'u'>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ATTLIST a xmlns:p CDATA 'u'>]><p:a/>"],
  ["application/xml", "<a xmlns='urn:a'><b/><c xmlns='urn:c'><d/></c></a>"],
  ["application/xml", "<p:a xmlns:p='urn:p'><p:b p:c='1'/></p:a>"],
  ["application/xml", "<a xmlns:p='urn:p' xmlns:q='urn:q'><p:b q:c='1' p:d='2'/></a>"],
  ["application/xml", "<a xmlns:p='urn:p'><b xmlns:p='urn:other'><p:c/></b><p:d/></a>"],
  ["application/xml", "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink'><use xlink:href='#a'/></svg>"],
  ["application/xml", "<html xmlns='http://www.w3.org/1999/xhtml'><head><title>t</title></head><body><p class='x'>y</p><br/></body></html>"],
  ["application/xml", "<m:math xmlns:m='http://www.w3.org/1998/Math/MathML'><m:mi>x</m:mi></m:math>"],
  ["application/xml", "<a xmlns='urn:a' xmlns:p='urn:p' p:x='1' y='2'/>"]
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

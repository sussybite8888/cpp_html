// xml-parser probe: XHTML/SVG documents, XHTML entity sets by public identifier, other MIME types
// Each case is [DOMParser type, source]; the result is one string with a row per case: type, source, the tree dump
// (see dump() below) and the XMLSerializer output, tab separated with \\, \n, \t and \r escaped. Captured with
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/xhtml.js --out tests/probes/xml-parser/xhtml.chrome.json
const cases = [
  ["application/xhtml+xml", "<html xmlns='http://www.w3.org/1999/xhtml'><head><title>T</title></head><body><p>Hello<br/>world</p><script>var x = 1 < 2;</script></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body><p>a&nbsp;b&copy;c&hellip;&lang;&rarr;&amp;</p></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Transitional//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;&mdash;&eacute;&NotEqualTilde;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML Basic 1.0//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Frameset//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1 plus MathML 2.0 plus SVG 1.1//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML Basic 1.1//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD MathML 2.0//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//WAPFORUM//DTD XHTML Mobile 1.0//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD HTML 4.01//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html><html xmlns='http://www.w3.org/1999/xhtml'><body>&nbsp;</body></html>"],
  ["application/xhtml+xml", "<html xmlns='http://www.w3.org/1999/xhtml'><body><p>unclosed</body></html>"],
  ["application/xhtml+xml", "<html xmlns='http://www.w3.org/1999/xhtml'><body><br></body></html>"],
  ["application/xhtml+xml", "<p>no namespace</p>"],
  ["application/xhtml+xml", "<html xmlns='http://www.w3.org/1999/xhtml'><body><svg xmlns='http://www.w3.org/2000/svg'><circle r='1'/></svg><math xmlns='http://www.w3.org/1998/Math/MathML'><mi>x</mi></math></body></html>"],
  ["image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'><rect width='5' height='5' fill='red'/><text>hi</text></svg>"],
  ["image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'><g><rect/></svg>"],
  ["image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'"],
  ["image/svg+xml", "<!-- c --><svg xmlns='http://www.w3.org/2000/svg'><path d='M0 0'></svg>"],
  ["image/svg+xml", "<?xml version='1.0'?><!DOCTYPE svg PUBLIC '-//W3C//DTD SVG 1.1//EN' 'http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd'><svg xmlns='http://www.w3.org/2000/svg'/>"],
  ["text/xml", "<a><b>text</b></a>"],
  ["text/xml", "<a><b>text</a>"],
  ["text/xml", ""],
  ["application/xml", "<rss version='2.0'><channel><title>T</title><item><title>I</title><link>http://x/</link></item></channel></rss>"],
  ["application/xml", "<feed xmlns='http://www.w3.org/2005/Atom'><title>T</title><entry><id>1</id></entry></feed>"]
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

// xml-parser probe: realistic XHTML, SVG, RSS and XML documents with typical mistakes
// Each case is [DOMParser type, source]; the result is one string with a row per case: type, source, the tree dump
// (see dump() below) and the XMLSerializer output, tab separated with \\, \n, \t and \r escaped. Captured with
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/realworld.js --out tests/probes/xml-parser/realworld.chrome.json
const cases = [
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\" /><title>T &amp; U</title><style type=\"text/css\">p > a { color: red }</style></head>\n<body><h1 id=\"top\">Hi&nbsp;there</h1><p class=\"x y\">A <b>bold</b> <i>it</i> &copy; 2024 &mdash; <a href=\"a?b=1&amp;c=2\">link</a><br />\n<img src=\"i.png\" alt=\"\" /></p><ul><li>1</li><li>2</li></ul><table><tr><td>c</td></tr></table></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><p>unclosed<br></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><p>a & b</p></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><input disabled /><a href=foo>x</a></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><p class=\"a\" class=\"b\">x</p></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title><script type=\"text/javascript\">//<![CDATA[\nif (a < b && c) { x(); }\n//]]></script></head><body/></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title><script>if (a < b) {}</script></head><body/></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><p>&unknown;</p></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><P>upper</P></body></html>"],
  ["application/xhtml+xml", "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\">\n<head><title>x</title></head><body><p>text</body></p></html>"],
  ["application/xhtml+xml", "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body><svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\"><circle cx=\"5\" cy=\"5\" r=\"4\" fill=\"red\"/><text x=\"1\" y=\"2\">hi</text></svg><math xmlns=\"http://www.w3.org/1998/Math/MathML\"><mi>x</mi><mo>+</mo><mn>1</mn></math></body></html>"],
  ["application/xhtml+xml", "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><form action=\"/s\" method=\"post\"><input type=\"text\" name=\"q\" value=\"v\"/><select><option value=\"1\" selected=\"selected\">1</option></select><textarea>a\n b</textarea></form></body></html>"],
  ["image/svg+xml", "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\">\n<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"100\" height=\"100\"><defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#fff\"/></linearGradient></defs><rect width=\"100\" height=\"100\" fill=\"url(#g)\"/><use xlink:href=\"#g\"/><style>.a{fill:red}</style><text>caf&#233;</text></svg>"],
  ["image/svg+xml", "<svg xmlns=\"http://www.w3.org/2000/svg\"><rect/></svg>\n"],
  ["image/svg+xml", "<svg xmlns=\"http://www.w3.org/2000/svg\"><rect></svg>"],
  ["image/svg+xml", "<svg><rect/></svg>"],
  ["image/svg+xml", "<svg xmlns=\"http://www.w3.org/2000/svg\"><a:b/></svg>"],
  ["image/svg+xml", "<svg xmlns=\"http://www.w3.org/2000/svg\"><text>&nbsp;</text></svg>"],
  ["image/svg+xml", "<svg xmlns=\"http://www.w3.org/2000/svg\"><![CDATA[x]]><desc><![CDATA[<b>]]></desc></svg>"],
  ["application/xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><channel><title>Feed</title><item><title>One &amp; two</title><dc:creator>Me</dc:creator><description><![CDATA[<p>html</p>]]></description></item></channel></rss>"],
  ["application/xml", "<?xml version=\"1.0\"?>\n<!-- c -->\n<?xml-stylesheet type=\"text/xsl\" href=\"s.xsl\"?>\n<root><a/><b x=\"1\"/>\n</root>\n<!-- end -->"],
  ["application/xml", "<root>\n\t<item id=\"1\">\n\t\t<name>A</name>\n\t</item>\n</root>"],
  ["application/xml", "<a>caf\u00e9 \u00fc\u00f1\u00ee \u4e2d\u6587 \ud83d\ude00 \u2028</a>"],
  ["application/xml", "<a>\u00a0\u200b\u2060\ufeff</a>"],
  ["application/xml", "<a b=\"1\" c='2' d = \"3\"\n e\n=\n'4'/>"],
  ["application/xml", "<a><b></a>"],
  ["application/xml", "<a></b>"],
  ["application/xml", "<a>text"],
  ["application/xml", "<a b=1/>"],
  ["application/xml", "<a b/>"],
  ["application/xml", "<a><b/></a><c/>"],
  ["application/xml", "text only"],
  ["application/xml", "<a>&nbsp;</a>"],
  ["application/xml", "<a>a & b</a>"],
  ["application/xml", "<a>1 < 2</a>"],
  ["application/xml", "<a b=\"1 < 2\"/>"],
  ["application/xml", "<a b=\"&\"/>"],
  ["application/xml", "<a><![CDATA[unclosed</a>"],
  ["application/xml", "<a><!-- unclosed</a>"],
  ["application/xml", "<a><?pi unclosed</a>"],
  ["application/xml", "<a>\u0000</a>"],
  ["application/xml", "<a>\b</a>"],
  ["application/xml", "<a\n  b='1'\n  c=2\n/>"],
  ["application/xml", "<a>\n\n\n<b>\n</c>\n</a>"],
  ["application/xml", "<?xml version=\"1.0\"?><a/>\n<?xml version=\"1.0\"?>"],
  ["application/xml", "\n<?xml version=\"1.0\"?><a/>"],
  ["application/xml", "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a>\u00e9</a>"],
  ["application/xml", "<?xml version=\"1.0\" standalone=\"yes\"?><a/>"],
  ["application/xml", "<!DOCTYPE html><html><body><br></body></html>"],
  ["application/xml", "<!DOCTYPE html>\n<html><head></head><body></body></html>"],
  ["application/xml", "<!doctype html><html/>"],
  ["application/xml", "<a xmlns:x=\"urn:x\" x:y=\"1\"><x:b x:c=\"2\"/></a>"],
  ["application/xml", "<a xmlns=\"urn:a\"><b xmlns:p=\"urn:p\"><p:c/></b><p:d/></a>"],
  ["application/xml", "<x:a xmlns:x=\"urn:x\"><x:b></x:a></x:b>"],
  ["application/xml", "<a xmlns:x=\"\"/>"],
  ["application/xml", "<a xmlns=\"urn:a\" xmlns=\"urn:b\"/>"],
  ["application/xml", "<a x:y=\"1\"/>"],
  ["application/xml", "<a><b x:y=\"1\"/></a>"],
  ["application/xml", "<a:b><c:d/></a:b>"],
  ["application/xml", "<a xml:lang=\"en\" xml:space=\"preserve\" xml:base=\"http://x/\" xml:id=\"i\"/>"],
  ["application/xml", "<a xml:foo=\"1\"/>"],
  ["application/xml", "<?pi?><?pi2 data?><a/>"],
  ["application/xml", "<a><?pi data?><?pi2?></a>"],
  ["application/xml", "<a>]]></a>"],
  ["application/xml", "<a><![CDATA[]]]]><![CDATA[>]]></a>"],
  ["application/xml", "<a>&#x0;</a>"],
  ["application/xml", "<a>&#xD7FF;&#xE000;&#xFFFD;&#x10000;&#x10FFFF;</a>"],
  ["application/xml", "<a>&#xFFFF;</a>"],
  ["application/xml", "<a>&#x110000;</a>"],
  ["application/xml", "<a>&#1;</a>"],
  ["application/xml", "<a>&#9;&#10;&#13;</a>"],
  ["application/xml", "<a b=\"&#9;&#10;&#13;\"/>"],
  ["application/xml", "<a b=\"tab\there\nnl\r\ncrlf\"/>"],
  ["application/xml", "<a>cr\rlf\ncrlf\r\nend</a>"],
  ["application/xml", "<a>\n</a>"],
  ["application/xml", "  <a/>  "],
  ["application/xml", "\ufeff<?xml version=\"1.0\"?><a/>"],
  ["application/xml", "<a>xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx</a>"],
  ["application/xml", "<ns:a xmlns:ns=\"urn:n\" ns:b=\"1\" b=\"2\"/>"],
  ["application/xml", "<a>\n<!-- comment with - dash -->\n<!--- bad -->\n</a>"],
  ["application/xml", "<a><!-- -- --></a>"],
  ["application/xml", "<a><!----></a>"]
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

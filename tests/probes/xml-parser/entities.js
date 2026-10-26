// xml-parser probe: entity references, the internal DTD subset, ATTLIST defaults and the entity budget
// Each case is [DOMParser type, source]; the result is one string with a row per case: type, source, the tree dump
// (see dump() below) and the XMLSerializer output, tab separated with \\, \n, \t and \r escaped. Captured with
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/entities.js --out tests/probes/xml-parser/entities.chrome.json
const cases = [
  ["application/xml", "<!DOCTYPE html><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Transitional//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD HTML 4.01//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//w3c//dtd xhtml 1.0 strict//en' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html SYSTEM 'http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html SYSTEM 'about:legacy-compat'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML Basic 1.0//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Frameset//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE a PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x'><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x'><a b='&nbsp;'/>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x' [<!ENTITY nbsp 'X'>]><a>&nbsp;</a>"],
  ["application/xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x'><a>&foo;</a>"],
  ["application/xml", "<!DOCTYPE a SYSTEM 'x' [<!ENTITY e SYSTEM 'y'>]><a>&e;&amp;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a>&E;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&#38;#60;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&#60;b/>'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<b>t</b>'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<!--c-->'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<![CDATA[x]]>'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&f;'><!ENTITY f 'F'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x\"y'>]><a b='&e;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e \"x'y\">]><a b='&e;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<'>]><a b='&e;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'a\nb\tc'>]><a b='&e;'>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a>&e</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x']><a/>"],
  ["application/xml", "<!DOCTYPE a [<!FOO>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ELEMENT a (b)>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ELEMENT a (b)> junk]><a/>"],
  ["application/xml", "<!DOCTYPE a [%pe;]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY % pe '<!ENTITY e \"x\">'> %pe;]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!NOTATION n SYSTEM 'x'>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<![INCLUDE[ ]]>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<?pi?>]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!-- c -- -->]><a/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a>&e;&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e1 'xxxxxxxxxx'><!ENTITY e2 '&e1;&e1;&e1;&e1;&e1;&e1;&e1;&e1;&e1;&e1;'><!ENTITY e3 '&e2;&e2;&e2;&e2;&e2;&e2;&e2;&e2;&e2;&e2;'><!ENTITY e4 '&e3;&e3;&e3;&e3;&e3;&e3;&e3;&e3;&e3;&e3;'>]><a>&e4;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;x&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&amp;&amp;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&#65;&#66;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&amp;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e 'x&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;x'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;'>]><a>&e;&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;'><!ENTITY g '&e;'>]><a>&g;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '<b>&f;&f;</b>'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;'>]><a b='&e;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&f;'><!ENTITY f 'F'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;'><!ENTITY g '&e;&e;&e;'>]><a>&g;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;'><!ENTITY g '&e;&e;&e;&e;'>]><a>&g;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;'><!ENTITY g '&e;&e;&e;&e;&e;'>]><a>&g;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;'>]><a>&e;&e;&e;&e;&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;'>]><a>&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<b>t</b>'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY % pe 'text'><!ENTITY e '%pe;'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'xx'>]><a>\n\n  &foo;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '<b>xx'>]><a>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a><b>&e;</b><c b='&e;'/></a>"],
  ["application/xml", "<?xml standalone='yes' version='1.0'?><a/>"],
  ["application/xml", "<a b='&amp;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&amp;'>]><a b='&e;'>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e '&#38;'>]><a b='&e;'>&e;</a>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a b='[&e;]' c='&amp;&lt;&#65;'/>"],
  ["application/xml", "<!DOCTYPE a [<!ENTITY e 'x'>]><a>&e;<b/>&e;</a>"],
  ["application/xml", "<a b='1' xmlns:p='x' p:c='2' xmlns='y' d='3'/>"],
  ["application/xml", "<p:a xmlns:p='x' xmlns:q='x' q:b='1' p:b='1'/>"]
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

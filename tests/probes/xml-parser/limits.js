// xml-parser probe: nesting depth and size limits. Each case is [DOMParser type, source] (built with repeat()); the
// result is one string with a row per case: type, source length, a summary of the tree (maximum depth, node and
// attribute counts, text length, the parsererror message) and the source's first 40 characters, tab separated.
//   node tools/chrome/chrome_ref.mjs about:blank --probe tests/probes/xml-parser/limits.js --out tests/probes/xml-parser/limits.chrome.json
const nest = (n) => '<a>'.repeat(n) + '</a>'.repeat(n);
const cases = [
  ['application/xml', nest(100)], ['application/xml', nest(4999)], ['application/xml', nest(5000)], ['application/xml', nest(5001)],
  ['application/xml', '<a>'.repeat(5001)],
  ['application/xml', '<a ' + Array.from({length: 200}, (_, i) => 'a' + i + '="1"').join(' ') + '/>'],
  ['application/xml', '<a>' + '<b/>'.repeat(2000) + '</a>'],
  ['application/xml', '<a>' + 'x'.repeat(20000) + '</a>'],
  ['application/xml', '<a b="' + 'x'.repeat(20000) + '"/>'],
  ['application/xml', '<a><!--' + 'c'.repeat(20000) + '--></a>'],
  ['application/xml', '<a>' + '&amp;'.repeat(3000) + '</a>'],
  ['application/xml', '<!DOCTYPE a [<!ENTITY e "xy">]><a>' + '&e;'.repeat(2000) + '</a>'],
];
const parser = new DOMParser();
const rows = cases.map(([type, src]) => {
  const d = parser.parseFromString(src, type);
  let maxDepth = 0, nodes = 0, attrs = 0, text = 0;
  const walk = [[d, 0]];
  while (walk.length) {
    const [n, depth] = walk.pop();
    nodes++;
    maxDepth = Math.max(maxDepth, depth);
    if (n.nodeType === 1) attrs += n.attributes.length;
    if (n.nodeType === 3) text += n.data.length;
    for (const c of n.childNodes) walk.push([c, depth + 1]);
  }
  const pe = d.getElementsByTagName('parsererror')[0];
  const msg = pe ? pe.getElementsByTagName('div')[0].textContent : '';
  return [type, src.length, 'depth=' + maxDepth + ' nodes=' + nodes + ' attrs=' + attrs + ' text=' + text + ' error=' + msg, src.slice(0, 40)].join('\t');
});
return rows.join('\n');

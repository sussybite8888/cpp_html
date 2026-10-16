// w0-css: how Chrome handles a stray top-level '}' in a style attribute /
// cssText (CSS Syntax 3 §5.4.4) and stray brackets in setProperty values.
const out = {};
const el = document.createElement('div');
document.body.appendChild(el);
const css = [
  'color:red} background:blue',
  'color: red; } background: blue',
  '}',
  '} color: red',
  'color:red}',
  '@media x } color: red',
  'a } color: red',
  'color: red; a } color: blue; width: 10px',
  'color: red; ] width: 10px',
  'color: red; ) width: 10px',
];
out.cssText = {};
for (const c of css) { el.style.cssText = c; out.cssText[c] = el.style.cssText; }
out.attr = {};
for (const c of css) { el.setAttribute('style', c); out.attr[c] = el.style.cssText; }
const sp = [
  ['color', 'red }'], ['color', 'red )'], ['color', 'red ]'], ['--x', '{a;b}'], ['--x', '{a!important}'],
  ['--x', 'a }'], ['--x', '(a;b)'], ['--x', '[a!b]'], ['--x', 'a;b'], ['--x', 'a ! b'],
];
out.setProperty = [];
for (const [p, v] of sp) {
  el.removeAttribute('style');
  el.style.setProperty(p, v);
  out.setProperty.push([p, v, el.style.getPropertyValue(p)]);
}
return out;

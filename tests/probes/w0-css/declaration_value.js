// w0-css: which <declaration-value> token sequences Chrome accepts (CSS Syntax 3
// §8.2 <declaration-value>): stray closers, bad strings and bad urls, at top level
// and nested in blocks, through setProperty and through cssText.
const el = document.createElement('div');
document.body.appendChild(el);
const values = ['a ]', 'a )', 'a }', '[a)]', '(a]b)', '(a}b)', '{a)b}', '(a "b\n)', '"b\n', 'url(a b)', '(url(a b))',
                'a;b', '(a;b)', 'a!b', '{a!b}', 'a !important x'];
const out = { custom: [], cssTextCustom: [], color: [], cssTextColor: [] };
for (const v of values) {
  el.removeAttribute('style'); el.style.setProperty('--x', v); out.custom.push([v, el.style.getPropertyValue('--x')]);
  el.style.cssText = '--x: ' + v; out.cssTextCustom.push([v, el.style.cssText]);
}
for (const v of ['red ]', 'red )', 'red }', 'red "b\n', 'red url(a b)']) {
  el.removeAttribute('style'); el.style.setProperty('color', v); out.color.push([v, el.style.getPropertyValue('color')]);
  el.style.cssText = 'color: ' + v; out.cssTextColor.push([v, el.style.cssText]);
}
return out;

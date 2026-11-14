// DOMMatrix(string), WebKitCSSMatrix(string) and setMatrixValue(): each case gives is2D and m11..m44, or the exception
// name. Left out: 'perspective(none)', which hangs Chrome 157's renderer.
const cases = ['', ' ', 'none', 'NONE', ' none ', 'matrix(1, 0, 0, 1, 0, 0)', 'matrix(1,2,3,4,5,6)',
  'matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,10,20,30,1)', 'translate(10px, 20px)', 'translate(10px)', 'translateX(1in)',
  'translateY(2cm)', 'translateZ(5px)', 'translate3d(1px, 2px, 3px)', 'translate3d(1px, 2px, 0)', 'translate(10%)',
  'translate(1em)', 'translate(1rem)', 'translate(1vw)', 'translate(1cqw)', 'translate(1lh)', 'translate(1dvh)',
  'translate(calc(10px + 5px))', 'translate(calc(1in + 2px))', 'translate(calc(10px + 1em))', 'translate(calc(10% + 5px))',
  'translate(calc(sign(1px) * 3px))', 'translate(calc(10px * sibling-index()))', 'translate(0)', 'translate(5)',
  'translate(-0px)', 'translate(1Q)', 'translate(1pt)', 'translate(1pc)', 'translate(1mm)', 'translate(1x)',
  'scale(2)', 'scale(2, 3)', 'scale(50%)', 'scale(-0)', 'scaleX(2)', 'scaleZ(1)', 'scaleZ(2)', 'scale3d(1,2,3)',
  'scale3d(1,1,1)', 'rotate(45deg)', 'rotate(0.5turn)', 'rotate(1rad)', 'rotate(100grad)', 'rotate(0)',
  'rotate(calc(45deg))', 'rotate(calc(1turn / 4))', 'rotateZ(45deg)', 'rotateX(30deg)', 'rotateX(0)',
  'rotate3d(1,1,1,45deg)', 'rotate3d(0,0,1,45deg)', 'skew(10deg)', 'skew(10deg, 20deg)', 'skewX(10deg)',
  'skewY(10deg)', 'perspective(100px)', 'perspective(1000px)', 'perspective(0)', 'perspective(0.5px)',
  'translateZ(0)', 'translate(10px) rotate(45deg) scale(2)', 'scale(2) translate(10px)',
  'translateX(1.5px) rotate(90deg)', 'inherit', 'initial', 'unset', 'revert', 'none none', 'translate(10px) none',
  'bogus(1)', 'translate(', 'translate(10px', 'translate(10px,)', 'translate(1px, 1px, 1px)', '  translate(1px)  ',
  'translate( 1px , 2px )', 'translate(var(--x))', 'translate(1px) /* c */', 'TRANSLATE(1PX)',
  'translate(10px, 20px) !important', 'translate(1px);', 'translate(1e10px)', 'translate(calc(infinity * 1px))',
  'scale(1e40)'];
// One line per case: "2d" or "3d" then m11..m44 rounded to 9 decimals, or "throws <name>".
const values = (m) => [m.m11, m.m12, m.m13, m.m14, m.m21, m.m22, m.m23, m.m24, m.m31, m.m32, m.m33, m.m34,
  m.m41, m.m42, m.m43, m.m44].map((x) => String(+x.toFixed(9))).join(' ');
const run = (f) => { try { const m = f(); return (m.is2D ? '2d ' : '3d ') + values(m); } catch (e) { return 'throws ' + e.name; } };
const out = {};
for (const c of cases) out[c] = run(() => new DOMMatrix(c));
out['DOMMatrixReadOnly translate(1px, 2px)'] = run(() => new DOMMatrixReadOnly('translate(1px, 2px)'));
out['WebKitCSSMatrix none'] = run(() => new WebKitCSSMatrix('none'));
out['setMatrixValue translate(3px, 4px)'] = run(() => new DOMMatrix([2, 0, 0, 2, 0, 0]).setMatrixValue('translate(3px, 4px)'));
out['setMatrixValue none'] = run(() => new DOMMatrix([2, 0, 0, 2, 0, 0]).setMatrixValue('none'));
out['setMatrixValue 1em'] = run(() => new DOMMatrix([2, 0, 0, 2, 0, 0]).setMatrixValue('translate(1em)'));
// What apple.com's gallery scripts do: the computed transform of an untransformed element is 'none'.
out['computed none'] = run(() => new DOMMatrix(getComputedStyle(document.body).getPropertyValue('transform')));
return out;

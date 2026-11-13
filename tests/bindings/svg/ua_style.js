// The SVG UA style sheet (src/svg/ua/svg.css, Blink's svg.css) and presentation attributes through the cascade.
function build(html) {
  var d = document.createElement('div');
  d.innerHTML = html;
  document.body.appendChild(d);
  return d;
}

test(function() {
  var d = build('<svg id="s" width="20" height="20"><svg id="n"></svg><symbol id="sym"></symbol><foreignObject id="fo"></foreignObject><g id="g"></g></svg>');
  assert_equals(getComputedStyle(d.querySelector('#s')).overflow, 'hidden', 'svg:not(:root)');
  assert_equals(getComputedStyle(d.querySelector('#n')).overflow, 'hidden');
  assert_equals(getComputedStyle(d.querySelector('#fo')).overflow, 'hidden');
  assert_equals(getComputedStyle(d.querySelector('#sym')).overflow, 'hidden');
  assert_equals(getComputedStyle(d.querySelector('#g')).overflow, 'visible');
  d.remove();
}, 'overflow: hidden on viewport-establishing SVG elements');

test(function() {
  var d = build('<svg width="20" height="20"><text id="t">x</text><a id="a" href="#x"><rect/></a></svg>');
  assert_equals(getComputedStyle(d.querySelector('#t')).cursor, 'text');
  assert_equals(getComputedStyle(d.querySelector('#a')).cursor, 'pointer');
  d.remove();
}, 'cursor rules');

test(function() {
  var d = build('<svg id="s" width="30" height="30" style="display:block"><rect id="r" width="5" height="5" opacity="0.5" visibility="hidden" font-size="12" display="none"/></svg>');
  var r = d.querySelector('#r');
  var cs = getComputedStyle(r);
  assert_equals(cs.opacity, '0.5', 'opacity presentation attribute');
  assert_equals(cs.visibility, 'hidden');
  assert_equals(cs.fontSize, '12px', 'a unitless font-size attribute is px');
  assert_equals(cs.display, 'none');
  r.setAttribute('opacity', '0.25');
  assert_equals(getComputedStyle(r).opacity, '0.25', 'attribute changes restyle');
  r.style.opacity = '1';
  assert_equals(getComputedStyle(r).opacity, '1', 'the style attribute wins over the presentation attribute');
  d.remove();
}, 'presentation attributes reach the cascade');

test(function() {
  var d = build('<div id="box"><svg id="s" width="40" height="30"></svg></div>');
  var s = d.querySelector('#s');
  assert_equals(s.getBoundingClientRect().width, 40);
  assert_equals(s.getBoundingClientRect().height, 30);
  s.setAttribute('width', '100');
  assert_equals(s.getBoundingClientRect().width, 100, 'width attribute is a presentation attribute for the svg box');
  d.remove();
}, 'width/height attributes size the outermost svg');

// <use> instance trees (SVG 2 section 5.6): a shadow clone of the referenced element, symbol handling, updates,
// cycles and limits. The instance is built in a task after insertion; tests wait for it.
var NS = 'http://www.w3.org/2000/svg';
function build(html) {
  var d = document.createElement('div');
  d.innerHTML = html;
  document.body.appendChild(d);
  return d;
}
function settle() { return new Promise(function(resolve) { setTimeout(resolve, 0); }); }

promise_test(function() {
  var d = build('<svg><defs><rect id="r" width="10" height="10"/></defs><use id="u" href="#r" x="5" y="6"/></svg>');
  var use = d.querySelector('#u');
  assert_true(use instanceof SVGUseElement);
  assert_equals(use.x.baseVal.value, 5);
  assert_equals(use.y.baseVal.value, 6);
  assert_equals(use.href.baseVal, '#r');
  assert_equals(use.shadowRoot, null, 'the instance root is closed');
  return settle().then(function() {
    // Chrome keeps the use's x/y out of its CTM and inside its bounding box (tests/probes/svg-layout-paint/ctm.chrome.json).
    var m = use.getCTM();
    assert_equals(m.e, 0, 'x/y are not part of the use element\'s CTM');
    assert_equals(m.f, 0);
    var b = use.getBBox();
    assert_equals(b.x, 5, 'the instance is translated by x/y in the use\'s user space');
    assert_equals(b.y, 6);
    assert_equals(b.width, 10, 'the use boxes its instance');
    assert_equals(b.height, 10);
    d.remove();
  });
}, 'use instantiates a rect and getBBox/getCTM see the instance');

promise_test(function() {
  var d = build('<svg><use id="u" href="#late"/></svg>');
  var use = d.querySelector('#u');
  return settle().then(function() {
    assert_equals(use.getBBox().width, 0, 'dangling reference: no instance');
    var r = document.createElementNS(NS, 'rect');
    r.setAttribute('id', 'late');
    r.setAttribute('width', '7');
    r.setAttribute('height', '3');
    d.firstChild.appendChild(r);
    return settle();
  }).then(function() {
    assert_equals(use.getBBox().width, 7, 'inserting the target instantiates it');
    d.querySelector('#late').setAttribute('width', '9');
    return settle();
  }).then(function() {
    assert_equals(use.getBBox().width, 9, 'a change of the target updates the instance');
    d.querySelector('#late').remove();
    return settle();
  }).then(function() {
    assert_equals(use.getBBox().width, 0, 'removing the target removes the instance');
    d.remove();
  });
}, 'forward references and updates');

promise_test(function() {
  var d = build('<svg><defs><symbol id="s" viewBox="0 0 10 10"><rect width="10" height="10"/></symbol></defs><use id="u" href="#s" width="50" height="50"/></svg>');
  var use = d.querySelector('#u');
  return settle().then(function() {
    var b = use.getBBox();
    assert_equals(b.width, 50, 'the symbol becomes an svg element holding its children (tests/probes/svg-layout-paint/bbox.chrome.json)');
    d.remove();
  });
}, 'use of a symbol');

promise_test(function() {
  var d = build('<svg><use id="a" href="#b"/><use id="b" href="#a"/></svg>');
  return settle().then(function() {
    assert_equals(d.querySelector('#a').getBBox().width, 0, 'a cycle has no instance');
    assert_equals(d.querySelector('#b').getBBox().width, 0);
    d.remove();
  });
}, 'use cycles produce no instance and do not hang');

promise_test(function() {
  var d = build('<svg><g id="g"><use id="self" href="#g"/></g></svg>');
  return settle().then(function() {
    assert_equals(d.querySelector('#self').getBBox().width, 0, 'a use referencing its own ancestor has no instance');
    d.remove();
  });
}, 'use referencing an ancestor');

promise_test(function() {
  // Nested uses: each level doubles the instance count; the size limit stops the explosion.
  var html = '<svg><defs><g id="l0"><rect width="1" height="1"/></g>';
  for (var i = 1; i <= 12; i++) html += '<g id="l' + i + '"><use href="#l' + (i - 1) + '"/><use href="#l' + (i - 1) + '"/></g>';
  html += '</defs><use id="top" href="#l12"/></svg>';
  var d = build(html);
  return settle().then(function() {
    assert_true(d.querySelector('#top') instanceof SVGUseElement, 'the page survived');
    d.remove();
  });
}, 'exponentially nested uses stay bounded');

test(function() {
  var d = build('<svg><use href="#nothing"/><use/><use href="http://example.com/x.svg#a"/><use href="#"/></svg>');
  assert_equals(d.querySelectorAll('use').length, 4);
  d.remove();
}, 'invalid references are harmless');

// Web Animations 1 §6.6 KeyframeEffect: processing a keyframes argument (array and property-indexed forms, offsets,
// easing, composite, shorthands, custom properties), getKeyframes() and setKeyframes() (WPT
// web-animations/interfaces/KeyframeEffect/processing-a-keyframes-argument-001/002, getKeyframes, setKeyframes).
const target = document.createElement('div');
document.body.appendChild(target);
const kf = (effect) => effect.getKeyframes();

test(() => {
  const e = new KeyframeEffect(target, [{opacity: 0}, {opacity: 1}], 1000);
  const k = kf(e);
  assert_equals(k.length, 2);
  assert_equals(k[0].offset, null);
  assert_equals(k[0].computedOffset, 0);
  assert_equals(k[1].computedOffset, 1);
  assert_equals(k[0].easing, 'linear');
  assert_equals(k[0].composite, 'auto');
  assert_equals(k[0].opacity, '0');
  assert_equals(k[1].opacity, '1');
  assert_array_equals(Object.keys(k[0]), ['offset', 'easing', 'composite', 'opacity', 'computedOffset']);
}, 'array form');

test(() => {
  const e = new KeyframeEffect(target, {marginLeft: ['1px', '2px'], margin: ['3px']}, 100);
  const k = kf(e);
  assert_equals(k.length, 2);
  assert_equals(k[0].marginLeft, '1px');
  assert_equals(k[1].margin, '3px');
  assert_equals(k[1].marginLeft, '2px');
  assert_equals(k[1].computedOffset, 1);
}, 'property-indexed form with a shorthand and a single value');

test(() => {
  const e = new KeyframeEffect(target, [{opacity: 0}, {opacity: 0.5}, {opacity: 0.6, offset: 0.8}, {opacity: 1}], 1);
  assert_array_equals(kf(e).map(k => k.computedOffset), [0, 0.4, 0.8, 1]);
  const f = new KeyframeEffect(target, {opacity: [0, 0.5, 1], offset: [null, 0.2]}, 1);
  assert_array_equals(kf(f).map(k => k.computedOffset), [0, 0.2, 1]);
  const g = new KeyframeEffect(target, {opacity: 1}, 1);
  assert_array_equals(kf(g).map(k => k.computedOffset), [1]);
}, 'computed offsets');

test(() => {
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0, offset: 0.5}, {opacity: 1, offset: 0.2}]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0, offset: -1}]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0, offset: 2}]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, {opacity: [0, 1], offset: [0.6, 0.2]}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0, easing: 'nope'}]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, {opacity: [0, 1], easing: ['linear', 'bad']}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0, composite: 'bogus'}]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [1, 2]));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {duration: -1}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {duration: 'abc'}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {iterations: -1}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {iterationStart: -1}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {fill: 'sideways'}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], {delay: Infinity}));
  assert_throws_js(TypeError, () => new KeyframeEffect(target, [{opacity: 0}], NaN));
  assert_throws_dom('SyntaxError', () => new KeyframeEffect(target, [{opacity: 0}], {pseudoElement: 'before'}));
}, 'invalid arguments throw');

test(() => {
  const e = new KeyframeEffect(target, [{opacity: 0, easing: 'ease-in', composite: 'add'},
                                        {opacity: 1, easing: 'steps(2, start)'}], 1);
  const k = kf(e);
  assert_equals(k[0].easing, 'ease-in');
  assert_equals(k[0].composite, 'add');
  assert_equals(k[1].easing, 'steps(2, start)');
  const p = new KeyframeEffect(target, {opacity: [0, 0.5, 1], easing: ['ease', 'linear'], composite: ['add']}, 1);
  assert_array_equals(kf(p).map(k => k.easing), ['ease', 'linear', 'ease']);
  assert_array_equals(kf(p).map(k => k.composite), ['add', 'add', 'add']);
}, 'easing and composite per keyframe, repeated in the property-indexed form');

test(() => {
  const e = new KeyframeEffect(target, [{cssFloat: 'left', width: '10px', bogus: '1', '--x': 'a', offset: 0, float: 'right'}], 1);
  const k = kf(e)[0];
  assert_equals(k.cssFloat, 'left');
  assert_equals(k.width, '10px');
  assert_equals(k['--x'], 'a');
  assert_false('bogus' in k);
  assert_false('float' in k);
  const order = [];
  new KeyframeEffect(target, [{get width() { order.push('width'); return '1px'; },
                               get easing() { order.push('easing'); return 'linear'; },
                               get offset() { order.push('offset'); return null; },
                               get composite() { order.push('composite'); return 'auto'; },
                               get height() { order.push('height'); return '1px'; }}], 1);
  assert_array_equals(order, ['composite', 'easing', 'offset', 'height', 'width']);
}, 'property names: cssFloat, custom properties, unknown names, access order');

test(() => {
  const e = new KeyframeEffect(target, null, 1);
  assert_array_equals(kf(e), []);
  e.setKeyframes([{opacity: '0.25'}, {opacity: '0.75'}]);
  assert_equals(kf(e)[1].opacity, '0.75');
  e.setKeyframes(null);
  assert_array_equals(kf(e), []);
  assert_throws_js(TypeError, () => e.setKeyframes([{offset: 3}]));
  const copy = new KeyframeEffect(new KeyframeEffect(target, {opacity: [0, 1]}, {duration: 50, composite: 'add'}));
  assert_equals(copy.target, target);
  assert_equals(copy.composite, 'add');
  assert_equals(copy.getTiming().duration, 50);
  assert_equals(kf(copy).length, 2);
}, 'setKeyframes and the copy constructor');

test(() => {
  const e = new KeyframeEffect(target, [{opacity: 0}], 1);
  assert_equals(e.target, target);
  e.target = null;
  assert_equals(e.target, null);
  assert_equals(e.pseudoElement, null);
  e.pseudoElement = '::before';
  assert_equals(e.pseudoElement, '::before');
  assert_throws_dom('SyntaxError', () => { e.pseudoElement = 'garbage'; });
  e.pseudoElement = null;
  assert_equals(e.composite, 'replace');
  e.composite = 'accumulate';
  assert_equals(e.composite, 'accumulate');
  e.composite = 'nonsense';
  assert_equals(e.composite, 'accumulate', 'invalid enum values are ignored by setters');
}, 'target, pseudoElement and composite');

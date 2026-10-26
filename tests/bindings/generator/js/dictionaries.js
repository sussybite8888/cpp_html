// Dictionaries (WebIDL section 3.2.17; js.md section 6 field rules): defaulted members, optional members,
// the "specified" form, required members, inheritance (mapped and unmapped parents), lexicographic
// conversion order, nested dictionaries and dictionary results.

test(() => {
  const t = new TestThing();
  assert_equals(t.takeDict(),
                'base=7;baseOnly=-;flag=false;label=null;count=-;numbers=-;color=green;thing=-;scores=-;either=-;' +
                'callback=-;specified=-;strict=-;inner=none');
  assert_equals(t.takeDict(undefined), t.takeDict({}));
  assert_equals(t.takeDict(null), t.takeDict({}), 'null converts like undefined');
}, 'defaults apply to absent members (the C++ initializers are overridden)');

test(() => {
  const t = new TestThing('peer');
  const s = t.takeDict({
    baseValue: '11', baseOnly: 'b', flag: 1, label: 'L', count: 65537, numbers: [1, 2], color: 'dark-blue',
    thing: t, scores: {a: 1, b: 2, c: 3}, either: 'e', callback: () => 0, specifiedFlag: false, strictNumber: 4,
    inner: {note: 'n'}, unknown: 'ignored'
  });
  assert_equals(s, 'base=11;baseOnly=b;flag=true;label=L;count=1;numbers=2;color=dark-blue;thing=peer;scores=3;' +
                       'either=string:e;callback=yes;specified=false;strict=4;inner=n');
  assert_equals(t.takeDict({either: 5}).split(';')[9], 'either=long:5');
  assert_equals(t.takeDict({label: null}).split(';')[3], 'label=null');
  assert_equals(t.takeDict({specifiedFlag: true}).split(';')[11], 'specified=true');
}, 'every member form converts');

test(() => {
  const t = new TestThing();
  assert_throws_js(TypeError, () => t.takeDict(5), 'a primitive is not a dictionary');
  assert_throws_js(TypeError, () => t.takeDict('x'));
  assert_throws_js(TypeError, () => t.takeDict({color: 'purple'}), 'invalid enum member throws');
  assert_throws_js(TypeError, () => t.takeDict({strictNumber: 2 ** 40}), '[EnforceRange] member');
  assert_throws_js(TypeError, () => t.takeDict({thing: {}}));
  assert_throws_js(TypeError, () => t.takeDict({callback: 5}));
  let e;
  try {
    t.takeDict({color: 'purple'});
  } catch (x) {
    e = x;
  }
  assert_true(e.message.indexOf("'color'") >= 0, e.message);
}, 'member conversion errors');

test(() => {
  const t = new TestThing();
  assert_equals(t.takeRequired({id: 'x'}), 'x:-');
  assert_equals(t.takeRequired({id: 'x', extra: 2}), 'x:2');
  assert_throws_js(TypeError, () => t.takeRequired({}));
  assert_throws_js(TypeError, () => t.takeRequired({id: undefined}));
  let e;
  try {
    t.takeRequired({extra: 1});
  } catch (x) {
    e = x;
  }
  assert_true(e instanceof TypeError);
  assert_true(e.message.indexOf('id') >= 0 && e.message.indexOf('Required member is undefined') >= 0, e.message);
}, 'required members');

test(() => {
  const t = new TestThing();
  const order = [];
  const handler = {
    get(target, key) {
      if (typeof key === 'string') order.push(key);
      return undefined;
    }
  };
  t.takeDict(new Proxy({}, handler));
  assert_array_equals(order, ['baseOnly', 'baseValue', 'callback', 'color', 'count', 'either', 'flag', 'inner',
                              'label', 'numbers', 'scores', 'specifiedFlag', 'strictNumber', 'thing']);
}, 'members are read base dictionary first, each in lexicographic order');

test(() => {
  const t = new TestThing();
  const reads = [];
  const o = {};
  Object.defineProperty(o, 'flag', {get() { reads.push('flag'); throw new RangeError('getter'); }});
  Object.defineProperty(o, 'label', {get() { reads.push('label'); return 'never'; }});
  assert_throws_js(RangeError, () => t.takeDict(o), 'a throwing getter propagates');
  assert_array_equals(reads, ['flag'], 'conversion stops at the first exception');
}, 'getter exceptions propagate');

test(() => {
  const t = new TestThing();
  assert_equals(t.takeFlattened(), '1,2');
  assert_equals(t.takeFlattened({fromBase: 5}), '5,2');
  assert_equals(t.takeFlattened({own: 9, fromBase: 8}), '8,9');
}, 'an unmapped parent dictionary converts into the derived struct');

test(() => {
  const t = new TestThing();
  const r = t.roundTrip({});
  assert_array_equals(Object.keys(r), ['baseValue', 'color', 'flag', 'inner', 'label']);
  assert_equals(r.baseValue, 7);
  assert_equals(r.color, 'green');
  assert_equals(r.flag, false);
  assert_equals(r.label, null);
  assert_equals(r.inner.note, 'none');
  const r2 = t.roundTrip({baseOnly: 'q', count: 3, numbers: [4, 5], scores: {z: 1}, either: 'w', thing: t,
                          specifiedFlag: true});
  assert_array_equals(Object.keys(r2), ['baseOnly', 'baseValue', 'color', 'count', 'either', 'flag', 'inner',
                                        'label', 'numbers', 'scores', 'specifiedFlag', 'thing']);
  assert_array_equals(r2.numbers, [4, 5]);
  assert_equals(r2.scores.z, 1);
  assert_equals(r2.either, 'w');
  assert_equals(r2.thing, t);
  assert_equals(r2.specifiedFlag, true);
  assert_equals(Object.getPrototypeOf(r2), Object.prototype);
}, 'dictionary results contain the present members, in order');

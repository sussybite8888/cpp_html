// Legacy platform objects (WebIDL section 3.9): indexed and named getters, setters and deleters through the
// exotic methods, the named property visibility algorithm, [LegacyOverrideBuiltIns] and
// [LegacyUnenumerableNamedProperties].

test(() => {
  const list = new TestList();
  const a = new TestThing('alpha'), b = new TestThing('beta');
  list.append(a);
  list.append(b);
  assert_equals(list[0], a);
  assert_equals(list[1], b);
  assert_equals(list[2], undefined, 'an unsupported index');
  assert_equals(list['1'], b, 'canonical numeric string');
  assert_true(0 in list);
  assert_false(2 in list);
  const d = Object.getOwnPropertyDescriptor(list, 0);
  assert_equals(d.value, a);
  assert_false(d.writable, 'no indexed setter: read-only');
  assert_true(d.enumerable);
  assert_true(d.configurable);
  list[0] = b;
  assert_equals(list[0], a, 'a set without an indexed setter is ignored (sloppy)');
  assert_throws_js(TypeError, () => { 'use strict'; Object.defineProperty(list, 0, {value: 1}); });
  list.append(new TestThing('gamma'));
  assert_equals(list[2].name, 'gamma', 'live');
}, 'indexed getter');

test(() => {
  const list = new TestList();
  const a = new TestThing('alpha');
  list.append(a);
  assert_equals(list.alpha, a, 'a supported property name');
  assert_equals(list.missing, undefined);
  assert_equals(typeof list.append, 'function', 'prototype members win over named properties');
  const shadow = new TestThing('length');
  list.append(shadow);
  assert_equals(list.length, 2, 'a named property never hides a prototype property');
  list.expando = 5;
  assert_equals(list.expando, 5, 'expandos still work');
  assert_true(Object.getOwnPropertyNames(list).includes('expando'));
  assert_false(Object.keys(list).includes('alpha'),
               '[LegacyUnenumerableNamedProperties]: named properties are not enumerable');
  assert_false(Object.getOwnPropertyDescriptor(list, 'alpha').enumerable);
  assert_true(Object.getOwnPropertyDescriptor(list, 0).enumerable);
}, 'named getter and the visibility algorithm');

// WebIDL section 3.9.6 and Chrome 156: indices first, then the visible named properties, then the own (expando)
// keys. QuickJS appends an exotic class's get_own_property_names keys after the shape's own keys, so the expando
// comes first here; the fix is a third_party/quickjs patch (exotic array-index keys into the sorted index range,
// exotic string keys before the shape's string keys).
test_skip_until('js-runtime-gc', () => {
  const list = new TestList();
  list.append(new TestThing('alpha'));
  list.append(new TestThing('beta'));
  list.expando = 5;
  assert_array_equals(Object.getOwnPropertyNames(list), ['0', '1', 'alpha', 'beta', 'expando'],
                      '[[OwnPropertyKeys]]: indices, visible names, then own keys');
  assert_array_equals(Object.keys(list), ['0', '1', 'expando']);
}, 'legacy platform object [[OwnPropertyKeys]] order');

test(() => {
  const m = new TestNamedMap();
  m.foo = 'bar';
  assert_equals(m.foo, 'bar', 'named setter');
  assert_true('foo' in m);
  assert_false(Object.prototype.hasOwnProperty.call(m, 'nope'));
  m.builtIn = 'shadowed';
  assert_equals(m.builtIn, 'shadowed', '[LegacyOverrideBuiltIns]: named properties shadow the prototype');
  m.n = 5;
  assert_equals(m.n, '5', 'the value converts to DOMString');
  assert_true(delete m.foo, 'named deleter');
  assert_equals(m.foo, undefined);
  assert_array_equals(Object.keys(m).sort(), ['builtIn', 'n']);
  const d = Object.getOwnPropertyDescriptor(m, 'n');
  assert_true(d.writable);
  assert_true(d.enumerable);
  Object.defineProperty(m, 'viaDefine', {value: 'dv', writable: true, enumerable: true, configurable: true});
  assert_equals(m.viaDefine, 'dv', '[[DefineOwnProperty]] goes to the named setter');
  assert_throws_js(TypeError, () => Object.defineProperty(m, 'acc', {get() { return 1; }}),
                   'an accessor descriptor is rejected');
}, 'named setter and deleter, [LegacyOverrideBuiltIns]');

test(() => {
  const s = new TestIndexedSetter();
  assert_equals(s[0], 10);
  s[1] = 25;
  assert_equals(s[1], 25, 'indexed setter');
  s[2] = '30';
  assert_equals(s[2], 30, 'value converted to long; appended');
  assert_equals(s.length, 3);
  assert_throws_dom('IndexSizeError', () => { s[10] = 1; }, 'setter exceptions propagate');
  assert_true(Object.getOwnPropertyDescriptor(s, 0).writable, 'writable with an indexed setter');
  assert_false(delete s[0], 'indexed properties cannot be deleted');
  assert_equals(s[0], 10);
}, 'indexed setter');

test(() => {
  const all = new TestAllLike();
  assert_equals(typeof all, 'undefined', '[[IsHTMLDDA]]: typeof is "undefined"');
  assert_true(all == undefined, 'loosely equal to undefined');
  assert_true(all == null);
  assert_false(all === undefined);
  assert_false(!!all, 'falsy');
  assert_equals(all('only').name, 'only', '[[Call]] runs the legacy caller operation');
  assert_equals(all('other'), null);
  assert_equals(all(), null);
  assert_equals(all.item('only'), all('only'));
  assert_throws_js(TypeError, () => new all('only'), 'not a constructor');
  assert_class_string(all, 'TestAllLike');
}, 'a callable [[IsHTMLDDA]] object (legacyCaller, htmlDDA)');

test(() => {
  // WebIDL section 3.9: an interface that inherits an indexed/named getter is itself a legacy platform object.
  const sub = new TestSubList();
  const t = new TestThing('only');
  sub.append(t);
  assert_equals(sub.length, 1);
  assert_equals(sub[0], t, 'inherited indexed getter');
  assert_equals(sub.only, t, 'inherited named getter');
  assert_true(0 in sub);
  assert_equals(sub[5], undefined);
  assert_equals(Object.keys(sub).join(), '0', 'inherited [LegacyUnenumerableNamedProperties]');
  const u = new TestThing('second');
  sub[1] = u;
  assert_equals(sub.length, 2, 'own indexed setter');
  assert_equals(sub[1], u);
}, 'special operations are inherited along the interface chain');

// Interface objects and prototypes (WebIDL sections 3.7.1-3.7.3), constructors and subclassing,
// [LegacyFactoryFunction], [LegacyWindowAlias], [LegacyNamespace], [LegacyNoInterfaceObject],
// [LegacyUnforgeable], [Unscopable], stringifiers (section 3.7.7), [Default] toJSON (section 3.7.8),
// namespaces (section 3.13) and the [Global] interface.

test(() => {
  assert_equals(typeof TestThing, 'function');
  assert_equals(TestThing.name, 'TestThing');
  assert_equals(TestThing.length, 0, 'the shortest constructor overload');
  assert_equals(TestStringified.length, 1);
  const d = Object.getOwnPropertyDescriptor(globalThis, 'TestThing');
  assert_true(d.writable);
  assert_false(d.enumerable);
  assert_true(d.configurable);
  const p = Object.getOwnPropertyDescriptor(TestThing, 'prototype');
  assert_false(p.writable);
  assert_false(p.enumerable);
  assert_false(p.configurable);
  const c = Object.getOwnPropertyDescriptor(TestThing.prototype, 'constructor');
  assert_equals(c.value, TestThing);
  assert_true(c.writable);
  assert_false(c.enumerable);
  assert_true(c.configurable);
}, 'interface object and prototype property descriptors');

test(() => {
  assert_equals(Object.getPrototypeOf(TestChild), TestThing, 'interface objects inherit');
  assert_equals(Object.getPrototypeOf(TestThing), TestBase);
  assert_equals(Object.getPrototypeOf(TestBase), Function.prototype);
  assert_equals(Object.getPrototypeOf(TestChild.prototype), TestThing.prototype);
  assert_equals(Object.getPrototypeOf(TestBase.prototype), Object.prototype);
  assert_class_string(TestThing.prototype, 'TestThing');
  assert_class_string(new TestThing(), 'TestThing');
  assert_class_string(new TestThing().child, 'TestChild', 'the most-derived prototype');
}, 'prototype chains and class strings');

test(() => {
  assert_throws_js(TypeError, () => TestThing(), 'calling without new');
  let e;
  try {
    TestThing();
  } catch (x) {
    e = x;
  }
  assert_equals(e.message,
                "Failed to construct 'TestThing': Please use the 'new' operator, this DOM object constructor cannot be called as a function.");
  assert_throws_js(TypeError, () => new TestBase(), 'no constructor: Illegal constructor');
  const t = new TestThing(7);
  assert_equals(t.id, 7);
  assert_equals(t.name, 'numbered', 'the default of the optional constructor argument');
  assert_equals(new TestThing('named').name, 'named');
  assert_equals(new TestThing(3, 'three').name, 'three');
}, 'constructors and overloaded constructors');

test(() => {
  class Sub extends TestThing {
    constructor() {
      super('sub');
      this.extra = 1;
    }
    hello() {
      return 'hi ' + this.name;
    }
  }
  const s = new Sub();
  assert_true(s instanceof Sub);
  assert_true(s instanceof TestThing);
  assert_equals(Object.getPrototypeOf(s), Sub.prototype);
  assert_equals(s.hello(), 'hi sub');
  assert_equals(s.extra, 1);
  function F() {}
  F.prototype = 5;
  const r = Reflect.construct(TestThing, [], F);
  assert_equals(Object.getPrototypeOf(r), TestThing.prototype, 'a non-object NewTarget.prototype falls back');
  const o = Reflect.construct(TestThing, [], Object);
  assert_equals(Object.getPrototypeOf(o), Object.prototype, 'GetPrototypeFromConstructor(NewTarget)');
  assert_equals(TestThing.prototype.describe.call(o, 1), 'long:1', 'still a TestThing platform object');
}, 'subclassing and NewTarget');

test(() => {
  assert_false('TestHidden' in globalThis, '[LegacyNoInterfaceObject]');
  const h = new TestThing().hidden;
  assert_equals(h.hiddenValue, 99);
  assert_class_string(h, 'TestHidden');
  assert_false(Object.prototype.hasOwnProperty.call(Object.getPrototypeOf(h), 'constructor') &&
               Object.getPrototypeOf(h).constructor !== Object, 'no interface object');
}, '[LegacyNoInterfaceObject]');

test(() => {
  assert_equals(typeof TestFactory, 'function');
  assert_equals(TestFactory.name, 'TestFactory');
  assert_equals(TestFactory.length, 0);
  assert_equals(TestFactory.prototype, TestFactoryProduct.prototype);
  assert_equals(new TestFactory().size, 4, 'the default argument');
  const p = new TestFactory(9);
  assert_equals(p.size, 9);
  assert_true(p instanceof TestFactoryProduct);
  assert_throws_js(TypeError, () => TestFactory(1));
  assert_throws_js(TypeError, () => new TestFactoryProduct(), 'the interface itself has no constructor');
  const d = Object.getOwnPropertyDescriptor(globalThis, 'TestFactory');
  assert_false(d.enumerable);
}, '[LegacyFactoryFunction]');

test(() => {
  assert_equals(TestAlias, TestAliased);
  assert_equals(TestAlias2, TestAliased);
  assert_equals(TestAlias.name, 'TestAliased');
  assert_false('TestNamespaced' in globalThis, '[LegacyNamespace] is not on the global');
  assert_equals(typeof TestNamespace.TestNamespaced, 'function');
  assert_true(new TestNamespace.TestNamespaced() instanceof TestNamespace.TestNamespaced);
}, '[LegacyWindowAlias] and [LegacyNamespace]');

test(() => {
  const u = new TestUnforgeable();
  const d = Object.getOwnPropertyDescriptor(u, 'locked');
  assert_true(d !== undefined, '[LegacyUnforgeable] attributes are own properties');
  assert_false(d.configurable);
  assert_true(d.enumerable);
  assert_equals(u.locked, 7);
  assert_false('locked' in TestUnforgeable.prototype);
  const op = Object.getOwnPropertyDescriptor(u, 'lockedOp');
  assert_false(op.configurable);
  assert_false(op.writable);
  assert_equals(u.lockedOp(), 8);
  assert_throws_js(TypeError, () => Object.defineProperty(u, 'locked', {value: 1}));
  assert_false(delete u.locked);
  assert_not_equals(Object.getOwnPropertyDescriptor(new TestUnforgeable(), 'locked').get, undefined);
  assert_equals(Object.getOwnPropertyDescriptor(new TestUnforgeable(), 'locked').get, d.get,
                'one accessor function per realm');
}, '[LegacyUnforgeable]');

test(() => {
  const u = TestThing.prototype[Symbol.unscopables];
  assert_equals(typeof u, 'object');
  assert_equals(Object.getPrototypeOf(u), null);
  assert_true(u.unscopableOp);
  assert_array_equals(Object.keys(u), ['unscopableOp']);
  const d = Object.getOwnPropertyDescriptor(TestThing.prototype, Symbol.unscopables);
  assert_false(d.writable);
  assert_false(d.enumerable);
  assert_true(d.configurable);
  const t = new TestThing('w');
  let unscopableOp = 'outer';
  let seen;
  with (t) {
    seen = [unscopableOp, name];
  }
  assert_equals(seen[0], 'outer', 'a with statement skips [Unscopable] members');
  assert_equals(seen[1], 'w');
}, '[Unscopable]');

test(() => {
  const s = new TestStringified('v');
  assert_equals(String(s), 'stringified:v');
  assert_equals(s + '', 'stringified:v');
  assert_equals(`${s}`, 'stringified:v');
  assert_true(Object.prototype.hasOwnProperty.call(TestStringified.prototype, 'toString'));
  assert_throws_js(TypeError, () => TestStringified.prototype.toString.call({}));
  const h = new TestHref('http://x/');
  assert_equals(String(h), 'http://x/', 'stringifier attribute');
  h.href = 'http://y/';
  assert_equals(h.toString(), 'http://y/');
}, 'stringifiers');

test(() => {
  const b = new TestThing('j');
  assert_equals(typeof TestBase.prototype.toJSON, 'function');
  assert_equals(JSON.stringify(b), '{"baseAttr":5}', 'the attributes of the inheritance stack of the declaring interface');
  const j = TestBase.prototype.toJSON.call(b);
  assert_equals(Object.getPrototypeOf(j), Object.prototype);
  assert_throws_js(TypeError, () => TestBase.prototype.toJSON.call({}));
}, '[Default] toJSON');

test(() => {
  assert_class_string(TestNamespace, 'TestNamespace');
  assert_equals(Object.getPrototypeOf(TestNamespace), Object.prototype);
  assert_equals(typeof TestNamespace, 'object');
  assert_throws_js(TypeError, () => new TestNamespace.twice(1), 'namespace operations are not constructors');
  assert_equals(TestNamespace.join(['a', 'b']), 'a,b');
  assert_equals(TestNamespace.join(['a', 'b'], '-'), 'a-b');
  const d = Object.getOwnPropertyDescriptor(globalThis, 'TestNamespace');
  assert_false(d.enumerable);
  assert_true(d.writable);
}, 'namespaces');

test(() => {
  assert_true(Object.prototype.hasOwnProperty.call(globalThis, 'globalName'),
              '[Global]: attributes live on the global object itself');
  assert_true(Object.prototype.hasOwnProperty.call(globalThis, 'globalTwice'));
  assert_equals(selfRef, globalThis, 'an interface-typed result that is the global');
  const d = Object.getOwnPropertyDescriptor(globalThis, 'selfRef');
  assert_false(d.configurable, '[LegacyUnforgeable] on the global');
  globalName = 'changed';
  assert_equals(globalName, 'changed');
  assert_equals(typeof TestGlobal, 'function');
  assert_throws_js(TypeError, () => new TestGlobal());
}, '[Global] interface');

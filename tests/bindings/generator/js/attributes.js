// Attributes (WebIDL section 3.7.6): getters/setters, conversions on set, nullable types, static attributes,
// [Replaceable], [PutForwards], [LegacyLenientSetter], [LegacyLenientThis], [SameObject], [Reflect],
// event handler attributes, mixin members and partial-interface free functions.

test(() => {
  const t = new TestThing();
  assert_equals(t.name, 'thing');
  t.name = 'renamed';
  assert_equals(t.name, 'renamed');
  t.name = 42;
  assert_equals(t.name, '42', 'ToString on set');
  t.name = null;
  assert_equals(t.name, 'null', 'null is "null" without [LegacyNullToEmptyString]');
  assert_equals(t.baseAttr, 5, 'inherited attribute');
  assert_equals(t.id, 0);
}, 'DOMString attribute get/set and inherited attribute');

test(() => {
  const t = new TestThing();
  const d = Object.getOwnPropertyDescriptor(TestThing.prototype, 'name');
  assert_equals(typeof d.get, 'function');
  assert_equals(typeof d.set, 'function');
  assert_true(d.enumerable);
  assert_true(d.configurable);
  assert_equals(d.get.name, 'get name');
  assert_equals(d.set.name, 'set name');
  assert_equals(d.get.length, 0);
  assert_equals(d.set.length, 1);
  const ro = Object.getOwnPropertyDescriptor(TestThing.prototype, 'id');
  assert_equals(ro.set, undefined, 'readonly attribute has no setter');
  assert_false(Object.prototype.hasOwnProperty.call(t, 'name'), 'attributes live on the prototype');
  t.id = 99;  // sloppy-mode set of an accessor without setter is ignored
  assert_equals(t.id, 0);
}, 'attribute property descriptors');

test(() => {
  const getter = Object.getOwnPropertyDescriptor(TestThing.prototype, 'name').get;
  assert_throws_js(TypeError, () => getter.call({}));
  assert_throws_js(TypeError, () => getter.call(new TestList()));
  assert_throws_js(TypeError, () => getter.call(undefined));
  const setter = Object.getOwnPropertyDescriptor(TestThing.prototype, 'name').set;
  assert_throws_js(TypeError, () => setter.call(5, 'x'));
  assert_equals(getter.call(new TestThing().child), 'thing', 'a subclass instance is accepted');
}, 'attribute this checks (Illegal invocation)');

test(() => {
  const t = new TestThing();
  t.ratio = NaN;
  assert_true(Number.isNaN(t.ratio), 'unrestricted double accepts NaN');
  t.ratio = -0;
  assert_true(Object.is(t.ratio, -0), '-0 is preserved');
  t.ratio = Infinity;
  assert_equals(t.ratio, Infinity);
  t.strictRatio = 1.5;
  assert_equals(t.strictRatio, 1.5);
  assert_throws_js(TypeError, () => { t.strictRatio = NaN; });
  assert_throws_js(TypeError, () => { t.strictRatio = Infinity; });
  assert_equals(t.strictRatio, 1.5, 'a failed set leaves the value');
  t.strictRatio = '2.25';
  assert_equals(t.strictRatio, 2.25);
}, 'restricted and unrestricted double');

test(() => {
  const t = new TestThing();
  t.enforced = 12;
  assert_equals(t.enforced, 12);
  t.enforced = 12.9;
  assert_equals(t.enforced, 12, 'EnforceRange truncates');
  assert_throws_js(TypeError, () => { t.enforced = 2 ** 31; });
  assert_throws_js(TypeError, () => { t.enforced = NaN; });
  assert_throws_js(TypeError, () => { t.enforced = Infinity; });
  t.clamped = 300;
  assert_equals(t.clamped, 255, 'Clamp clamps');
  t.clamped = -5;
  assert_equals(t.clamped, 0);
  t.clamped = 2.5;
  assert_equals(t.clamped, 2, 'Clamp rounds half to even');
  t.clamped = 3.5;
  assert_equals(t.clamped, 4);
  t.big = 2 ** 53 - 1;
  assert_equals(t.big, 2 ** 53 - 1);
  t.big = -(2 ** 40);
  assert_equals(t.big, -(2 ** 40));
  t.ubig = -1;
  assert_equals(t.ubig, 2 ** 64, 'unsigned long long wraps modulo 2^64 (as a double)');
  t.ubig = 2 ** 40;
  assert_equals(t.ubig, 2 ** 40);
}, 'integer conversions: [EnforceRange], [Clamp], long long');

test(() => {
  const t = new TestThing();
  t.nullToEmpty = null;
  assert_equals(t.nullToEmpty, '');
  t.nullToEmpty = undefined;
  assert_equals(t.nullToEmpty, 'undefined');
  t.maybeName = null;
  assert_equals(t.maybeName, null, 'nullable string');
  t.maybeName = undefined;
  assert_equals(t.maybeName, null, 'undefined converts to null for a nullable');
  t.maybeName = 'x';
  assert_equals(t.maybeName, 'x');
  assert_equals(t.maybeFlag, null);
  t.maybeFlag = 0;
  assert_equals(t.maybeFlag, false);
  t.maybeFlag = null;
  assert_equals(t.maybeFlag, null);
  t.maybeShort = 70000;
  assert_equals(t.maybeShort, 70000 - 65536, 'short wraps modulo 2^16');
}, 'nullable attributes and [LegacyNullToEmptyString]');

test(() => {
  const t = new TestThing();
  t.usv = 'a\uD800b';
  assert_equals(t.usv, 'a�b', 'lone surrogates become U+FFFD');
  t.bytes = 'ÿ\u0001';
  assert_equals(t.bytes, 'ÿ\u0001');
  assert_throws_js(TypeError, () => { t.bytes = 'Ā'; });
}, 'USVString and ByteString');

test(() => {
  const t = new TestThing();
  assert_equals(t.color, 'red');
  t.color = 'dark-blue';
  assert_equals(t.color, 'dark-blue');
  t.color = 'purple';
  assert_equals(t.color, 'dark-blue', 'an invalid enumeration value is ignored on set');
  t.color = '';
  assert_equals(t.color, '');
  assert_equals(t.optionalColor, null);
  t.optionalColor = 'green';
  assert_equals(t.optionalColor, 'green');
  t.optionalColor = null;
  assert_equals(t.optionalColor, null);
}, 'enumeration attributes');

test(() => {
  const t = new TestThing();
  const u = new TestThing('peer');
  assert_equals(t.peer, null);
  t.peer = u;
  assert_equals(t.peer, u, 'the same wrapper comes back');
  t.peer = null;
  assert_equals(t.peer, null);
  assert_throws_js(TypeError, () => { t.peer = {}; });
  assert_throws_js(TypeError, () => { t.peer = 'x'; });
}, 'interface-typed attribute');

test(() => {
  const t = new TestThing();
  assert_equals(t.child, t.child, '[SameObject]');
  assert_true(t.child instanceof TestChild);
  assert_equals(t.child.childOnly, 'child');
  t.child.expando = 1;
  assert_equals(t.child.expando, 1);
}, '[SameObject] attribute');

test(() => {
  assert_equals(TestThing.staticCounter, 0);
  TestThing.staticCounter = 7;
  assert_equals(TestThing.staticCounter, 7);
  assert_false('staticCounter' in TestThing.prototype);
  TestThing.staticCounter = 0;
}, 'static attribute');

test(() => {
  const t = new TestThing();
  assert_equals(t.replaceable, 3);
  t.replaceable = 'shadow';
  assert_equals(t.replaceable, 'shadow', '[Replaceable] creates an own data property');
  assert_true(Object.prototype.hasOwnProperty.call(t, 'replaceable'));
  assert_equals(new TestThing().replaceable, 3);
  t.forwarded = 'via forward';
  assert_equals(t.name, 'via forward', '[PutForwards=name]');
  t.lenientSetter = 99;
  assert_equals(t.lenientSetter, 4, '[LegacyLenientSetter] ignores the set');
  const lenient = Object.getOwnPropertyDescriptor(TestThing.prototype, 'lenientThis').get;
  assert_equals(lenient.call({}), undefined, '[LegacyLenientThis] returns undefined for a wrong this');
  assert_equals(t.lenientThis, 6);
}, '[Replaceable], [PutForwards], [LegacyLenientSetter], [LegacyLenientThis]');

test(() => {
  assert_equals(replaceableCounter, 11);
  replaceableCounter = 'replaced';
  assert_equals(replaceableCounter, 'replaced', '[Replaceable] on the global');
}, '[Replaceable] on a [Global] interface');

test(() => {
  const t = new TestThing();
  assert_equals(t.reflected, '');
  t.reflected = 'abc';
  assert_equals(t.reflected, 'abc');
  assert_equals(t.reflectedCount, 0);
  t.reflectedCount = 17;
  assert_equals(t.reflectedCount, 17);
  assert_false(t.reflectedFlag);
  t.reflectedFlag = true;
  assert_true(t.reflectedFlag);
  t.reflectedFlag = false;
  assert_false(t.reflectedFlag);
}, '[Reflect] attributes');

// HTML section 2.6.1 numeric reflection: [ReflectDefault], [ReflectRange], [ReflectPositiveWithFallback], [ReflectPositive].
test(() => {
  const t = new TestThing();
  assert_equals(t.reflectedClamped, 7, 'the default for an absent attribute');
  t.reflectedClamped = 20; assert_equals(t.reflectedClamped, 9, 'clamped to the range maximum');
  t.reflectedClamped = 0; assert_equals(t.reflectedClamped, 2, 'clamped to the minimum');
  t.reflectedClamped = 4294967295; assert_equals(t.reflectedClamped, 7, 'above the unsigned long range: the default');
  assert_equals(t.reflectedFallback, 3);
  t.reflectedFallback = 0; assert_equals(t.reflectedFallback, 3, 'zero stores the default');
  t.reflectedFallback = 5; assert_equals(t.reflectedFallback, 5);
  assert_equals(t.reflectedSigned, -4);
  t.reflectedSigned = -9; assert_equals(t.reflectedSigned, -9);
  assert_equals(t.reflectedPositive, 1.5);
  t.reflectedPositive = 2.5; assert_equals(t.reflectedPositive, 2.5);
  t.reflectedPositive = -1; assert_equals(t.reflectedPositive, 2.5, 'a non-positive value is ignored');
}, 'numeric reflection with default, range and positive modes');

test(() => {
  const t = new TestThing();
  assert_equals(t.overriddenReflect, 'override:', 'a manifest get replaces the generated reflection');
  t.overriddenReflect = 'x'; assert_equals(t.overriddenReflect, 'override:x');
  assert_true(t.reflectedInterface instanceof TestChild, '[Reflect] on an interface type is a plain accessor');
  assert_equals(t.reflectedInterface, t.child);
}, 'a manifest override beats [Reflect]; interface types are not reflected');

test(() => {
  const t = new TestThing();
  t.trustedString = '<b>'; assert_equals(t.trustedString, '<b>');
  t.trustedEmpty = null; assert_equals(t.trustedEmpty, '', '[LegacyNullToEmptyString] survives the union collapse');
  t.writeAll('a', 'b', 'c'); assert_equals(t.writeAll.length, 0);
  assert_false('hiddenMember' in t, 'a manifest "hidden" member is not exposed');
}, 'Trusted Types unions are strings; hidden members');

test(() => {
  const t = new TestThing();
  assert_equals(t.onping, null);
  const f = () => 1;
  t.onping = f;
  assert_equals(t.onping, f);
  t.onping = 5;
  assert_equals(t.onping, null, 'a non-object clears the handler');
  const o = {};
  t.onping = o;
  assert_equals(t.onping, o, '[LegacyTreatNonObjectAsNull] accepts any object');
  t.onping = null;
  assert_equals(t.onping, null);
}, 'event handler attribute');

test(() => {
  const t = new TestThing('n');
  assert_equals(t.mixinValue, 21, 'interface mixin member');
  t.mixinOp();
  assert_equals(t.partialAttr, 'partial:n', 'partial interface member bound to a free function');
  assert_equals(t.partialOp(1), 101);
  assert_equals(t.sharedA, 'A', 'shared mixin fragment, first module');
  assert_equals(t.sharedB, 'B', 'shared mixin fragment, second module');
  assert_false('sharedUnclaimed' in t, 'an unclaimed mixin member is not exposed');
  assert_equals(t.extraEnum('one'), 'two', 'cross-module enum');
  assert_throws_js(TypeError, () => t.extraEnum('three'));
  assert_equals(globalMixinOp(4), 40, 'global mixin member: free function on the ExecutionContext');
  assert_equals(contextUrl, 'file:///gentest/page.html');
}, 'mixins, partials and free functions');

test(() => {
  const c = new TestThing().child;
  assert_equals(c.lenientPresent, 12, 'lenient claim with C++');
  assert_false('lenientMissing' in c, 'lenient claim without C++ is not installed');
}, 'lenient manifest');

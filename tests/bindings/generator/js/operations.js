// Operations (WebIDL section 3.7.7), overload resolution (section 3.6.8), optional and variadic arguments,
// static operations, constants (section 3.7.5), per-member exposure and the manifest's custom/unimplemented.

test(() => {
  const d = Object.getOwnPropertyDescriptor(TestThing.prototype, 'describe');
  assert_equals(typeof d.value, 'function');
  assert_true(d.writable);
  assert_true(d.enumerable);
  assert_true(d.configurable);
  assert_equals(d.value.name, 'describe');
  assert_equals(d.value.length, 1, 'length is the shortest overload\'s required argument count');
  assert_equals(TestThing.prototype.sum.length, 0, 'variadic');
  assert_equals(TestThing.prototype.optionals.length, 0);
  assert_equals(TestThing.prototype.pick.length, 0);
  assert_equals(TestThing.prototype.takeRequired.length, 1);
}, 'operation property descriptors and lengths');

test(() => {
  const t = new TestThing('me');
  assert_equals(t.describe(5), 'long:5');
  assert_equals(t.describe('s'), 'string:s');
  assert_equals(t.describe(t), 'thing:me', 'platform object of the interface');
  assert_equals(t.describe([1, 2, 3]), 'sequence:3', 'iterable object -> sequence');
  assert_equals(t.describe(new Set([1])), 'sequence:1');
  assert_equals(t.describe({baseValue: 9}), 'dict:9', 'other object -> dictionary');
  assert_equals(t.describe(null), 'dict:7', 'null -> dictionary (nullable or dictionary entry)');
  assert_equals(t.describe(undefined), 'dict:7');
  assert_equals(t.describe(true), 'string:true', 'one-argument boolean falls back to the string overload');
  assert_equals(t.describe(1.5), 'long:1');
  assert_equals(t.describe(Symbol.iterator.description), 'string:Symbol.iterator');
}, 'overload resolution with one argument');

test(() => {
  const t = new TestThing();
  assert_equals(t.describe(true, 2), 'bool:true:2');
  assert_equals(t.describe(false, '3'), 'bool:false:3');
  assert_equals(t.describe((x, s) => x * 10, 4), 'callback:40', 'callable -> callback function');
  assert_equals(t.describe(0, 4), 'bool:false:4', 'two arguments: a number converts to the boolean overload');
}, 'overload resolution with two arguments');

test(() => {
  const t = new TestThing();
  assert_equals(t.pick(), 'none');
  assert_equals(t.pick(undefined), 'none');
  assert_equals(t.pick(3), 'n:3');
  assert_equals(t.pick(t, 1), 'thing:1');
  assert_equals(t.pick(null, 2), 'null:2');
  assert_equals(t.pick(undefined, 2), 'null:2');
  assert_throws_js(TypeError, () => t.pick({}, 1), 'a non-platform object for TestThing?');
}, 'overloads with optional and nullable arguments');

test(() => {
  const t = new TestThing();
  assert_equals(t.sum(), 0);
  assert_equals(t.sum(1), 1);
  assert_equals(t.sum(1, 2, 3, '4'), 10);
  assert_throws_js(TypeError, () => t.sum(1, Symbol()));
}, 'variadic operation');

test(() => {
  const t = new TestThing();
  assert_equals(t.optionals(), 'absent|dflt|7');
  assert_equals(t.optionals(undefined, undefined, undefined), 'absent|dflt|7', 'undefined is a missing optional');
  assert_equals(t.optionals(1), '1|dflt|7');
  assert_equals(t.optionals(1, 'b'), '1|b|7');
  assert_equals(t.optionals(1, 'b', {baseValue: 3}), '1|b|3');
  assert_equals(t.optionals(null, null), '0|null|7', 'null is not missing');
}, 'optional arguments and defaults');

test(() => {
  const t = new TestThing();
  let e;
  try {
    t.takeRequired();
  } catch (x) {
    e = x;
  }
  assert_true(e instanceof TypeError);
  assert_equals(e.message, "Failed to execute 'takeRequired' on 'TestThing': 1 argument required, but only 0 present.");
  try {
    t.describe();
  } catch (x) {
    e = x;
  }
  assert_equals(e.message, "Failed to execute 'describe' on 'TestThing': 1 argument required, but only 0 present.");
  try {
    t.clampArg(1);
  } catch (x) {
    e = x;
  }
  assert_equals(e.message, "Failed to execute 'clampArg' on 'TestThing': 2 arguments required, but only 1 present.");
}, 'not enough arguments (Chrome message)');

test(() => {
  const t = new TestThing();
  t.clampArg(300, 7);
  assert_throws_js(TypeError, () => t.clampArg(1, 70000), '[EnforceRange] unsigned short');
  assert_throws_js(TypeError, () => t.clampArg(1, -1));
  let e;
  try {
    t.clampArg(1, NaN);
  } catch (x) {
    e = x;
  }
  assert_true(e.message.startsWith("Failed to execute 'clampArg' on 'TestThing': "), e.message);
}, 'argument conversion errors carry the operation prefix');

test(() => {
  assert_equals(TestThing.staticHello('you'), 'hello you');
  assert_false('staticHello' in new TestThing());
  assert_equals(TestThing.staticHello.length, 1);
}, 'static operation');

test(() => {
  const t = new TestThing();
  const c1 = t.makeChild();
  const c2 = t.makeChild();
  assert_not_equals(c1, c2, '[NewObject]');
  assert_true(c1 instanceof TestChild);
  assert_true(c1 instanceof TestThing);
  assert_true(c1 instanceof TestBase);
  assert_equals(t.self(), t, 'identity is preserved');
}, '[NewObject] and identity');

test(() => {
  assert_equals(TestThing.CONST_A, 1);
  assert_equals(TestThing.prototype.CONST_A, 1);
  assert_equals(new TestThing().CONST_NEG, -5);
  assert_equals(TestThing.CONST_PI, 3.5);
  assert_equals(TestThing.CONST_T, true);
  assert_equals(TestThing.CONST_BIG, 4294967296);
  const d = Object.getOwnPropertyDescriptor(TestThing, 'CONST_A');
  assert_false(d.writable);
  assert_true(d.enumerable);
  assert_false(d.configurable);
  assert_equals(TestFilter.ACCEPT, 1, 'constants of a legacy callback interface object');
  assert_equals(TestFilter.REJECT, 2);
  assert_throws_js(TypeError, () => new TestFilter());
  assert_equals(TestNamespace.ANSWER, 42);
}, 'constants');

test(() => {
  const t = new TestThing();
  assert_false('workerOnly' in t, '[Exposed=DedicatedWorker] member is absent in a Window realm');
  assert_true('secureOnly' in t, '[SecureContext] member is present in a file: document');
  t.secureOnly();
  assert_false('TestWorkerOnly' in globalThis);
  assert_true('TestSecureOnly' in globalThis);
  assert_false('TestIsolatedOnly' in globalThis, '[CrossOriginIsolated] is never exposed');
}, 'exposure sets');

test(() => {
  const t = new TestThing('c');
  assert_throws_dom('NotSupportedError', () => t.unimplementedOp());
  assert_equals(t.customOp(3), 'custom:c:3', 'custom member from the custom/ code');
  t.ceOp();
}, 'unimplemented and custom members, [CEReactions]');

test(() => {
  const t = new TestThing();
  t.mixinOp.call(t);
  assert_throws_js(TypeError, () => t.mixinOp.call({}));
  assert_throws_js(TypeError, () => TestThing.prototype.describe.call(null, 1));
  assert_equals(globalTwice.call(undefined, 2), 4, 'undefined this is the global for [Global] operations');
  assert_equals(globalThis.globalTwice(3), 6);
}, 'operation this checks');

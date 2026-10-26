// Argument and result types (WebIDL section 3.2): enumerations, unions (section 3.2.24 resolution order),
// sequences (iterable protocol), records, any / object, nullable arguments, frozen arrays and buffer sources
// in the three manifest buffer modes (copy, inPlace, transfer).

test(() => {
  const t = new TestThing();
  assert_equals(t.enumArg('red'), 'red');
  assert_equals(t.enumArg('dark-blue'), 'dark-blue');
  assert_equals(t.enumArg(''), '');
  assert_throws_js(TypeError, () => t.enumArg('Red'), 'enumeration values are case-sensitive');
  assert_throws_js(TypeError, () => t.enumArg(undefined));
  let e;
  try {
    t.enumArg('nope');
  } catch (x) {
    e = x;
  }
  assert_equals(e.message,
                "Failed to execute 'enumArg' on 'TestThing': The provided value 'nope' is not a valid enum value of type TestColor.");
  assert_equals(t.enumArg({toString() { return 'green'; }}), 'green', 'ToString first');
}, 'enumeration arguments');

test(() => {
  const t = new TestThing('u');
  assert_equals(t.unionArg(3), 'long:3', 'number -> long');
  assert_equals(t.unionArg('s'), 'string:s', 'string -> DOMString');
  assert_equals(t.unionArg(t), 'thing:u', 'platform object -> interface');
  assert_equals(t.unionArg(['a', 'b']), 'sequence:2', 'iterable -> sequence');
  assert_equals(t.unionArg((x, s) => 5), 'callback:5', 'callable -> callback function');
  assert_equals(t.unionArg(true), 'string:true', 'boolean falls back to the string type');
  assert_equals(t.unionArg({}), 'string:[object Object]', 'a non-iterable object falls back to the string type');
  assert_equals(t.unionArg(null), 'string:null');
}, 'union argument resolution');

test(() => {
  const t = new TestThing();
  assert_equals(t.nullableUnion(null), 'null');
  assert_equals(t.nullableUnion(undefined), 'null');
  assert_equals(t.nullableUnion(4), 'long:4');
  assert_equals(t.nullableUnion('green'), 'color:1', 'string -> enum');
  assert_throws_js(TypeError, () => t.nullableUnion('mauve'));
}, 'nullable union with an enumeration');

test(() => {
  const t = new TestThing();
  assert_equals(t.unionResult(true), 42);
  assert_equals(t.unionResult(false), 'forty-two');
}, 'union result');

test(() => {
  const t = new TestThing();
  assert_equals(t.sum(...[1, 2]), 3);
  assert_equals(t.describe([]), 'sequence:0');
  function* gen() {
    yield 1;
    yield 2;
  }
  assert_equals(t.describe(gen()), 'sequence:2', 'any iterable');
  assert_throws_js(TypeError, () => t.invokeSequenceCallback(5));
  const r = t.sequenceResult();
  assert_true(Array.isArray(r));
  assert_array_equals(r, ['a', 'b']);
  assert_not_equals(t.sequenceResult(), r, 'a new array each time');
  const peer = new TestThing('p');
  t.peer = peer;
  const things = t.thingsResult();
  assert_equals(things[0], t);
  assert_equals(things[1], peer);
}, 'sequences');

test(() => {
  const t = new TestThing();
  const f = t.frozenResult();
  assert_array_equals(f, [1, 2, 3]);
  assert_true(Object.isFrozen(f), 'FrozenArray results are frozen');
}, 'frozen array result');

test(() => {
  const t = new TestThing();
  const r = t.recordArg({a: 1, b: '2'});
  assert_array_equals(Object.keys(r), ['a!', 'b!']);
  assert_equals(r['a!'], 2);
  assert_equals(r['b!'], 4);
  const order = [];
  const p = new Proxy({x: 1, y: 2}, {
    ownKeys(target) {
      order.push('ownKeys');
      return Reflect.ownKeys(target);
    },
    getOwnPropertyDescriptor(target, k) {
      order.push('gopd:' + String(k));
      return Reflect.getOwnPropertyDescriptor(target, k);
    },
    get(target, k) {
      order.push('get:' + String(k));
      return Reflect.get(target, k);
    }
  });
  t.recordArg(p);
  assert_array_equals(order, ['ownKeys', 'gopd:x', 'get:x', 'gopd:y', 'get:y'], 'record conversion order');
  assert_throws_js(TypeError, () => t.recordArg(5));
  assert_throws_js(TypeError, () => t.recordArg({a: Symbol()}));
  const u = t.usvRecord({'\uD800': 'v'});
  assert_array_equals(Object.keys(u), ['�'], 'USVString keys are made well-formed');
  const s = {};
  s[Symbol('k')] = 1;
  assert_throws_js(TypeError, () => t.recordArg(s), 'an enumerable symbol key throws in ToString (section 3.2.19 step 4.2.2)');
}, 'records');

test(() => {
  const t = new TestThing();
  const o = {};
  assert_equals(t.echoAny(o), o);
  assert_equals(t.echoAny(undefined), undefined);
  assert_equals(t.echoAny(null), null);
  assert_true(Number.isNaN(t.echoAny(NaN)));
  assert_equals(t.echoAny('s'), 's');
  assert_equals(t.echoObject(o), o);
  assert_throws_js(TypeError, () => t.echoObject(1));
  assert_throws_js(TypeError, () => t.echoObject(null));
}, 'any and object');

test(() => {
  const t = new TestThing('n');
  assert_equals(t.nullableArgs(null, null, null), 'null,null,null');
  assert_equals(t.nullableArgs(undefined, undefined, undefined), 'null,null,null');
  assert_equals(t.nullableArgs('s', t, 3), 's,n,3');
  assert_throws_js(TypeError, () => t.nullableArgs('s', 5, 3));
}, 'nullable arguments');

test(() => {
  const t = new TestThing();
  const src = new Uint8Array([1, 2, 3]);
  const copy = t.copyBytes(src);
  assert_true(copy instanceof ArrayBuffer);
  assert_array_equals(new Uint8Array(copy), [1, 2, 3]);
  src[0] = 9;
  assert_equals(new Uint8Array(copy)[0], 1, 'copy mode copies');
  assert_array_equals(new Uint8Array(t.copyBytes(new Uint16Array([0x0102]).buffer)), [2, 1]);
  assert_array_equals(new Uint8Array(t.copyBytes(new DataView(new Uint8Array([7, 8, 9]).buffer, 1))), [8, 9]);
  assert_throws_js(TypeError, () => t.copyBytes([1, 2]));
  assert_throws_js(TypeError, () => t.copyBytes('x'));
}, 'BufferSource, copy mode');

test(() => {
  const t = new TestThing();
  const view = new Uint8Array(4);
  assert_equals(t.fillBytes(view, 7), undefined);
  assert_array_equals(view, [7, 7, 7, 7], 'inPlace mode writes into the caller\'s view');
  const sub = new Uint8Array(new ArrayBuffer(8), 2, 3);
  t.fillBytes(sub, 1);
  assert_array_equals(new Uint8Array(sub.buffer), [0, 0, 1, 1, 1, 0, 0, 0], 'only the view\'s bytes');
  assert_throws_js(TypeError, () => t.fillBytes(new ArrayBuffer(2), 1), 'ArrayBufferView excludes ArrayBuffer');
  const r = t.reverseView(new Uint8Array([1, 2, 3]));
  assert_true(ArrayBuffer.isView(r));
  assert_array_equals(Array.from(new Uint8Array(r.buffer)), [3, 2, 1]);
}, 'ArrayBufferView, inPlace mode, and a view result');

test(() => {
  const t = new TestThing();
  const b = new ArrayBuffer(5);
  assert_equals(t.detach(b), 5);
  assert_equals(b.byteLength, 0, 'transfer mode detaches the buffer');
  assert_throws_js(TypeError, () => t.detach(new Uint8Array(2)), 'ArrayBuffer only');
}, 'ArrayBuffer, transfer mode');

test(() => {
  const t = new TestThing();
  t.cssText = 5;
  assert_equals(t.cssText, '5', 'CSSOMString converts like DOMString');
  t.cssText = null;
  assert_equals(t.cssText, '', 'extended attributes on a CSSOMString type are kept');
  const r = t.roundTrip({inner: {cssNote: {toString() { return 'c'; }}}});
  assert_equals(r.inner.cssNote, 'c', 'CSSOMString dictionary member');
  assert_false('cssNote' in t.roundTrip({}).inner, 'an absent CSSOMString member stays absent');
}, 'CSSOMString is DOMString');

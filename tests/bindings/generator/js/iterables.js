// Iterable declarations (WebIDL sections 3.7.9-3.7.12) over the js.md section 5 C++ contracts: value
// iterators (%Array.prototype% functions over an indexed getter), pair iterators, setlike, readonly setlike,
// maplike and async iterables. Every next() re-reads the live C++ object.

test(() => {
  const list = new TestList();
  const a = new TestThing('a'), b = new TestThing('b');
  list.append(a);
  list.append(b);
  assert_equals(TestList.prototype[Symbol.iterator], Array.prototype.values, '@@iterator is %Array.prototype.values%');
  assert_equals(TestList.prototype.entries, Array.prototype.entries);
  assert_equals(TestList.prototype.keys, Array.prototype.keys);
  assert_equals(TestList.prototype.forEach, Array.prototype.forEach);
  assert_array_equals([...list], [a, b]);
  assert_array_equals([...list.keys()], [0, 1]);
  const e = [...list.entries()];
  assert_equals(e[1][0], 1);
  assert_equals(e[1][1], b);
  const seen = [];
  list.forEach((v, i, o) => seen.push([v, i, o]));
  assert_equals(seen.length, 2);
  assert_equals(seen[0][2], list);
}, 'value iterable');

test(() => {
  const list = new TestList();
  list.append(new TestThing('a'));
  const it = list.values();
  assert_equals(it.next().value.name, 'a');
  list.append(new TestThing('b'));
  assert_equals(it.next().value.name, 'b', 'an element appended during iteration is seen');
  list.removeLast();
  list.removeLast();
  list.append(new TestThing('c'));
  assert_true(it.next().done, 'the re-read length ends the iteration');
}, 'value iterator re-reads the live object');

test(() => {
  const p = new TestPairs();
  p.set('x', 1);
  p.set('y', 2);
  assert_array_equals([...p.keys()], ['x', 'y']);
  assert_array_equals([...p.values()], [1, 2]);
  const entries = [...p];
  assert_equals(entries.length, 2);
  assert_array_equals(entries[0], ['x', 1]);
  assert_equals(TestPairs.prototype[Symbol.iterator], TestPairs.prototype.entries, '@@iterator is entries');
  const seen = [];
  p.forEach(function (v, k, o) {
    seen.push(k + '=' + v + ':' + (o === p) + ':' + (this === undefined ? 'u' : this.tag));
  }, {tag: 'T'});
  assert_array_equals(seen, ['x=1:true:T', 'y=2:true:T']);
  assert_throws_js(TypeError, () => p.forEach(5));
  assert_equals(TestPairs.prototype.forEach.length, 1);
}, 'pair iterable');

test(() => {
  const p = new TestPairs();
  p.set('a', 1);
  const it = p.entries();
  const proto = Object.getPrototypeOf(it);
  assert_equals(Object.prototype.toString.call(it), '[object TestPairs Iterator]');
  assert_equals(Object.getPrototypeOf(proto), Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]())),
                'the iterator prototype inherits from %IteratorPrototype%');
  assert_equals(Object.getPrototypeOf(new TestPairs().keys()), proto, 'one prototype per interface');
  assert_array_equals(it.next().value, ['a', 1]);
  p.set('b', 2);
  assert_array_equals(it.next().value, ['b', 2], 'a pair added during iteration is seen');
  assert_true(it.next().done);
  p.set('c', 3);
  assert_array_equals(it.next().value, ['c', 3], 'next() compares the index with the live length every time (section 3.7.10.2 step 10)');
  assert_throws_js(TypeError, () => proto.next.call({}));
}, 'pair iterator objects');

test(() => {
  const s = new TestSet();
  assert_equals(s.size, 0);
  assert_equals(s.add('a'), s, 'add returns this');
  s.add('b').add('a');
  assert_equals(s.size, 2);
  assert_true(s.has('a'));
  assert_false(s.has('z'));
  assert_true(s.delete('a'));
  assert_false(s.delete('a'));
  s.add(3);
  assert_array_equals([...s], ['b', '3'], 'values convert to DOMString');
  assert_array_equals([...s.keys()], ['b', '3']);
  assert_array_equals([...s.entries()][0], ['b', 'b']);
  assert_equals(TestSet.prototype[Symbol.iterator], TestSet.prototype.values);
  assert_equals(TestSet.prototype.keys, TestSet.prototype.values);
  const seen = [];
  s.forEach((v, k, o) => seen.push(v + k + (o === s)));
  assert_array_equals(seen, ['bbtrue', '33true']);
  s.clear();
  assert_equals(s.size, 0);
  const it = s.values();
  s.add('late');
  assert_equals(it.next().value, 'late', 'live');
  const d = Object.getOwnPropertyDescriptor(TestSet.prototype, 'size');
  assert_equals(typeof d.get, 'function');
  assert_throws_js(TypeError, () => d.get.call({}));
}, 'setlike');

test(() => {
  const r = new TestReadonlySet();
  assert_equals(r.size, 3);
  assert_true(r.has(2));
  assert_true(r.has('2'), 'the argument converts to long');
  assert_array_equals([...r], [1, 2, 3]);
  assert_false('add' in r);
  assert_false('delete' in r);
  assert_false('clear' in r);
}, 'readonly setlike');

test(() => {
  const m = new TestMap();
  assert_equals(m.set('a', 1), m, 'set returns this');
  m.set('b', '2');
  assert_equals(m.size, 2);
  assert_equals(m.get('a'), 1);
  assert_equals(m.get('b'), 2);
  assert_equals(m.get('z'), undefined);
  assert_true(m.has('a'));
  assert_false(m.has('z'));
  assert_array_equals([...m.keys()], ['a', 'b']);
  assert_array_equals([...m.values()], [1, 2]);
  assert_array_equals([...m][1], ['b', 2]);
  assert_equals(TestMap.prototype[Symbol.iterator], TestMap.prototype.entries);
  const seen = [];
  m.forEach((v, k, o) => seen.push(k + v + (o === m)));
  assert_array_equals(seen, ['a1true', 'b2true']);
  assert_true(m.delete('a'));
  assert_false(m.delete('a'));
  assert_throws_js(TypeError, () => m.set('c', Symbol()));
  m.clear();
  assert_equals(m.size, 0);
}, 'maplike');

promise_test(async () => {
  const s = new TestStream();
  const out = [];
  for await (const v of s) out.push(v);
  assert_array_equals(out, [1, 2, 3], 'default options (limit 3)');
  const out2 = [];
  for await (const v of s.values({limit: 2})) out2.push(v);
  assert_array_equals(out2, [1, 2]);
  assert_equals(TestStream.prototype[Symbol.asyncIterator], TestStream.prototype.values);
  const it = s.values({limit: 5});
  assert_equals(Object.prototype.toString.call(it), '[object TestStream AsyncIterator]');
  const first = await it.next();
  assert_equals(first.value, 1);
  assert_false(first.done);
  const ret = await it.return('r');
  assert_true(ret.done);
  assert_equals(ret.value, 'r');
  const after = await it.next();
  assert_true(after.done, 'return() ends the iteration');
  assert_throws_js(RangeError, () => s.values({limit: -1}), 'initialization errors throw from values()');
}, 'async iterable');

promise_test(async () => {
  const it = new TestStream().values({limit: 2});
  const [a, b, c] = await Promise.all([it.next(), it.next(), it.next()]);
  assert_equals(a.value, 1);
  assert_equals(b.value, 2);
  assert_true(c.done, 'concurrent next() calls are chained (the ongoing promise)');
}, 'async iterator next() chaining');

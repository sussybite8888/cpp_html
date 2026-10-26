// Wrapper identity and lifetime as the generated code drives them (js.md section 4): one wrapper per object
// reached through any path with the most-derived prototype, expandos surviving GC while the C++ object is
// reachable, [SameObject] slots, and DOM trees bound from the real dom::Node classes.

test(() => {
  const t = new TestThing('id');
  t.expando = {deep: 1};
  t.peer = new TestThing('p');
  t.peer.mark = 'peer-mark';
  collectGarbage();
  assert_equals(t.peer.mark, 'peer-mark', 'the peer wrapper (reported by traceJS) kept its expando');
  assert_equals(t.self(), t);
  assert_equals(t.expando.deep, 1);
}, 'expandos survive a GC while the object is reachable');

test(() => {
  const t = new TestThing();
  const c = t.child;
  c.tag = 'sameobject';
  collectGarbage();
  assert_equals(t.child, c);
  assert_equals(t.child.tag, 'sameobject');
}, '[SameObject] cache survives a GC');

test(() => {
  const a = makeElement('div', false);
  const b = makeElement('span', false);
  a.appendChild(b);
  assert_equals(b.parentNode, a);
  assert_equals(a.firstChild, b, 'the same wrapper through two paths');
  b.mark = 'm';
  collectGarbage();
  assert_equals(a.firstChild.mark, 'm', 'a child wrapper is kept by its tree');
  assert_class_string(a.firstChild, 'Element');
  assert_throws_js(TypeError, () => a.appendChild({}), 'Node argument');
  assert_throws_dom('HierarchyRequestError', () => b.appendChild(a), 'DOM exceptions from the real dom classes');
}, 'dom::Node bindings');

test(() => {
  let list = new TestList();
  for (let i = 0; i < 50; i++) list.append(new TestThing('n' + i));
  list = null;
  collectGarbage();
  for (let i = 0; i < 200; i++) new TestThing('garbage');
  collectGarbage();
}, 'garbage wrappers are collected (the runner checks zero live objects at teardown)');

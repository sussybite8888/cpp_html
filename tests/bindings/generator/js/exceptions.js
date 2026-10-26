// Exceptions: ExceptionState kinds thrown as DOMException / TypeError / RangeError (js.md section 5), the
// DOMException interface bound from the real js::DOMException class, constructor exceptions and
// Chrome's message prefixes.

test(() => {
  const t = new TestThing();
  for (const [name, code] of [['IndexSizeError', 1], ['NotFoundError', 8], ['InvalidStateError', 11],
                              ['SyntaxError', 12], ['DataCloneError', 25]]) {
    let e;
    try {
      t.throwDOM(name);
    } catch (x) {
      e = x;
    }
    assert_true(e instanceof DOMException, name);
    assert_equals(e.name, name);
    assert_equals(e.code, code);
    assert_equals(e.message, "Failed to execute 'throwDOM' on 'TestThing': thrown " + name);
    assert_equals(Object.getPrototypeOf(e), DOMException.prototype);
  }
  assert_throws_dom('NotFoundError', () => t.throwDOM('Nonsense'));
}, 'DOMException from an ExceptionState');

test(() => {
  const t = new TestThing();
  let e;
  try {
    t.throwType('bad type');
  } catch (x) {
    e = x;
  }
  assert_equals(Object.getPrototypeOf(e), TypeError.prototype);
  assert_equals(e.message, "Failed to execute 'throwType' on 'TestThing': bad type");
  assert_throws_js(RangeError, () => t.throwRange());
}, 'simple exceptions');

test(() => {
  const e = new DOMException('m', 'NotFoundError');
  assert_equals(e.name, 'NotFoundError');
  assert_equals(e.message, 'm');
  assert_equals(e.code, 8);
  const d = new DOMException();
  assert_equals(d.name, 'Error');
  assert_equals(d.message, '');
  assert_equals(new DOMException('m', 'CustomName').code, 0, 'a name without a legacy code');
  assert_equals(DOMException.NOT_FOUND_ERR, 8);
  assert_equals(e.INVALID_STATE_ERR, 11);
  assert_throws_js(TypeError, () => DOMException('x'), 'constructors need new');
}, 'the DOMException interface');

test(() => {
  assert_throws_dom('SyntaxError', () => new TestThing('throw'), 'a constructor exception');
  let e;
  try {
    new TestThing('throw');
  } catch (x) {
    e = x;
  }
  assert_equals(e.message, "Failed to construct 'TestThing': bad name");
}, 'constructor exceptions');

test(() => {
  const t = new TestThing();
  const getter = Object.getOwnPropertyDescriptor(TestThing.prototype, 'strictRatio').set;
  let e;
  try {
    getter.call(t, NaN);
  } catch (x) {
    e = x;
  }
  assert_equals(e.message, "Failed to set the 'strictRatio' property on 'TestThing': The provided double value is non-finite.");
}, 'setter message prefix');

test(() => {
  const t = new TestThing();
  const err = new Error('from js');
  assert_throws_exactly(err, () => t.invokeRethrowing(() => { throw err; }), 'the same exception object');
}, 'a JS exception propagates unchanged');

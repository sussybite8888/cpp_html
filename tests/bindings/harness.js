// tests/bindings/harness.js: the testharness.js-compatible subset of docs/design/js.md §10, injected by
// `html_render --script-test <file.js>` (src/browser/script_test.cpp) before the test file runs after the load
// event. Seeded by w0-webapi-browser; completed by bindings-generator.
//
// API: test(fn, name) / test(name, fn), promise_test(fn, name), async_test(fn?, name?) returning a Test with
// step/step_func/step_func_done/step_timeout/unreached_func/add_cleanup/done; assert_true, assert_false,
// assert_equals, assert_not_equals, assert_array_equals, assert_throws_dom, assert_throws_js, assert_unreached,
// setup, done; and (bindings-generator) assert_throws_exactly, assert_approx_equals, assert_array_approx_equals,
// assert_less_than(_equal), assert_greater_than(_equal), assert_between_exclusive/inclusive, assert_in_array,
// assert_regexp_match, assert_class_string, assert_own_property, assert_not_own_property, assert_inherits,
// assert_idl_attribute, assert_readonly, assert_object_equals, assert_implements(_optional),
// promise_rejects_js / _dom / _exactly, format_value, step_timeout, generate_tests, add_completion_callback,
// test_skip_until (expected failures, reported as SKIP).
// Results: html_render reads __cppHtmlHarness.report() and prints one "PASS <name>" or "FAIL <name>: <message>"
// line per test ("SKIP <name> (until <owner>)" for test_skip_until); it exits 1 on any FAIL or when no test ran.
(function (global) {
  'use strict';

  var TEST_TIMEOUT_MS = 10000;  // per async/promise test, in (virtual) loop time
  var tests = [];
  var promiseQueue = [];
  var promiseRunning = false;
  var fileLoaded = false;
  var harnessErrors = [];

  function AssertionError(message) {
    this.message = message;
  }
  AssertionError.prototype = Object.create(Error.prototype);
  AssertionError.prototype.name = 'AssertionError';
  AssertionError.prototype.constructor = AssertionError;

  function format(value) {
    if (value === null) return 'null';
    if (value === undefined) return 'undefined';
    if (typeof value === 'string') return JSON.stringify(value);
    if (typeof value === 'number') return Object.is(value, -0) ? '-0' : String(value);
    if (typeof value === 'bigint') return String(value) + 'n';
    if (typeof value === 'symbol') return value.toString();
    if (Array.isArray(value)) return '[' + value.map(format).join(', ') + ']';
    try {
      return Object.prototype.toString.call(value) === '[object Object]' ? JSON.stringify(value) : String(value);
    } catch (e) {
      return Object.prototype.toString.call(value);
    }
  }

  function fail(description, message) {
    throw new AssertionError((description ? description + ': ' : '') + message);
  }
  function check(condition, description, message) {
    if (!condition) fail(description, message);
  }
  // testharness.js same_value: SameValue, so NaN equals NaN and +0 differs from -0.
  function sameValue(a, b) {
    return Object.is(a, b);
  }

  // --- tests -------------------------------------------------------------------------------------------------

  function Test(name, kind) {
    this.name = String(name);
    this.kind = kind;
    this.status = 'pending';
    this.message = '';
    this.cleanups = [];
    this.timer = null;
    tests.push(this);
  }
  Test.prototype.finish = function (status, message) {
    if (this.status !== 'pending') return;
    this.status = status;
    this.message = message || '';
    if (this.timer !== null && typeof clearTimeout === 'function') clearTimeout(this.timer);
    this.timer = null;
    for (var i = 0; i < this.cleanups.length; i++) {
      try {
        this.cleanups[i]();
      } catch (e) {
        harnessErrors.push('cleanup of "' + this.name + '" threw: ' + describe(e));
      }
    }
    this.cleanups = [];
  };
  Test.prototype.fail = function (e) {
    this.finish('fail', describe(e));
  };
  Test.prototype.done = function () {
    this.finish('pass');
  };
  Test.prototype.step = function (fn, thisObj) {
    if (this.status !== 'pending') return undefined;
    var args = Array.prototype.slice.call(arguments, 2);
    try {
      return fn.apply(thisObj === undefined ? this : thisObj, args);
    } catch (e) {
      this.fail(e);
      return undefined;
    }
  };
  Test.prototype.step_func = function (fn, thisObj) {
    var t = this;
    return function () {
      return t.step.apply(t, [fn, thisObj === undefined ? this : thisObj].concat(Array.prototype.slice.call(arguments)));
    };
  };
  Test.prototype.step_func_done = function (fn, thisObj) {
    var t = this;
    return function () {
      if (fn) t.step.apply(t, [fn, thisObj === undefined ? this : thisObj].concat(Array.prototype.slice.call(arguments)));
      t.done();
    };
  };
  Test.prototype.unreached_func = function (description) {
    var t = this;
    return function () {
      t.step(function () {
        fail(description, 'reached unreachable code');
      });
    };
  };
  Test.prototype.step_timeout = function (fn, ms) {
    var t = this;
    var args = Array.prototype.slice.call(arguments, 2);
    return setTimeout(function () {
      t.step.apply(t, [fn, t].concat(args));
    }, ms);
  };
  Test.prototype.add_cleanup = function (fn) {
    this.cleanups.push(fn);
  };
  Test.prototype.armTimeout = function () {
    var t = this;
    if (typeof setTimeout === 'function')
      this.timer = setTimeout(function () {
        t.timer = null;
        t.finish('fail', 'TIMEOUT');
      }, TEST_TIMEOUT_MS);
  };

  function describe(e) {
    if (e instanceof AssertionError) return e.message;
    if (e && typeof e === 'object' && 'name' in e && 'message' in e) return e.name + ': ' + e.message;
    return 'threw ' + format(e);
  }

  function nameAndFn(a, b, fallback) {
    if (typeof a === 'function') return {fn: a, name: b === undefined ? fallback : b};
    return {fn: b, name: a === undefined ? fallback : a};
  }

  global.test = function (a, b) {
    var p = nameAndFn(a, b, 'test ' + (tests.length + 1));
    var t = new Test(p.name, 'sync');
    t.step(p.fn, t, t);
    if (t.status === 'pending') t.done();
    return t;
  };

  // test_skip_until(owner, fn, name): the JS form of TEST_SKIP_UNTIL (tests/framework/test.h) for an expected
  // failure whose fix belongs to package `owner`. The body still runs; the test reports SKIP and counts as a pass,
  // and says so when the body has started passing (time to remove the skip).
  global.test_skip_until = function (owner, a, b) {
    var p = nameAndFn(a, b, 'test ' + (tests.length + 1));
    var t = new Test(p.name, 'sync');
    t.step(p.fn, t, t);
    var passes = t.status === 'pending' || t.status === 'pass';
    t.status = 'skip';
    t.message = 'until ' + owner + (passes ? ', but it passes now: remove the skip' : '');
    return t;
  };

  global.async_test = function (a, b) {
    var p = typeof a === 'string' || (a === undefined && b === undefined) ? {fn: null, name: a} : nameAndFn(a, b);
    var t = new Test(p.name === undefined ? 'async test ' + (tests.length + 1) : p.name, 'async');
    t.armTimeout();
    if (p.fn) t.step(p.fn, t, t);
    return t;
  };

  // Promise tests run one after another, in registration order (testharness.js).
  function runNextPromiseTest() {
    if (promiseRunning || promiseQueue.length === 0) return;
    promiseRunning = true;
    var entry = promiseQueue.shift();
    var t = entry.test;
    t.armTimeout();
    var settled = false;
    function next() {
      if (settled) return;
      settled = true;
      promiseRunning = false;
      runNextPromiseTest();
    }
    var result;
    try {
      result = entry.fn.call(t, t);
    } catch (e) {
      t.fail(e);
      next();
      return;
    }
    if (!result || typeof result.then !== 'function') {
      t.finish('fail', 'promise_test: test body must return a promise (got ' + format(result) + ')');
      next();
      return;
    }
    result.then(function () {
      t.done();
      next();
    }, function (e) {
      t.fail(e);
      next();
    });
  }

  global.promise_test = function (a, b) {
    var p = nameAndFn(a, b, 'promise test ' + (tests.length + 1));
    promiseQueue.push({test: new Test(p.name, 'promise'), fn: p.fn});
    Promise.resolve().then(runNextPromiseTest);
  };

  // setup([fn], properties): of testharness.js's properties only allow_uncaught_exception is honoured.
  var allowUncaught = false;
  global.setup = function (a, b) {
    var properties = typeof a === 'function' ? b : a;
    if (typeof a === 'function') a();
    if (properties && properties.allow_uncaught_exception) allowUncaught = true;
  };
  global.done = function () {};

  // --- assertions --------------------------------------------------------------------------------------------

  global.assert_true = function (actual, description) {
    check(actual === true, description, 'expected true got ' + format(actual));
  };
  global.assert_false = function (actual, description) {
    check(actual === false, description, 'expected false got ' + format(actual));
  };
  global.assert_equals = function (actual, expected, description) {
    check(typeof actual === typeof expected, description,
          'expected (' + typeof expected + ') ' + format(expected) + ' but got (' + typeof actual + ') ' + format(actual));
    check(sameValue(actual, expected), description, 'expected ' + format(expected) + ' but got ' + format(actual));
  };
  global.assert_not_equals = function (actual, expected, description) {
    check(!sameValue(actual, expected), description, 'got disallowed value ' + format(actual));
  };
  global.assert_array_equals = function (actual, expected, description) {
    check(actual !== null && typeof actual === 'object' && 'length' in actual, description,
          'value is ' + format(actual) + ', expected array');
    check(actual.length === expected.length, description,
          'lengths differ, expected array ' + format(expected) + ' length ' + expected.length + ', got ' +
              format(actual) + ' length ' + actual.length);
    for (var i = 0; i < expected.length; i++)
      check(sameValue(actual[i], expected[i]), description,
            'expected property ' + i + ' to be ' + format(expected[i]) + ' but got ' + format(actual[i]) +
                ' (expected array ' + format(expected) + ' got ' + format(actual) + ')');
  };
  global.assert_unreached = function (description) {
    fail(description, 'reached unreachable code');
  };

  // WebIDL legacy codes of the DOMException names (testharness.js assert_throws_dom accepts either).
  var DOM_CODES = {
    IndexSizeError: 1, HierarchyRequestError: 3, WrongDocumentError: 4, InvalidCharacterError: 5,
    NoModificationAllowedError: 7, NotFoundError: 8, NotSupportedError: 9, InUseAttributeError: 10,
    InvalidStateError: 11, SyntaxError: 12, InvalidModificationError: 13, NamespaceError: 14,
    InvalidAccessError: 15, TypeMismatchError: 17, SecurityError: 18, NetworkError: 19, AbortError: 20,
    URLMismatchError: 21, QuotaExceededError: 22, TimeoutError: 23, InvalidNodeTypeError: 24, DataCloneError: 25
  };
  function checkDOMException(e, type, description) {
    var name = typeof type === 'number' ? null : String(type);
    if (typeof type === 'number') {
      for (var k in DOM_CODES) if (DOM_CODES[k] === type) name = k;
    }
    check(e !== null && typeof e === 'object', description, 'threw ' + format(e) + ' instead of a DOMException');
    if (typeof DOMException === 'function')
      check(e instanceof DOMException, description, 'threw ' + describe(e) + ' instead of a DOMException');
    check(e.name === name, description, 'threw ' + describe(e) + ', expected ' + name);
    if (name in DOM_CODES) check(e.code === DOM_CODES[name], description, 'DOMException code ' + e.code + ', expected ' + DOM_CODES[name]);
  }
  global.assert_throws_dom = function (type, fn, description) {
    if (typeof fn !== 'function' && typeof description === 'function') {  // (type, constructor, fn, description)
      var f = description;
      description = arguments[3];
      fn = f;
    }
    try {
      fn();
    } catch (e) {
      checkDOMException(e, type, description);
      return;
    }
    fail(description, 'did not throw (expected ' + type + ')');
  };
  global.assert_throws_js = function (constructor, fn, description) {
    try {
      fn();
    } catch (e) {
      check(e instanceof constructor, description,
            'threw ' + describe(e) + ' instead of ' + (constructor && constructor.name));
      return;
    }
    fail(description, 'did not throw (expected ' + (constructor && constructor.name) + ')');
  };
  global.assert_throws_exactly = function (exception, fn, description) {
    try {
      fn();
    } catch (e) {
      check(sameValue(e, exception), description, 'threw ' + format(e) + ' but we expected it to throw ' + format(exception));
      return;
    }
    fail(description, 'did not throw (expected ' + format(exception) + ')');
  };

  // --- the rest of testharness.js's assertions (bindings-generator) ------------------------------------------

  function checkNumber(value, description, what) {
    check(typeof value === 'number', description, what + ' ' + format(value) + ' is not a number');
  }
  global.assert_approx_equals = function (actual, expected, epsilon, description) {
    checkNumber(actual, description, 'value');
    check(actual === expected || Math.abs(actual - expected) <= epsilon, description,
          'expected ' + format(expected) + ' +/- ' + format(epsilon) + ' but got ' + format(actual));
  };
  global.assert_array_approx_equals = function (actual, expected, epsilon, description) {
    check(actual !== null && typeof actual === 'object' && 'length' in actual, description,
          'value is ' + format(actual) + ', expected array');
    check(actual.length === expected.length, description, 'lengths differ, expected ' + expected.length + ' got ' + actual.length);
    for (var i = 0; i < expected.length; i++)
      check(typeof actual[i] === 'number' && Math.abs(actual[i] - expected[i]) <= epsilon, description,
            'expected property ' + i + ' to be ' + format(expected[i]) + ' +/- ' + format(epsilon) + ' but got ' + format(actual[i]));
  };
  function comparison(name, test, words) {
    global[name] = function (actual, expected, description) {
      checkNumber(actual, description, 'value');
      check(test(actual, expected), description, 'expected a number ' + words + ' ' + format(expected) + ' but got ' + format(actual));
    };
  }
  comparison('assert_less_than', function (a, e) { return a < e; }, 'less than');
  comparison('assert_greater_than', function (a, e) { return a > e; }, 'greater than');
  comparison('assert_less_than_equal', function (a, e) { return a <= e; }, 'less than or equal to');
  comparison('assert_greater_than_equal', function (a, e) { return a >= e; }, 'greater than or equal to');
  global.assert_between_exclusive = function (actual, lower, upper, description) {
    checkNumber(actual, description, 'value');
    check(actual > lower && actual < upper, description,
          'expected a number greater than ' + format(lower) + ' and less than ' + format(upper) + ' but got ' + format(actual));
  };
  global.assert_between_inclusive = function (actual, lower, upper, description) {
    checkNumber(actual, description, 'value');
    check(actual >= lower && actual <= upper, description,
          'expected a number between ' + format(lower) + ' and ' + format(upper) + ' but got ' + format(actual));
  };
  global.assert_in_array = function (actual, expected, description) {
    check(expected.indexOf(actual) !== -1, description, 'value ' + format(actual) + ' not in array ' + format(expected));
  };
  global.assert_regexp_match = function (actual, expected, description) {
    check(expected.test(actual), description, 'expected ' + format(actual) + ' to match ' + String(expected));
  };
  global.assert_class_string = function (object, classString, description) {
    var actual = Object.prototype.toString.call(object);
    var expected = '[object ' + classString + ']';
    check(actual === expected, description, 'expected ' + format(expected) + ' but got ' + format(actual));
  };
  global.assert_own_property = function (object, name, description) {
    check(Object.prototype.hasOwnProperty.call(object, name), description, 'expected property ' + format(name) + ' missing');
  };
  global.assert_not_own_property = function (object, name, description) {
    check(!Object.prototype.hasOwnProperty.call(object, name), description, 'unexpected property ' + format(name) + ' is found on object');
  };
  global.assert_inherits = function (object, name, description) {
    check(typeof object === 'object' || typeof object === 'function', description, 'provided value is not an object');
    check(!Object.prototype.hasOwnProperty.call(object, name), description,
          'property ' + format(name) + ' found on object expected in prototype chain');
    check(name in object, description, 'property ' + format(name) + ' not found in prototype chain');
  };
  global.assert_idl_attribute = global.assert_inherits;
  global.assert_readonly = function (object, name, description) {
    var initial = object[name];
    try {
      object[name] = initial + 'a';
      check(sameValue(object[name], initial), description, 'changing property ' + format(name) + ' succeeded');
    } finally {
      try {
        object[name] = initial;
      } catch (e) {
      }
    }
  };
  function objectEquals(actual, expected, stack) {
    if (sameValue(actual, expected)) return true;
    if (typeof actual !== 'object' || typeof expected !== 'object' || actual === null || expected === null) return false;
    if (stack.indexOf(actual) !== -1) return true;
    stack.push(actual);
    var ka = Object.keys(actual), ke = Object.keys(expected);
    if (ka.length !== ke.length) return false;
    for (var i = 0; i < ke.length; i++) {
      if (!Object.prototype.hasOwnProperty.call(actual, ke[i])) return false;
      if (!objectEquals(actual[ke[i]], expected[ke[i]], stack)) return false;
    }
    stack.pop();
    return true;
  }
  global.assert_object_equals = function (actual, expected, description) {
    check(objectEquals(actual, expected, []), description, 'expected ' + format(expected) + ' but got ' + format(actual));
  };
  global.assert_implements = function (condition, description) {
    check(!!condition, description, 'feature not implemented');
  };
  global.assert_implements_optional = global.assert_implements;

  // promise_rejects_*: the returned promise fulfils when `promise` rejects as expected.
  function rejects(test, promise, description, verify) {
    return Promise.resolve(promise).then(function () {
      fail(description, 'promise was fulfilled, expected a rejection');
    }, function (e) {
      verify(e);
    });
  }
  global.promise_rejects_js = function (test, constructor, promise, description) {
    return rejects(test, promise, description, function (e) {
      check(e instanceof constructor, description, 'rejected with ' + describe(e) + ' instead of ' + (constructor && constructor.name));
    });
  };
  global.promise_rejects_dom = function (test, type, promise, description) {
    if (typeof promise === 'function' || (promise && typeof promise.then !== 'function' && arguments.length > 4)) {
      promise = arguments[3];  // (test, type, constructor, promise, description)
      description = arguments[4];
    }
    return rejects(test, promise, description, function (e) {
      checkDOMException(e, type, description);
    });
  };
  global.promise_rejects_exactly = function (test, exception, promise, description) {
    return rejects(test, promise, description, function (e) {
      check(sameValue(e, exception), description, 'rejected with ' + format(e) + ' but expected ' + format(exception));
    });
  };

  global.format_value = format;
  global.step_timeout = function (fn, ms) {
    var args = Array.prototype.slice.call(arguments, 2);
    return setTimeout(function () {
      fn.apply(null, args);
    }, ms);
  };
  // generate_tests(fn, [[name, args...], ...]): one sync test per entry.
  global.generate_tests = function (fn, cases) {
    for (var i = 0; i < cases.length; i++) {
      (function (entry) {
        global.test(function () {
          fn.apply(this, entry.slice(1));
        }, entry[0]);
      })(cases[i]);
    }
  };
  var completionCallbacks = [];
  global.add_completion_callback = function (fn) {
    completionCallbacks.push(fn);
  };

  // Uncaught errors in callbacks (window `error` events) are harness errors, as in testharness.js.
  if (typeof global.addEventListener === 'function') {
    global.addEventListener('error', function (event) {
      if (allowUncaught) return;
      // A handled error is no harness error: window.onerror returning true or a listener calling preventDefault() cancels
      // the event (HTML §8.1.4.6), and those run after this listener, so the decision waits for the end of the dispatch.
      var message = 'uncaught ' + (event && event.message ? event.message : 'error');
      Promise.resolve().then(function () {
        if (!event.defaultPrevented) harnessErrors.push(message);
      });
    });
  }

  // --- the html_render side ----------------------------------------------------------------------------------

  global.__cppHtmlHarness = {
    fileLoaded: function () {
      fileLoaded = true;
    },
    uncaughtException: function (message) {
      if (!allowUncaught) harnessErrors.push(message);
    },
    isComplete: function () {
      if (!fileLoaded || promiseRunning || promiseQueue.length) return false;
      for (var i = 0; i < tests.length; i++) if (tests[i].status === 'pending') return false;
      return true;
    },
    timeoutRemaining: function () {
      for (var i = 0; i < tests.length; i++) if (tests[i].status === 'pending') tests[i].finish('fail', 'TIMEOUT');
      promiseQueue = [];
    },
    report: function () {
      var callbacks = completionCallbacks;
      completionCallbacks = [];
      for (var c = 0; c < callbacks.length; c++) {
        try {
          callbacks[c](tests, {status: 0});
        } catch (e) {
          harnessErrors.push('completion callback threw: ' + describe(e));
        }
      }
      var lines = [], passed = 0, failed = 0;
      for (var i = 0; i < tests.length; i++) {
        var t = tests[i];
        if (t.status === 'pass') {
          passed++;
          lines.push('PASS ' + t.name);
        } else if (t.status === 'skip') {
          passed++;
          lines.push('SKIP ' + t.name + ' (' + t.message + ')');
        } else {
          failed++;
          lines.push('FAIL ' + t.name + ': ' + (t.status === 'pending' ? 'NOTRUN' : t.message));
        }
      }
      for (var j = 0; j < harnessErrors.length; j++) {
        failed++;
        lines.push('FAIL (harness) ' + harnessErrors[j]);
      }
      return {lines: lines, passed: passed, failed: failed};
    }
  };
})(globalThis);

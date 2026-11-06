// Form-associated custom elements: ElementInternals form association and constraint validation (HTML §4.13.7).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;

// `window.customElements` is null until browser-core installs a CustomElementRegistry per Window, so autonomous custom elements
// cannot be defined from script yet; html_unit (forms_test.cpp) covers the same ground through the C++ API.
test(function() {
  assert_equals(typeof ElementInternals, 'function');
  var names = Object.getOwnPropertyNames(ElementInternals.prototype);
  ['form', 'willValidate', 'validity', 'validationMessage', 'checkValidity', 'reportValidity', 'labels', 'shadowRoot', 'states'].forEach(function(n) { assert_true(names.indexOf(n) >= 0, n); });
  assert_equals(typeof ValidityState, 'function');
  ['valueMissing', 'typeMismatch', 'patternMismatch', 'tooLong', 'tooShort', 'rangeUnderflow', 'rangeOverflow', 'stepMismatch', 'badInput', 'customError', 'valid'].forEach(function(n) {
    assert_true(Object.getOwnPropertyNames(ValidityState.prototype).indexOf(n) >= 0, n);
  });
  assert_throws_js(TypeError, function() { new ValidityState(); });
}, 'ElementInternals and ValidityState interfaces');

test_skip_until('browser-core', 'form-associated custom element', function() {
  class FaceElement extends HTMLElement {
    static formAssociated = true;
    constructor() { super(); this.internals = this.attachInternals(); }
  }
  customElements.define('x-face', FaceElement);
  var f = doc.createElement('form');
  var x = doc.createElement('x-face');
  assert_true(x instanceof FaceElement);
  assert_equals(x.internals.form, null);
  f.appendChild(x);
  assert_equals(x.internals.form, f, 'form owner from the ancestor');
  assert_equals(f.length, 1, 'form-associated custom elements are listed elements'); assert_equals(f.elements.item(0), x);
  assert_true(x.internals.willValidate); assert_true(x.internals.validity instanceof ValidityState); assert_true(x.internals.validity.valid);
  assert_equals(x.internals.validationMessage, ''); assert_true(x.internals.checkValidity()); assert_true(x.internals.reportValidity());
  assert_true(x.internals.labels instanceof NodeList); assert_equals(x.internals.labels.length, 0);
  var l = doc.createElement('label'); l.appendChild(x);
  assert_equals(x.internals.labels.length, 1, 'a wrapping label labels it');
  f.appendChild(x);
  x.setAttribute('form', 'nothing'); assert_equals(x.internals.form, f);
  x.setAttribute('disabled', ''); assert_false(x.internals.willValidate, 'disabled attribute bars it');
  x.removeAttribute('disabled');
  f.remove(); assert_equals(x.internals.form, f, 'still a child of f');
  x.remove(); assert_equals(x.internals.form, null);
});

test_skip_until('browser-core', 'ElementInternals of a custom element that is not form-associated', function() {
  class PlainElement extends HTMLElement { constructor() { super(); this.internals = this.attachInternals(); } }
  customElements.define('x-plain', PlainElement);
  var p = doc.createElement('x-plain');
  assert_throws_dom('NotSupportedError', function() { return p.internals.form; });
  assert_throws_dom('NotSupportedError', function() { return p.internals.willValidate; });
  assert_throws_dom('NotSupportedError', function() { return p.internals.validity; });
  assert_throws_dom('NotSupportedError', function() { p.internals.checkValidity(); });
  assert_throws_dom('NotSupportedError', function() { return p.internals.labels; });
  assert_equals(p.internals.shadowRoot, null);
});

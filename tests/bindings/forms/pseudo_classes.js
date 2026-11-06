// proto-followups item 16: html::forms::matchesFormPseudo answers the Chrome rules for :disabled / :enabled, :in-range,
// :optional, :placeholder-shown, :valid / :invalid on forms with form-associated custom elements, and :dir(auto)
// for text controls. Elements are made in the page document and never attached, so only the pseudo-class rules are tested.
function mk(tag, attrs) {
  var e = document.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var select = mk('select'), group = mk('optgroup'), option = mk('option'), plain = mk('option');
  group.appendChild(option); select.append(group, plain);
  assert_true(option.matches(':enabled')); assert_false(option.matches(':disabled'));
  select.setAttribute('disabled', '');
  assert_true(option.matches(':disabled'), 'an option of a disabled select');
  assert_true(group.matches(':disabled'), 'an optgroup of a disabled select');
  assert_true(plain.matches(':disabled'));
  assert_false(option.matches(':enabled'));
  select.removeAttribute('disabled');
  group.setAttribute('disabled', '');
  assert_true(option.matches(':disabled'), 'an option of a disabled optgroup');
  assert_false(plain.matches(':disabled'));
  var fs = mk('fieldset', {disabled: ''}), sel2 = mk('select'), opt2 = mk('option');
  sel2.appendChild(opt2); fs.appendChild(sel2);
  assert_true(opt2.matches(':disabled'), 'through the select and the disabled fieldset');
}, ':disabled and :enabled for option and optgroup go through the select, the optgroup and the fieldset');

test(function() {
  var o = mk('object');
  assert_false(o.matches(':enabled')); assert_false(o.matches(':disabled'));
  o.setAttribute('disabled', '');
  assert_false(o.matches(':disabled'), 'an object is neither');
  assert_true(mk('input').matches(':enabled'));
  assert_true(mk('fieldset', {disabled: ''}).matches(':disabled'));
}, '<object> is neither :enabled nor :disabled');

test(function() {
  assert_true(mk('input', {type: 'number'}).matches(':in-range'), 'number without limits');
  assert_false(mk('input', {type: 'number'}).matches(':out-of-range'));
  assert_true(mk('input', {type: 'date'}).matches(':in-range'), 'date without limits');
  assert_true(mk('input', {type: 'range'}).matches(':in-range'));
  assert_false(mk('input', {type: 'text'}).matches(':in-range'), 'text inputs have no range');
  assert_false(mk('input', {type: 'text'}).matches(':out-of-range'));
  var limited = mk('input', {type: 'number', min: '1', max: '5', value: '9'});
  assert_true(limited.matches(':out-of-range')); assert_false(limited.matches(':in-range'));
  limited.value = '3';
  assert_true(limited.matches(':in-range')); assert_false(limited.matches(':out-of-range'));
  assert_false(mk('input', {type: 'number', disabled: ''}).matches(':in-range'), 'barred from constraint validation');
}, ':in-range for number and date inputs without limits');

test(function() {
  assert_true(mk('button').matches(':optional'));
  assert_false(mk('button').matches(':required'));
  assert_true(mk('input', {type: 'hidden'}).matches(':optional'), 'types required does not apply to');
  assert_true(mk('input', {type: 'checkbox'}).matches(':optional'), 'checkbox: required applies, not set');
  assert_true(mk('input', {type: 'color'}).matches(':optional'));
  assert_true(mk('input', {type: 'color', required: ''}).matches(':optional'), 'required is ignored for color');
  assert_false(mk('input', {type: 'color', required: ''}).matches(':required'));
  assert_true(mk('input', {type: 'text', required: ''}).matches(':required'));
  assert_false(mk('input', {type: 'text', required: ''}).matches(':optional'));
  assert_true(mk('select').matches(':optional')); assert_true(mk('textarea', {required: ''}).matches(':required'));
  assert_false(mk('div').matches(':optional'));
}, ':optional on buttons and on controls where required does not apply');

test(function() {
  assert_true(mk('input', {placeholder: 'x'}).matches(':placeholder-shown'));
  assert_true(mk('input', {placeholder: ''}).matches(':placeholder-shown'), 'an empty placeholder attribute still counts');
  assert_false(mk('input').matches(':placeholder-shown'));
  var withValue = mk('input', {placeholder: 'x'}); withValue.value = 'v';
  assert_false(withValue.matches(':placeholder-shown'));
  assert_true(mk('textarea', {placeholder: ''}).matches(':placeholder-shown'));
  assert_false(mk('textarea').matches(':placeholder-shown'));
  assert_false(mk('input', {type: 'checkbox', placeholder: 'x'}).matches(':placeholder-shown'), 'placeholder does not apply');
}, ':placeholder-shown with an empty placeholder attribute');

// window.customElements is null until browser-core installs a registry per Window, so the form-associated custom element
// itself cannot be defined from script yet.
test_skip_until('browser-core', 'form-associated custom element', function() {
  customElements.define('x-face-pseudo', class extends HTMLElement {
    static formAssociated = true;
    constructor() { super(); this.i = this.attachInternals(); }
  });
  var form = mk('form'), face = document.createElement('x-face-pseudo');
  form.appendChild(face);
  assert_true(form.matches(':valid'));
  face.i.setValidity({customError: true}, 'bad');
  assert_true(form.matches(':invalid'), 'a form-associated custom element makes the form invalid');
  assert_false(form.matches(':valid'));
  assert_true(face.matches(':invalid'));
  face.i.setValidity({});
  assert_true(form.matches(':valid'));
  var other = mk('form');
  assert_true(other.matches(':valid'));
}, 'form :valid / :invalid includes form-associated custom elements');

test(function() {
  var input = mk('input', {dir: 'auto'});
  input.value = 'אבג';
  assert_true(input.matches(':dir(rtl)'), 'dir=auto reads the value of a text input');
  input.value = 'abc';
  assert_true(input.matches(':dir(ltr)'));
  var ta = mk('textarea', {dir: 'auto'});
  ta.value = 'אבג';
  assert_true(ta.matches(':dir(rtl)'), 'and of a textarea');
}, 'dir=auto reads the value of input and textarea');

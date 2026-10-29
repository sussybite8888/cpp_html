// Form submission (HTML §4.10.21): the encodings and the entry list are covered in C++ (FormsSubmission.* in
// src/html/test/forms_test.cpp). The JS-visible side needs FormData, which webapi-url-encoding-file owns and has not bound yet.
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}

test_skip_until('webapi-url-encoding-file', function() {
  var f = el('form'); f.append(el('input', {name: 'a', value: 'x y'}), el('input', {name: 'b', value: '1&2'}), el('input', {name: 'c', type: 'checkbox'}));
  assert_equals(new URLSearchParams(new FormData(f)).toString(), 'a=x+y&b=1%262');
  var seen = 0; f.addEventListener('formdata', function(e) { seen++; e.formData.append('extra', 'v'); });
  assert_equals(new URLSearchParams(new FormData(f)).toString(), 'a=x+y&b=1%262&extra=v'); assert_equals(seen, 1);
}, 'FormData and the formdata event');

test(function() {
  var f = el('form');
  f.setAttribute('method', 'POST'); assert_equals(f.method, 'post');
  f.setAttribute('enctype', 'text/plain'); assert_equals(f.enctype, 'text/plain');
  f.setAttribute('enctype', 'bogus'); assert_equals(f.enctype, 'application/x-www-form-urlencoded', 'invalid enctype falls back to the default');
  f.setAttribute('method', 'bogus'); assert_equals(f.method, 'get');
  var b = el('button', {formmethod: 'dialog', formenctype: 'multipart/form-data'}); assert_equals(b.formMethod, 'dialog'); assert_equals(b.formEnctype, 'multipart/form-data');
}, 'submission attributes reflect their enumerated values');

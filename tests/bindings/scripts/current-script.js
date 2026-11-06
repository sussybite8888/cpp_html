// document.currentScript (HTML section 4.12.1.1): the classic script element being run, null otherwise and in event handlers.
test(function() {
  assert_equals(window.__classic, 'classic');
  assert_equals(window.__during, 'viaHandler');
  assert_equals(document.currentScript, null, 'null once the script finished');
}, 'Document.currentScript of inline classic scripts');

test(function() {
  var s = document.createElement('script');
  s.id = 'dyn';
  s.textContent = 'window.__dyn = document.currentScript === document.getElementById("dyn")';
  document.body.appendChild(s);
  assert_true(window.__dyn);
  assert_equals(document.currentScript, null);
}, 'Document.currentScript of a dynamically inserted script');

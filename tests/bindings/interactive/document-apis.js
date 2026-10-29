// html-interactive-scripting: the Document APIs owned by html: designMode, execCommand routing (no editing yet:
// browser-editing installs the handler), document.open()/close() glue.
test(function () {
  assert_equals(document.designMode, 'off');
  document.designMode = 'ON';
  assert_equals(document.designMode, 'on');
  document.designMode = 'sometimes';
  assert_equals(document.designMode, 'on', 'other values are ignored');
  document.designMode = 'off';
  assert_equals(document.designMode, 'off');
}, 'designMode');

test(function () {
  assert_true(document.queryCommandSupported('bold'));
  assert_true(document.queryCommandSupported('insertText'));
  assert_false(document.queryCommandSupported('frobnicate'));
  assert_false(document.execCommand('frobnicate'));
  assert_equals(typeof document.execCommand('bold', false, ''), 'boolean');
  assert_equals(typeof document.queryCommandState('bold'), 'boolean');
  assert_equals(typeof document.queryCommandValue('fontName'), 'string');
  var xml = document.implementation.createDocument(null, 'root', null);
  assert_throws_dom('InvalidStateError', function () { xml.execCommand('bold'); });
  assert_throws_dom('InvalidStateError', function () { xml.open(); });
}, 'execCommand and the queryCommand family');

test(function () {
  var html = document.implementation.createHTMLDocument('t');
  assert_equals(html.open(), html, 'open() returns the document');
  html.close();
  assert_throws_dom('InvalidAccessError', function () { html.open('about:blank', '_blank', ''); },
                    'the window form needs a browsing context');
}, 'document.open() and close()');

// document.write takes (TrustedHTML or DOMString)..., which the bindings cannot convert until the generator
// collapses Trusted Types unions (they are not exposed, ARCHITECTURE.md §19).
test_skip_until('bindings-html-custom', function () {
  var html = document.implementation.createHTMLDocument('t');
  html.open();
  html.write('<p id=w>written</p>');
  html.close();
  assert_equals(html.getElementById('w').textContent, 'written');
}, 'document.write()');

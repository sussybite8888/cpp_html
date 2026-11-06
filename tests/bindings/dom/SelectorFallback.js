// proto-followups item 1: documents with no rendering host (DOMParser, createHTMLDocument(), template contents) query through
// the process-wide default selector engine instead of throwing NotSupportedError.
test(function() {
  var d = new DOMParser().parseFromString('<!doctype html><p class="a" id="x">hi</p><div><span>s</span><span class="b">t</span></div>', 'text/html');
  assert_equals(d.querySelector('#x').textContent, 'hi');
  assert_equals(d.querySelectorAll('p, span').length, 3);
  assert_equals(d.querySelector('div > span.b').textContent, 't');
  assert_true(d.querySelector('p').matches('.a'));
  assert_false(d.querySelector('p').matches('.b'));
  assert_equals(d.querySelector('span.b').closest('div'), d.querySelector('div'));
  assert_equals(d.body.querySelector(':scope > p'), d.querySelector('p'));
  assert_equals(d.querySelectorAll('span:first-child').length, 1);
  assert_throws_dom('SyntaxError', function() { d.querySelector('!!'); });
}, 'DOMParser documents answer querySelector, querySelectorAll, matches and closest');

test(function() {
  var d = document.implementation.createHTMLDocument('t');
  d.body.innerHTML = '<ul><li class="i">1</li><li>2</li><li class="i">3</li></ul>';
  assert_equals(d.querySelectorAll('li.i').length, 2);
  assert_equals(d.querySelector('li:nth-child(2)').textContent, '2');
  assert_equals(d.querySelector('li:last-child').textContent, '3');
  assert_true(d.querySelector('ul').matches('ul:not(.none)'));
}, 'createHTMLDocument() documents answer selector queries');

test(function() {
  var t = document.createElement('template');
  t.innerHTML = '<ul><li class="i">1</li><li>2</li></ul><p data-k="v">p</p>';
  assert_equals(t.content.querySelectorAll('li').length, 2);
  assert_equals(t.content.querySelector('li.i').textContent, '1');
  assert_equals(t.content.querySelector('[data-k=v]').textContent, 'p');
  assert_true(t.content.firstElementChild.matches('ul'));
  var li = t.content.querySelector('li');
  assert_equals(li.closest('ul'), t.content.firstElementChild);
  assert_equals(li.nextElementSibling.matches('li:last-child'), true);
  // Queries on a template's content do not reach the main document, and the main document is unaffected.
  assert_equals(document.querySelector('template li'), null);
}, 'template.content answers selector queries');

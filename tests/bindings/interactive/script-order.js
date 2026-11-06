// html-interactive-scripting: the order in which parser-inserted, deferred, async, in-order-asap and module scripts
// run (HTML §4.12.1.1 "prepare the script element" step 30-31, §13.2.7 "the end"), import maps, nomodule, load and
// error events, and document.currentScript. The page is script-order.html.

function indexOf(entry) {
  var i = log.indexOf(entry);
  assert_true(i >= 0, entry + ' ran (log: ' + log.join(', ') + ')');
  return i;
}

test(function () {
  var seq = ['inline1', 'blocking1', 'inline2', 'blocking2'].map(indexOf);
  for (var i = 1; i < seq.length; ++i) assert_less_than(seq[i - 1], seq[i]);
  assert_less_than(indexOf('blocking2'), indexOf('inline3'));
}, 'parser-inserted scripts run in document order and block the parser');

test(function () {
  var deferred = ['defer1', 'mapped-module', 'module1:mapped', 'inline-module', 'defer2'].map(indexOf);
  for (var i = 1; i < deferred.length; ++i) assert_less_than(deferred[i - 1], deferred[i]);
  assert_less_than(indexOf('inline3'), deferred[0], 'deferred scripts wait for the end of parsing');
  assert_less_than(deferred[deferred.length - 1], indexOf('DOMContentLoaded'));
}, 'defer and module scripts run after parsing, in document order, before DOMContentLoaded');

test(function () {
  var ordered = ['inorder1', 'inorder2', 'inorder3'].map(indexOf);
  for (var i = 1; i < ordered.length; ++i) assert_less_than(ordered[i - 1], ordered[i]);
  assert_less_than(ordered[2], indexOf('load'));
  assert_less_than(indexOf('async1'), indexOf('load'));
}, 'in-order-asap and async scripts run before the load event');

test(function () {
  assert_equals(log.indexOf('nomodule'), -1);
  assert_true(events.indexOf('d1-load') >= 0, 'deferred load event');
  assert_true(events.indexOf('a1-load') >= 0, 'async load event');
  assert_true(events.indexOf('m1-load') >= 0, 'module load event');
  assert_true(events.indexOf('missing-error') >= 0, 'error event for a failed fetch');
  assert_equals(events.filter(function (e) { return e.indexOf('b1-load:') === 0; })[0], 'b1-load:' + (indexOf('blocking1') + 1),
                'load fires right after the script runs');
}, 'nomodule, load and error events');

// document.currentScript is HTMLOrSVGScriptElement?: the generator drops the SVGScriptElement alternative while no manifest
// implements it (svg-dom), leaving HTMLScriptElement?.
test(function () {
  assert_array_equals(current, ['i1']);
  assert_equals(document.currentScript, null);
}, 'document.currentScript');

test(function () {
  var scripts = document.getElementsByTagName('script');
  assert_true(scripts[0] instanceof HTMLScriptElement);
  assert_equals(scripts[0].type, '');
  assert_true(document.getElementById('d1').defer);
  assert_false(document.getElementById('d1').async);
  assert_true(document.getElementById('a1').async);
  assert_true(document.getElementById('nm').noModule);
  assert_false(document.getElementById('inorder1').async);
}, 'HTMLScriptElement reflection on parsed scripts');

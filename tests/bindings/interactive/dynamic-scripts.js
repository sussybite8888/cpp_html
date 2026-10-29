// html-interactive-scripting: dynamically inserted scripts (HTML §4.12.1.1 post-connection steps, children changed
// steps, src attribute changes), force async, the in-order-asap list, load/error events, Subresource Integrity,
// fragment-parsed scripts and HTMLScriptElement IDL. Page: dynamic-scripts.html (<menu id=root> is the container:
// plain HTML elements get wrappers only once html-elements-core claims HTMLElement).
var root = document.getElementById('root');

function script(text, attrs) {
  var s = document.createElement('script');
  for (var k in attrs || {}) s.setAttribute(k, attrs[k]);
  if (text) s.appendChild(document.createTextNode(text));
  return s;
}

function loaded(s) {
  return new Promise(function (resolve) {
    s.addEventListener('load', function () { resolve('load'); });
    s.addEventListener('error', function () { resolve('error'); });
  });
}

test(function () {
  log.length = 0;
  root.appendChild(script("log.push('inline')"));
  assert_array_equals(log, ['inline'], 'runs synchronously when connected');
  var empty = script();
  root.appendChild(empty);
  assert_array_equals(log, ['inline']);
  empty.appendChild(document.createTextNode("log.push('later')"));
  assert_array_equals(log, ['inline', 'later'], 'an empty script runs when it gets text');
  empty.appendChild(document.createTextNode("log.push('again')"));
  root.appendChild(empty);
  assert_array_equals(log, ['inline', 'later'], 'a script runs once');
  root.appendChild(empty.cloneNode(true));
  assert_array_equals(log, ['inline', 'later'], 'clones copy "already started"');
  var fresh = script("log.push('clone')");
  root.appendChild(fresh.cloneNode(true));
  assert_array_equals(log, ['inline', 'later', 'clone']);
}, 'inline scripts run on insertion, once');

test(function () {
  log.length = 0;
  root.appendChild(script("log.push('plain')", {type: 'text/plain'}));
  root.appendChild(script("log.push('nomodule')", {nomodule: ''}));
  root.appendChild(script("log.push('language')", {language: 'JavaScript1.5'}));
  root.appendChild(script("log.push('event')", {event: 'onclick', 'for': 'window'}));
  root.appendChild(script("log.push('onload')", {event: 'onload()', 'for': ' WINDOW '}));
  var div = document.createElement('menu');
  div.innerHTML = "<script>log.push('innerHTML')<\/script>";
  root.appendChild(div);
  assert_array_equals(log, ['language', 'onload']);
}, 'script types, nomodule, event/for and fragment-parsed scripts');

promise_test(async function () {
  log.length = 0;
  var s = script(null, {src: 'resources/late.js'});
  assert_true(s.async, 'force async');
  root.appendChild(s);
  assert_array_equals(log, [], 'external scripts run later');
  assert_equals(await loaded(s), 'load');
  assert_array_equals(log, ['late']);
  var missing = script(null, {src: 'resources/missing.js'});
  root.appendChild(missing);
  assert_equals(await loaded(missing), 'error');
  var empty = script(null, {src: ''});
  root.appendChild(empty);
  assert_equals(await loaded(empty), 'error');
}, 'external scripts: async by default, load and error events');

promise_test(async function () {
  log.length = 0;
  var scripts = ['inorder1', 'inorder2', 'inorder3'].map(function (name) {
    var s = script(null, {src: 'resources/' + name + '.js'});
    s.async = false;
    root.appendChild(s);
    return s;
  });
  await Promise.all(scripts.map(loaded));
  assert_array_equals(log, ['inorder1', 'inorder2', 'inorder3']);
}, 'async=false scripts run in insertion order');

promise_test(async function () {
  log.length = 0;
  var later = script();
  root.appendChild(later);
  later.setAttribute('src', 'resources/late.js');
  assert_equals(await loaded(later), 'load');
  assert_array_equals(log, ['late'], 'setting src on a connected script prepares it');
}, 'src attribute set on a connected script');

promise_test(async function () {
  log.length = 0;
  var good = script(null, {src: 'resources/integrity.js', integrity: 'sha256-P9bipfi1qeDySLgUqjMaxUUet+1KWYgu4MYsPtnN1UY='});
  root.appendChild(good);
  assert_equals(await loaded(good), 'load');
  var bad = script(null, {src: 'resources/integrity.js', integrity: 'sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA='});
  root.appendChild(bad);
  assert_equals(await loaded(bad), 'error');
  assert_array_equals(log, ['integrity']);
}, 'integrity metadata is verified');

promise_test(async function () {
  log.length = 0;
  var m = script("import { value } from 'bare-mapped'; log.push('inline-module:' + value);", {type: 'module'});
  root.appendChild(m);
  assert_array_equals(log, [], 'module scripts are asynchronous');
  assert_equals(await loaded(m), 'load');
  assert_array_equals(log, ['mapped-module', 'inline-module:mapped']);
  var ext = script(null, {type: 'module', src: 'resources/dyn-module.mjs'});
  root.appendChild(ext);
  assert_equals(await loaded(ext), 'load');
  assert_equals(log[log.length - 1], 'dyn-module');
  var map = script(null, {type: 'importmap', src: 'resources/x.json'});
  root.appendChild(map);
  assert_equals(await loaded(map), 'error', 'external import maps fire error');
}, 'dynamic module scripts and import maps');

test(function () {
  var s = document.createElement('script');
  assert_true(HTMLScriptElement.supports('classic'));
  assert_true(HTMLScriptElement.supports('module'));
  assert_true(HTMLScriptElement.supports('importmap'));
  assert_false(HTMLScriptElement.supports('text/javascript'));
  assert_equals(s.crossOrigin, null);
  s.crossOrigin = 'foo';
  assert_equals(s.crossOrigin, 'anonymous');
  assert_equals(s.getAttribute('crossorigin'), 'foo');
  s.crossOrigin = null;
  assert_false(s.hasAttribute('crossorigin'));
  assert_equals(s.referrerPolicy, '');
  s.referrerPolicy = 'ORIGIN';
  assert_equals(s.referrerPolicy, 'origin');
  assert_equals(s.fetchPriority, 'auto');
  s.setAttribute('fetchpriority', 'Low');
  assert_equals(s.fetchPriority, 'low');
  s.async = false;
  assert_false(s.async);
  s.async = true;
  assert_true(s.hasAttribute('async'));
  s.type = 'module';
  assert_equals(s.getAttribute('type'), 'module');
  s.noModule = true;
  assert_true(s.hasAttribute('nomodule'));
  s.defer = true;
  assert_true(s.defer);
  s.integrity = 'sha256-x';
  assert_equals(s.integrity, 'sha256-x');
  s.charset = 'utf-8';
  s.event = 'onload';
  s.htmlFor = 'window';
  assert_equals(s.getAttribute('for'), 'window');
}, 'HTMLScriptElement IDL attributes');

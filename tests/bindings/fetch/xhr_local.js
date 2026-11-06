// XMLHttpRequest without a network: API shape, state machine, events, response types over data: URLs, abort and
// synchronous mode. Ported in spirit from web-platform-tests/wpt xhr/ (open-method-*, send-no-response-event-order,
// responsetype, response-data-*, abort-*, setrequestheader-*, event-readystatechange-*, overridemimetype-*).
function collect(x, extra) {
  var log = [];
  ['loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend'].forEach(function(t) {
    x.addEventListener(t, function(e) { log.push(t); if (extra) extra(e); });
  });
  x.addEventListener('readystatechange', function() { log.push('rs' + x.readyState); });
  return log;
}
function request(url, setup) {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest();
    var log = collect(x);
    x.addEventListener('loadend', function() { resolve({x: x, log: log.join(',')}); });
    x.open('GET', url);
    if (setup) setup(x);
    x.send();
  });
}

test(function() {
  var x = new XMLHttpRequest();
  assert_equals(XMLHttpRequest.UNSENT, 0); assert_equals(XMLHttpRequest.OPENED, 1); assert_equals(XMLHttpRequest.HEADERS_RECEIVED, 2);
  assert_equals(XMLHttpRequest.LOADING, 3); assert_equals(XMLHttpRequest.DONE, 4);
  assert_equals(x.DONE, 4);
  assert_equals(x.readyState, 0); assert_equals(x.status, 0); assert_equals(x.statusText, ''); assert_equals(x.timeout, 0);
  assert_false(x.withCredentials); assert_equals(x.responseType, ''); assert_equals(x.responseText, ''); assert_equals(x.response, '');
  assert_equals(x.responseXML, null); assert_equals(x.responseURL, ''); assert_equals(x.getResponseHeader('a'), null);
  assert_equals(x.getAllResponseHeaders(), '');
  assert_true(x instanceof XMLHttpRequestEventTarget); assert_true(x instanceof EventTarget);
  assert_true(x.upload instanceof XMLHttpRequestUpload); assert_equals(x.upload, x.upload, '[SameObject]');
  assert_true(x.upload instanceof XMLHttpRequestEventTarget);
  assert_equals(Object.prototype.toString.call(x), '[object XMLHttpRequest]');
  assert_throws_js(TypeError, function() { XMLHttpRequest(); });
  assert_throws_js(TypeError, function() { new XMLHttpRequestUpload(); }, 'no constructor for upload');
  ['onreadystatechange', 'onloadstart', 'onprogress', 'onabort', 'onerror', 'onload', 'ontimeout', 'onloadend'].forEach(function(h) {
    assert_equals(x[h], null, h);
    var f = function() {}; x[h] = f; assert_equals(x[h], f, h); x[h] = null;
  });
  assert_false('onreadystatechange' in x.upload, 'upload has no onreadystatechange');
  assert_true('onprogress' in x.upload);
}, 'XMLHttpRequest interface and initial state');

test(function() {
  var x = new XMLHttpRequest();
  var states = [];
  x.onreadystatechange = function() { states.push(x.readyState); };
  x.open('GET', 'data:,');
  assert_equals(x.readyState, 1); assert_array_equals(states, [1]);
  x.open('get', 'data:,x');
  assert_array_equals(states, [1], 'open() in OPENED does not fire another readystatechange');
  assert_throws_dom('SyntaxError', function() { x.open('a b', 'data:,'); }, 'bad method token');
  assert_throws_dom('SyntaxError', function() { x.open('', 'data:,'); });
  assert_throws_dom('SyntaxError', function() { x.open('GET', 'http://'); }, 'bad URL');
  ['CONNECT', 'connect', 'TRACE', 'trace', 'TRACK', 'Track'].forEach(function(m) { assert_throws_dom('SecurityError', function() { x.open(m, 'data:,'); }, m); });
  assert_throws_js(TypeError, function() { x.open('GET'); });
  assert_throws_js(TypeError, function() { x.open(); });
  x.open('PATCH', 'data:,'); x.open('OPTIONS', 'data:,'); x.open('post', 'data:,');
}, 'XMLHttpRequest open()');

test(function() {
  var x = new XMLHttpRequest();
  assert_throws_dom('InvalidStateError', function() { x.setRequestHeader('a', 'b'); }, 'UNSENT');
  assert_throws_dom('InvalidStateError', function() { x.send(); }, 'UNSENT');
  x.open('POST', 'data:,');
  assert_throws_dom('SyntaxError', function() { x.setRequestHeader('a b', 'c'); });
  assert_throws_dom('SyntaxError', function() { x.setRequestHeader('', 'c'); });
  assert_throws_dom('SyntaxError', function() { x.setRequestHeader('a', 'b\nc'); });
  assert_throws_dom('SyntaxError', function() { x.setRequestHeader('a', 'b\0'); });
  x.setRequestHeader('X-Ok', 'v'); x.setRequestHeader('Host', 'x'); x.setRequestHeader('Cookie', 'a=b'); x.setRequestHeader('Sec-Test', '1');
  x.send('body');
  assert_throws_dom('InvalidStateError', function() { x.send(); }, 'send() twice');
  assert_throws_dom('InvalidStateError', function() { x.setRequestHeader('a', 'b'); }, 'setRequestHeader after send');
  x.abort();
  assert_equals(x.readyState, 0);
}, 'XMLHttpRequest state errors');

test(function() {
  var x = new XMLHttpRequest();
  x.timeout = 500; assert_equals(x.timeout, 500);
  x.timeout = '12'; assert_equals(x.timeout, 12);
  x.timeout = 0;
  x.responseType = 'json'; assert_equals(x.responseType, 'json');
  x.responseType = 'bogus'; assert_equals(x.responseType, 'json', 'an invalid enum value is ignored');
  x.responseType = ''; x.responseType = 'arraybuffer'; x.responseType = 'blob'; x.responseType = 'document'; x.responseType = 'text';
  x.responseType = '';
  x.open('GET', 'data:,x', false);
  assert_throws_dom('InvalidAccessError', function() { x.timeout = 5; }, 'timeout on a sync request');
  assert_throws_dom('InvalidAccessError', function() { x.responseType = 'json'; }, 'responseType on a sync request');
  var y = new XMLHttpRequest(); y.timeout = 5; y.responseType = 'json';
  assert_throws_dom('InvalidAccessError', function() { y.open('GET', 'data:,', false); }, 'open(sync) after timeout/responseType');
  var z = new XMLHttpRequest(); z.open('GET', 'data:,'); z.withCredentials = true; assert_true(z.withCredentials);
  z.send();
  assert_throws_dom('InvalidStateError', function() { z.withCredentials = false; }, 'withCredentials after send');
  z.abort();
}, 'XMLHttpRequest attribute setters');

promise_test(function() {
  return request('data:text/plain;charset=utf-8,hello').then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs2,rs3,progress,rs4,load,loadend', 'XHR §4.5.6 event order');
    assert_equals(r.x.readyState, 4); assert_equals(r.x.status, 200); assert_equals(r.x.statusText, 'OK');
    assert_equals(r.x.responseText, 'hello'); assert_equals(r.x.response, 'hello'); assert_equals(r.x.responseURL, 'data:text/plain;charset=utf-8,hello');
    assert_equals(r.x.getResponseHeader('Content-Type'), 'text/plain;charset=utf-8');
    assert_equals(r.x.getAllResponseHeaders(), 'content-length: 5\r\ncontent-type: text/plain;charset=utf-8\r\n', 'sorted, lowercase, CRLF');
    assert_equals(r.x.getResponseHeader('nope'), null);
    assert_equals(r.x.getResponseHeader('bad header'), null);
  });
}, 'XMLHttpRequest event order for a GET');

promise_test(function() {
  return request('data:,', function(x) { x.responseType = 'text'; }).then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs2,progress,rs4,load,loadend', 'an empty body skips LOADING');
  });
}, 'XMLHttpRequest event order for an empty body');

promise_test(function() {
  var progress = [];
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest();
    x.onprogress = function(e) { progress.push([e.lengthComputable, e.loaded, e.total, e instanceof ProgressEvent]); };
    x.onloadend = function() { resolve(x); };
    x.open('GET', 'data:text/plain,12345'); x.send();
  }).then(function() {
    assert_equals(JSON.stringify(progress), '[[true,5,5,true]]');
  });
}, 'XMLHttpRequest ProgressEvent fields');

promise_test(function() {
  var types = {};
  function get(type, url) { return request(url, function(x) { x.responseType = type; }).then(function(r) { return r.x; }); }
  return get('text', 'data:text/plain;charset=utf-8,h%C3%A9llo').then(function(x) { assert_equals(x.response, 'héllo'); assert_equals(x.responseText, 'héllo');
    return get('arraybuffer', 'data:application/octet-stream;base64,AAECAw=='); })
  .then(function(x) {
    assert_true(x.response instanceof ArrayBuffer); assert_equals(new Uint8Array(x.response).join(','), '0,1,2,3');
    assert_equals(x.response, x.response, 'the response object is cached');
    assert_throws_dom('InvalidStateError', function() { x.responseText; }, 'responseText needs text');
    assert_throws_dom('InvalidStateError', function() { x.responseXML; });
    return get('blob', 'data:text/x-b,abc'); })
  .then(function(x) { assert_true(x.response instanceof Blob); assert_equals(x.response.size, 3); assert_equals(x.response.type, 'text/x-b'); assert_equals(x.response, x.response);
    return get('json', 'data:application/json,{"a":[1,{"b":null}]}'); })
  .then(function(x) { assert_equals(x.response.a[1].b, null); assert_equals(x.response, x.response, 'cached json object');
    return get('json', 'data:application/json,{bad'); })
  .then(function(x) { assert_equals(x.response, null, 'invalid JSON is null');
    return get('json', 'data:application/json,'); })
  .then(function(x) { assert_equals(x.response, null, 'an empty body is null');
    return get('document', 'data:text/html,<!doctype html><title>t</title><p id=p>hi</p>'); })
  .then(function(x) { assert_true(x.response instanceof Document); assert_equals(x.response.getElementById('p').textContent, 'hi'); assert_equals(x.responseXML, x.response);
    assert_equals(x.response.contentType, 'text/html');
    return get('document', 'data:application/xml,<root><a>1</a></root>'); })
  .then(function(x) { assert_equals(x.response.documentElement.localName, 'root'); assert_equals(x.response.contentType, 'application/xml');
    return get('document', 'data:application/xml,<root><a></root>'); })
  .then(function(x) { assert_equals(x.response, null, 'not well-formed XML');
    return get('document', 'data:text/plain,hello'); })
  .then(function(x) { assert_equals(x.response, null, 'a non-document type');
    return request('data:application/xml,<r/>'); })
  .then(function(r) { assert_equals(r.x.responseXML.documentElement.localName, 'r', 'responseType "" parses XML types for responseXML');
    return request('data:text/html,<p>x</p>'); })
  .then(function(r) { assert_equals(r.x.responseXML, null, 'but not HTML'); });
}, 'XMLHttpRequest response types');

promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), seen = [];
    x.open('GET', 'data:text/plain;charset=utf-8,h%C3%A9');
    x.onload = function() { resolve([x, seen]); };
    x.onprogress = function() { seen.push(x.responseText); };
    x.overrideMimeType('text/plain; charset=iso-8859-1');
    x.send();
  }).then(function(r) {
    assert_equals(r[0].responseText, 'hÃ©', 'the override charset wins');
    return request('data:application/octet-stream,xyz', function(x) { x.overrideMimeType('text/html'); x.responseType = 'blob'; });
  }).then(function(r) {
    assert_equals(r.x.response.type, 'text/html', 'the blob takes the overridden type');
    return request('data:text/plain,q', function(y) { y.overrideMimeType('not a mime'); y.responseType = 'blob'; });
  }).then(function(r) { assert_equals(r.x.response.type, 'application/octet-stream', 'an unparsable override becomes octet-stream'); });
}, 'XMLHttpRequest overrideMimeType');

test(function() {
  var x = new XMLHttpRequest();
  var log = [];
  ['abort', 'loadend', 'readystatechange'].forEach(function(t) { x.addEventListener(t, function() { log.push(t + x.readyState); }); });
  x.abort();
  assert_equals(log.length, 0, 'abort() on UNSENT does nothing');
  x.open('GET', 'data:,x');
  log.length = 0;
  x.send();
  x.abort();
  assert_equals(log.join(','), 'readystatechange4,abort4,loadend4', 'abort fires rs4, abort, loadend');
  assert_equals(x.readyState, 0, 'then the state goes back to UNSENT');
  assert_equals(x.status, 0);
  x.open('GET', 'data:,x'); x.abort(); assert_equals(x.readyState, 1, 'abort() in OPENED (not sent) keeps OPENED');
}, 'XMLHttpRequest abort()');

promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), events = [];
    ['abort', 'error', 'load', 'loadend'].forEach(function(t) { x.addEventListener(t, function() { events.push(t); }); });
    x.open('GET', 'data:,x'); x.send(); x.abort();
    setTimeout(function() { resolve(events.join(',')); }, 50);
  }).then(function(e) { assert_equals(e, 'abort,loadend', 'no load follows an abort'); });
}, 'XMLHttpRequest abort cancels the pending load');

test(function() {
  var x = new XMLHttpRequest();
  var log = [];
  ['readystatechange', 'loadstart', 'progress', 'load', 'loadend'].forEach(function(t) { x.addEventListener(t, function() { log.push(t + x.readyState); }); });
  x.open('GET', 'data:text/plain,sync body', false);
  log.length = 0;
  x.send();
  assert_equals(x.readyState, 4); assert_equals(x.status, 200); assert_equals(x.responseText, 'sync body');
  assert_equals(log.join(','), 'readystatechange4,load4,loadend4', 'no loadstart and no intermediate states in sync mode');
  var y = new XMLHttpRequest(); y.open('GET', 'data:application/json,[1]', false); y.send(); assert_equals(y.response, '[1]');
  var z = new XMLHttpRequest(); z.open('POST', 'data:,', false);
  assert_throws_dom('NetworkError', function() { z.send('x'); }, 'POST to data: is a network error');
  assert_equals(z.readyState, 4); assert_equals(z.status, 0);
  var f = new XMLHttpRequest(); f.open('GET', 'file:///etc/hosts', false);
  assert_throws_dom('NetworkError', function() { f.send(); }, 'file: is not loadable from a page');
  var b = new XMLHttpRequest(); b.open('GET', 'blob:http://nowhere.test/none', false);
  assert_throws_dom('NetworkError', function() { b.send(); });
}, 'XMLHttpRequest synchronous mode');

promise_test(function() {
  return request('file:///etc/hosts').then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend', 'file: fails: loadstart, rs4, error, loadend');
    assert_equals(r.x.status, 0); assert_equals(r.x.responseText, ''); assert_equals(r.x.readyState, 4);
  });
}, 'XMLHttpRequest network errors fire error and loadend');

promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest();
    var log = collect(x), up = [];
    ['loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend'].forEach(function(t) { x.upload.addEventListener(t, function(e) { up.push(t + ':' + e.loaded + '/' + e.total); }); });
    x.addEventListener('loadend', function() { resolve({up: up.join(','), log: log.join(','), status: x.status}); });
    x.open('POST', 'data:,x'); x.send('twelve bytes');
  }).then(function(r) {
    assert_equals(r.up, 'loadstart:0/12,error:0/0,loadend:0/0', 'upload events when the request fails');
    assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend');
  });
}, 'XMLHttpRequest upload events on a failed POST');

test(function() {
  var x = new XMLHttpRequest();
  var f = function() {};
  x.onload = f;
  var calls = [];
  x.addEventListener('load', function() { calls.push('listener'); });
  assert_equals(x.onload, f);
  x.onload = function() { calls.push('handler2'); };
  x.dispatchEvent(new Event('load'));
  assert_array_equals(calls, ['handler2', 'listener'], 'the handler keeps the position of its first registration');
  x.onload = null;
  x.dispatchEvent(new Event('load'));
  assert_equals(calls.length, 3);
}, 'XMLHttpRequest event handler attributes');

test(function() {
  // a handler that re-opens during a callback must not crash and must stop the old request's remaining events
  var x = new XMLHttpRequest(), log = [];
  x.onloadstart = function() { x.abort(); x.open('GET', 'data:,second'); log.push('reopened'); };
  x.onload = function() { log.push('load'); };
  x.open('GET', 'data:,first');
  x.send();
  assert_array_equals(log, ['reopened']);
  assert_equals(x.readyState, 1);
}, 'XMLHttpRequest reentrancy from loadstart');

test(function() {
  var x = new XMLHttpRequest();
  x.open('POST', 'data:,');
  var d = document.implementation.createHTMLDocument('t');
  d.body.textContent = 'doc body';
  x.send(d);
  var xml = new XMLHttpRequest(); xml.open('POST', 'data:,'); xml.send(document.implementation.createDocument(null, 'a'));
  [new Blob(['x']), new Uint8Array([1]), new ArrayBuffer(2), new FormData(), new URLSearchParams('a=b'), 'string', null, undefined].forEach(function(body) {
    var y = new XMLHttpRequest(); y.open('POST', 'data:,'); y.send(body);
  });
  var g = new XMLHttpRequest(); g.open('GET', 'data:,'); g.send('ignored for GET');
}, 'XMLHttpRequest accepts every body type');

promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), log = [];
    ['readystatechange', 'load', 'loadend', 'abort'].forEach(function(t) { x.addEventListener(t, function() { log.push(t + x.readyState); if (t === 'readystatechange' && x.readyState === 4) x.abort(); }); });
    x.addEventListener('loadend', function() { log.push('LOADEND'); });
    x.open('GET', 'data:,x'); x.send();
    setTimeout(function() { resolve({log: log.join(','), state: x.readyState}); }, 100);
  }).then(function(r) {
    assert_equals(r.log, 'readystatechange1,readystatechange2,readystatechange3,readystatechange4', 'abort() in readystatechange(4) stops load and loadend');
    assert_equals(r.state, 0);
  });
}, 'XMLHttpRequest abort() during DONE ends the event sequence');

promise_test(function() {
  return Promise.all([
    request('data:,abc', function(x) { x.responseType = 'blob'; }),
    request('data:text/plain;charset=utf-8,abc', function(x) { x.responseType = 'blob'; x.overrideMimeType('text/plain;charset=latin1'); })
  ]).then(function(r) {
    assert_equals(r[0].x.response.type, 'text/plain;charset=us-ascii', 'the data: URL default type, parameters included');
    assert_equals(r[1].x.response.type, 'text/plain;charset=latin1', 'the override keeps its parameters');
  });
}, 'XMLHttpRequest blob type is the serialized final MIME type');

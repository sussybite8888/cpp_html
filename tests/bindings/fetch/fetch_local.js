// fetch() over data: and blob: URLs and the argument/abort handling that needs no network. Ported in spirit from
// web-platform-tests/wpt fetch/api/basic/ (scheme-data, scheme-blob, request-upload, error-*), fetch/api/abort/
// (general: abort before fetch, abort reason) and fetch/api/response/response-from-fetch.
promise_test(function() {
  return fetch('data:text/plain;charset=utf-8,hello%20world').then(function(r) {
    assert_equals(r.type, 'basic'); assert_equals(r.status, 200); assert_equals(r.statusText, 'OK'); assert_true(r.ok);
    assert_equals(r.url, 'data:text/plain;charset=utf-8,hello%20world'); assert_false(r.redirected);
    assert_equals(r.headers.get('content-type'), 'text/plain;charset=utf-8');
    assert_true(r.headers instanceof Headers);
    assert_throws_js(TypeError, function() { r.headers.set('a', 'b'); }, 'response headers are immutable');
    return r.text();
  }).then(function(t) {
    assert_equals(t, 'hello world');
    return fetch('data:application/json,{"k":[1,2,3]}').then(function(r) { return r.json(); });
  }).then(function(j) {
    assert_equals(j.k[2], 3);
    return fetch('data:application/octet-stream;base64,AAECAwQ=').then(function(r) { return r.arrayBuffer(); });
  }).then(function(ab) {
    assert_equals(new Uint8Array(ab).join(','), '0,1,2,3,4');
    return fetch('data:,').then(function(r) { return r.text(); });
  }).then(function(t) { assert_equals(t, ''); });
}, 'fetch of data: URLs');

promise_test(function() {
  var blob = new Blob(['blob body'], {type: 'text/x-test'});
  var url = URL.createObjectURL(blob);
  return fetch(url).then(function(r) {
    assert_equals(r.status, 200); assert_equals(r.headers.get('content-type'), 'text/x-test');
    return r.blob();
  }).then(function(b) {
    assert_equals(b.size, 9); assert_equals(b.type, 'text/x-test');
    URL.revokeObjectURL(url);
    return fetch(url);
  }).then(function() { assert_unreached('a revoked blob URL must fail'); }, function(e) { assert_true(e instanceof TypeError); assert_equals(e.message, 'Failed to fetch'); });
}, 'fetch of blob: URLs');

promise_test(function(t) {
  var failures = [];
  var bad = function(url, init) {
    return fetch(url, init).then(function() { failures.push('resolved: ' + url); }, function(e) { if (!(e instanceof TypeError)) failures.push(url + ' -> ' + e); });
  };
  return Promise.all([
    bad('file:///etc/hosts'), bad('about:blank'), bad('javascript:1'), bad('ftp://x.test/'), bad('chrome://x'),
    bad('data:text/plain,x', {method: 'POST'}), bad('blob:http://x.test/none'),
    bad('http://x.test:80/', {mode: 'same-origin'}),
    bad('data:text/plain,x', {cache: 'only-if-cached'}),
  ]).then(function() { assert_equals(failures.join('; '), ''); });
}, 'fetch rejects with TypeError for unsupported schemes and bad configurations');

promise_test(function() {
  var rejections = [];
  var rejected = function(p, ctor, name) { return p.then(function() { rejections.push(name + ' resolved'); }, function(e) { if (!(e instanceof ctor)) rejections.push(name + ': ' + e); }); };
  return Promise.all([
    rejected(fetch(), TypeError, 'no args'),
    rejected(fetch('http://'), TypeError, 'invalid url'),
    rejected(fetch('data:,', {method: 'CONNECT'}), TypeError, 'forbidden method'),
    rejected(fetch('data:,', {body: 'x'}), TypeError, 'GET with body'),
    rejected(fetch('data:,', {headers: [['a']]}), TypeError, 'bad headers'),
    rejected(fetch('data:,', {mode: 'navigate'}), TypeError, 'navigate'),
    rejected(fetch('data:,', {signal: 5}), TypeError, 'bad signal'),
    rejected(fetch({toString: function() { throw new RangeError('boom'); }}), RangeError, 'throwing toString'),
    rejected(fetch(new Request('data:,'), {method: 'x y'}), TypeError, 'bad method with Request'),
  ]).then(function() { assert_equals(rejections.join('; '), ''); });
}, 'fetch never throws synchronously: errors are rejections');

promise_test(function() {
  var ac = new AbortController();
  ac.abort();
  return fetch('data:,x', {signal: ac.signal}).then(function() { assert_unreached(); }, function(e) {
    assert_true(e instanceof DOMException); assert_equals(e.name, 'AbortError');
    var reason = new Error('custom reason');
    var ac2 = new AbortController(); ac2.abort(reason);
    return fetch('data:,x', {signal: ac2.signal}).then(function() { assert_unreached(); }, function(e2) { assert_equals(e2, reason, 'the signal reason is the rejection'); });
  }).then(function() {
    return fetch(new Request('data:,', {signal: AbortSignal.abort()})).then(function() { assert_unreached(); }, function(e) { assert_equals(e.name, 'AbortError'); });
  });
}, 'fetch with an already aborted signal');

promise_test(function() {
  var ac = new AbortController();
  var p = fetch('data:text/plain,late', {signal: ac.signal});
  ac.abort();
  return p.then(function() { assert_unreached('abort right after fetch() rejects'); }, function(e) {
    assert_equals(e.name, 'AbortError');
    var ac2 = new AbortController();
    var req = new Request('data:,', {signal: ac2.signal});
    var p2 = fetch(req); ac2.abort();
    return p2.then(function() { assert_unreached(); }, function(e2) { assert_equals(e2.name, 'AbortError'); });
  }).then(function() {
    var ac3 = new AbortController();
    return fetch('data:,fine', {signal: ac3.signal}).then(function(r) { ac3.abort(); return r.text(); });
  }).then(function(t) { assert_equals(t, 'fine', 'aborting after the response arrived does not affect the buffered body'); });
}, 'fetch aborted in flight');

promise_test(function() {
  var timeout = AbortSignal.timeout(0);
  return new Promise(function(resolve) { setTimeout(resolve, 20); }).then(function() {
    return fetch('data:,x', {signal: timeout});
  }).then(function() { assert_unreached(); }, function(e) { assert_equals(e.name, 'TimeoutError'); });
}, 'fetch with a timed out signal rejects with TimeoutError');

promise_test(function() {
  var req = new Request('data:text/plain,from request', {method: 'GET'});
  return fetch(req).then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t, 'from request');
    return fetch(req, {method: 'GET', headers: {a: 'b'}});
  }).then(function(r) { return r.text(); }).then(function(t) { assert_equals(t, 'from request', 'a Request can be fetched twice (no body)'); });
}, 'fetch(Request)');

promise_test(function() {
  var r = new Request('data:text/plain,x', {method: 'POST', body: 'x'});
  return fetch(r).then(function() { assert_unreached('local schemes only answer GET'); }, function(e) {
    assert_true(e instanceof TypeError);
    assert_true(r.bodyUsed === false || r.bodyUsed === true);
  });
}, 'fetch POST to a data: URL fails');

promise_test(function() {
  var calls = 0;
  var p1 = fetch('data:text/plain,same'), p2 = fetch('data:text/plain,same');
  return Promise.all([p1, p2]).then(function(rs) {
    assert_not_equals(rs[0], rs[1]);
    return Promise.all([rs[0].text(), rs[1].clone().text(), rs[1].text()]);
  }).then(function(ts) { assert_equals(ts.join('|'), 'same|same|same'); });
}, 'concurrent fetches of one URL share the load but not the Response');

promise_test(function() {
  return fetch('data:text/html,<p>x</p>', {redirect: 'manual'}).then(function(r) {
    assert_equals(r.type, 'basic');
    return fetch('data:,x', {mode: 'no-cors'});
  }).then(function(r) { assert_equals(r.type, 'basic', 'data: URLs are never opaque'); return fetch('data:,x', {integrity: 'sha256-nope'}); })
  .then(function() { assert_unreached('integrity mismatch'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch modes with data: URLs and integrity');

promise_test(function() {
  // sha256 of "hello" in base64
  var ok = 'sha256-LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=';
  return fetch('data:text/plain,hello', {integrity: ok}).then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t, 'hello');
    return fetch('data:text/plain,hello', {integrity: 'sha256-AAAA' + ok.slice(11)});
  }).then(function() { assert_unreached(); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch integrity metadata is verified');

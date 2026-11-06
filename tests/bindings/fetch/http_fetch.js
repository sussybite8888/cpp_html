// fetch() against tools/http_test_server.py (routes: tests/http_routes/webapi-fetch-xhr.py): methods and bodies,
// headers, status handling, redirects, credentials, CORS (simple, preflighted, credentialed, failing), opaque
// responses, caching, integrity and the keepalive quota. WPT counterparts: fetch/api/basic/, fetch/api/redirect/,
// fetch/api/cors/, fetch/api/credentials/, fetch/api/policies/.
var ORIGIN = new URL(document.URL).origin;
var OTHER = ORIGIN.replace('127.0.0.1', 'localhost');
function json(url, init) { return fetch(url, init).then(function(r) { return r.json(); }); }
function counter(name) { return fetch(ORIGIN + '/counter?name=' + name, {cache: 'no-store'}).then(function(r) { return r.text(); }).then(function(t) { return parseInt(t.split('\n')[0], 10); }); }

promise_test(function() {
  return fetch(ORIGIN + '/hello').then(function(r) {
    assert_equals(r.type, 'basic'); assert_equals(r.status, 200); assert_equals(r.statusText, 'OK'); assert_true(r.ok);
    assert_equals(r.url, ORIGIN + '/hello'); assert_false(r.redirected);
    assert_equals(r.headers.get('content-type'), 'text/plain; charset=utf-8');
    assert_equals(r.headers.get('content-length'), '5');
    assert_equals(r.body, null);
    return r.text();
  }).then(function(t) { assert_equals(t, 'hello'); });
}, 'fetch a same-origin resource');

promise_test(function() {
  return json(ORIGIN + '/echo?x=1', {headers: {'X-Custom': 'v1', 'Accept': 'text/x-test'}}).then(function(d) {
    assert_equals(d.method, 'GET'); assert_equals(d.path, '/echo?x=1');
    assert_equals(d.headers['x-custom'], 'v1'); assert_equals(d.headers['accept'], 'text/x-test');
    assert_regexp_match(d.headers['user-agent'], /Chrome/);
    assert_equals(d.headers['accept-language'], 'en-US,en;q=0.9');
    assert_equals(d.headers['referer'], document.URL.split('#')[0], 'default referrer is the document URL');
    assert_equals(d.headers['origin'], undefined, 'no Origin on a same-origin GET');
    assert_equals(d.headers['sec-fetch-mode'], 'cors');
    return json(ORIGIN + '/echo', {referrer: ''});
  }).then(function(d) {
    assert_equals(d.headers['referer'], undefined, 'referrer "" sends none');
    return json(ORIGIN + '/echo', {referrerPolicy: 'origin'});
  }).then(function(d) {
    assert_equals(d.headers['referer'], ORIGIN + '/', 'origin policy strips to the origin');
    return json(ORIGIN + '/echo', {referrerPolicy: 'no-referrer'});
  }).then(function(d) { assert_equals(d.headers['referer'], undefined); });
}, 'fetch request headers, referrer and policy');

promise_test(function() {
  // forbidden headers are dropped by the Headers guard, and never reach the server
  return json(ORIGIN + '/echo', {headers: {'Cookie': 'evil=1', 'Host': 'evil.test', 'Connection': 'x', 'X-Ok': 'y'}}).then(function(d) {
    assert_equals(d.headers['cookie'], undefined); assert_not_equals(d.headers['host'], 'evil.test'); assert_equals(d.headers['x-ok'], 'y');
  });
}, 'fetch drops forbidden request headers');

promise_test(function() {
  var results = {};
  function send(name, init) { return json(ORIGIN + '/fx/upload', init).then(function(d) { results[name] = d; }); }
  var fd = new FormData(); fd.append('k', 'v'); fd.append('f', new Blob(['file'], {type: 'text/plain'}), 'a.txt');
  return send('text', {method: 'POST', body: 'plain text é'})
    .then(function() { return send('json', {method: 'PUT', body: JSON.stringify({a: 1}), headers: {'Content-Type': 'application/json'}}); })
    .then(function() { return send('blob', {method: 'POST', body: new Blob(['bytes'], {type: 'application/x-b'})}); })
    .then(function() { return send('ab', {method: 'POST', body: new Uint8Array([0, 255, 10, 13]).buffer}); })
    .then(function() { return send('usp', {method: 'DELETE', body: new URLSearchParams({a: 'b c'})}); })
    .then(function() { return send('form', {method: 'POST', body: fd}); })
    .then(function() { return send('empty', {method: 'POST'}); })
    .then(function() { return send('patch', {method: 'PATCH', body: 'p'}); })
    .then(function() { return send('req', {}).then(function() { return fetch(new Request(ORIGIN + '/fx/upload', {method: 'POST', body: 'in request'})).then(function(r) { return r.json(); }); }); })
    .then(function(d) {
      assert_equals(results.text.method, 'POST'); assert_equals(results.text.body, 'plain text Ã©'); assert_equals(results.text.type, 'text/plain;charset=UTF-8');
      assert_equals(results.json.method, 'PUT'); assert_equals(results.json.type, 'application/json'); assert_equals(results.json.body, '{"a":1}');
      assert_equals(results.blob.type, 'application/x-b'); assert_equals(results.blob.length, 5);
      assert_equals(results.ab.length, 4); assert_equals(results.ab.type, ''); assert_equals(results.ab.body, '\u0000ÿ\n\r');
      assert_equals(results.usp.method, 'DELETE'); assert_equals(results.usp.body, 'a=b+c'); assert_equals(results.usp.type, 'application/x-www-form-urlencoded;charset=UTF-8');
      assert_regexp_match(results.form.type, /^multipart\/form-data; boundary=----WebKitFormBoundary/);
      assert_regexp_match(results.form.body, /name="f"; filename="a.txt"\r\nContent-Type: text\/plain\r\n\r\nfile\r\n/);
      assert_equals(results.empty.length, 0); assert_equals(results.patch.method, 'PATCH');
      assert_equals(d.body, 'in request');
    });
}, 'fetch request bodies and methods');

promise_test(function() {
  return fetch(ORIGIN + '/hello', {method: 'HEAD'}).then(function(r) { assert_equals(r.status, 200); assert_equals(r.headers.get('content-length'), '5'); return r.text(); })
    .then(function(t) { assert_equals(t, '', 'HEAD has no body'); return fetch(ORIGIN + '/empty-204'); })
    .then(function(r) { assert_equals(r.status, 204); assert_true(r.ok); return r.text(); })
    .then(function(t) { assert_equals(t, ''); return fetch(ORIGIN + '/fx/status?code=404&text=Gone%20Fishing'); })
    .then(function(r) { assert_equals(r.status, 404); assert_false(r.ok); assert_equals(r.statusText, 'Gone Fishing'); return r.text(); })
    .then(function(t) { assert_equals(t, 's404'); return fetch(ORIGIN + '/fx/status?code=500'); })
    .then(function(r) { assert_equals(r.status, 500); assert_false(r.ok); assert_equals(r.statusText, 'Internal Server Error'); });
}, 'fetch status codes and no-body responses');

promise_test(function() {
  return fetch(ORIGIN + '/redirect?to=/hello&code=302').then(function(r) {
    assert_true(r.redirected); assert_equals(r.url, ORIGIN + '/hello'); assert_equals(r.status, 200); assert_equals(r.type, 'basic');
    return fetch(ORIGIN + '/redirect-chain?n=4');
  }).then(function(r) { assert_true(r.redirected); assert_equals(r.url, ORIGIN + '/hello'); return r.text(); })
  .then(function(t) {
    assert_equals(t, 'hello');
    return json(ORIGIN + '/redirect?to=' + encodeURIComponent('/fx/upload') + '&code=307', {method: 'POST', body: 'keep me'});
  }).then(function(d) { assert_equals(d.method, 'POST'); assert_equals(d.body, 'keep me', '307 keeps method and body');
    return json(ORIGIN + '/redirect?to=' + encodeURIComponent('/fx/upload') + '&code=303', {method: 'POST', body: 'drop me'});
  }).then(function(d) { assert_equals(d.method, 'GET'); assert_equals(d.length, 0, '303 switches to GET and drops the body');
    return json(ORIGIN + '/redirect?to=' + encodeURIComponent('/fx/upload') + '&code=302', {method: 'POST', body: 'x'});
  }).then(function(d) { assert_equals(d.method, 'GET', '302 turns POST into GET');
    return fetch(ORIGIN + '/redirect?to=/hello#frag');
  }).then(function(r) { assert_equals(r.url, ORIGIN + '/hello', 'the response URL has no fragment'); });
}, 'fetch redirect: follow');

promise_test(function() {
  return fetch(ORIGIN + '/redirect?to=/hello&code=301', {redirect: 'manual'}).then(function(r) {
    assert_equals(r.type, 'opaqueredirect'); assert_equals(r.status, 0); assert_equals(r.statusText, ''); assert_false(r.ok);
    assert_equals(r.url, ORIGIN + '/redirect?to=/hello&code=301'); assert_equals([...r.headers].length, 0); assert_equals(r.body, null);
    return r.text();
  }).then(function(t) {
    assert_equals(t, '');
    return fetch(ORIGIN + '/redirect?to=/hello', {redirect: 'error'});
  }).then(function() { assert_unreached('redirect: error'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(ORIGIN + '/redirect-loop');
  }).then(function() { assert_unreached('a redirect loop'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch redirect: manual, error and loops');

promise_test(function() {
  return fetch(ORIGIN + '/hello', {redirect: 'manual'}).then(function(r) {
    assert_equals(r.type, 'basic', 'a non-redirect response in manual mode is not filtered');
    return fetch(ORIGIN + '/fx/status?code=302', {redirect: 'manual'});
  }).then(function(r) { assert_equals(r.type, 'basic', '302 without Location is not a redirect'); assert_equals(r.status, 302); });
}, 'fetch redirect: manual leaves non-redirects alone');

promise_test(function() {
  return fetch(ORIGIN + '/set-cookie?h=fxcookie=1;%20Path=/').then(function() {
    return fetch(ORIGIN + '/cookies');
  }).then(function(r) { return r.text(); }).then(function(t) {
    assert_regexp_match(t, /fxcookie=1/, 'same-origin default credentials send cookies');
    return fetch(ORIGIN + '/cookies', {credentials: 'omit'}).then(function(r) { return r.text(); });
  }).then(function(t) {
    assert_equals(t, '', 'credentials omit sends none');
    return fetch(ORIGIN + '/fx/multi-cookie', {credentials: 'omit'});
  }).then(function(r) {
    assert_equals(r.headers.get('set-cookie'), null, 'Set-Cookie is not exposed'); assert_equals(r.headers.getSetCookie().length, 0);
    return fetch(ORIGIN + '/cookies').then(function(r2) { return r2.text(); });
  }).then(function(t) { assert_false(/fxa=1/.test(t), 'omit also ignores Set-Cookie'); return fetch(ORIGIN + '/fx/multi-cookie'); })
  .then(function() { return fetch(ORIGIN + '/cookies').then(function(r) { return r.text(); }); })
  .then(function(t) { assert_regexp_match(t, /fxa=1/); assert_regexp_match(t, /fxb=2/); });
}, 'fetch credentials: same-origin and omit');

promise_test(function() {
  return fetch(OTHER + '/cors', {mode: 'cors'}).then(function(r) {
    assert_equals(r.type, 'cors'); assert_equals(r.status, 200);
    assert_equals(r.headers.get('x-secret'), null, 'non-exposed headers are filtered');
    assert_equals(r.headers.get('content-type'), 'text/plain', 'CORS-safelisted response headers stay');
    return r.text();
  }).then(function(t) {
    assert_equals(t, 'cors-body');
    return fetch(OTHER + '/cors?expose=X-Secret').then(function(r) { assert_equals(r.headers.get('x-secret'), '1', 'exposed via Access-Control-Expose-Headers'); });
  }).then(function() {
    return fetch(OTHER + '/cors?acao=&body=x');
  }).then(function() { assert_unreached('no Access-Control-Allow-Origin'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(OTHER + '/cors?acao=http://wrong.test');
  }).then(function() { assert_unreached('wrong ACAO'); }, function(e) { assert_true(e instanceof TypeError); return fetch(OTHER + '/cors?acao=*'); })
  .then(function(r) { assert_equals(r.type, 'cors', 'wildcard is fine without credentials'); });
}, 'fetch CORS: simple requests and response filtering');

promise_test(function() {
  return fetch(OTHER + '/cors?acao=*&acac=true', {credentials: 'include'}).then(function() { assert_unreached('wildcard with credentials'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(OTHER + '/cors', {credentials: 'include'});
  }).then(function() { assert_unreached('credentials need Access-Control-Allow-Credentials'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(OTHER + '/cors?acac=true', {credentials: 'include'});
  }).then(function(r) { assert_equals(r.type, 'cors'); assert_equals(r.status, 200); });
}, 'fetch CORS: credentials');

promise_test(function() {
  return fetch(OTHER + '/cors', {mode: 'no-cors'}).then(function(r) {
    assert_equals(r.type, 'opaque'); assert_equals(r.status, 0); assert_equals(r.statusText, ''); assert_false(r.ok);
    assert_equals(r.url, ''); assert_equals([...r.headers].length, 0); assert_equals(r.body, null);
    return r.text();
  }).then(function(t) {
    assert_equals(t, '', 'an opaque body reads empty');
    return fetch(OTHER + '/hello', {mode: 'no-cors'});
  }).then(function(r) { assert_equals(r.type, 'opaque', 'no CORS headers needed in no-cors'); assert_equals(r.status, 0);
    return fetch(ORIGIN + '/hello', {mode: 'no-cors'});
  }).then(function(r) { assert_equals(r.type, 'basic'); assert_equals(r.status, 200); return fetch(ORIGIN + '/hello', {mode: 'same-origin'}); })
  .then(function(r) { assert_equals(r.type, 'basic'); return fetch(OTHER + '/hello', {mode: 'same-origin'}); })
  .then(function() { assert_unreached('same-origin mode to another origin'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch no-cors (opaque) and same-origin modes');

promise_test(function() {
  return Promise.resolve().then(function() {
    return fetch(OTHER + '/fx/cors-put', {method: 'PUT', headers: {'X-Custom': 'yes', 'Content-Type': 'text/plain'}, body: 'put body'});
  }).then(function(r) {
    assert_equals(r.type, 'cors'); assert_equals(r.headers.get('x-visible'), 'seen'); assert_equals(r.headers.get('x-hidden'), null);
    return r.text();
  }).then(function(t) {
    assert_equals(t, 'PUT:put body');
    return json(ORIGIN + '/fx/preflight-log');
  }).then(function(log) {
    assert_equals(log['access-control-request-method'], 'PUT');
    assert_equals(log['access-control-request-headers'], 'x-custom', 'only CORS-unsafe headers are listed (content-type: text/plain is safe)');
    return fetch(OTHER + '/fx/cors-put', {method: 'DELETE', headers: {'Content-Type': 'application/json'}, body: '{}'});
  }).then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t, 'DELETE:{}');
    return json(ORIGIN + '/fx/preflight-log');
  }).then(function(log) {
    assert_equals(log['access-control-request-headers'], 'content-type', 'application/json needs a preflight');
    return fetch(OTHER + '/fx/cors-put', {method: 'PUT', headers: {'X-Not-Allowed': '1'}});
  }).then(function() { assert_unreached('header not allowed by the preflight'); }, function(e) { assert_true(e instanceof TypeError);
    return fetch(OTHER + '/fx/cors-put', {method: 'PATCH'});
  }).then(function() { assert_unreached('method not allowed by the preflight'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch CORS: preflighted requests');

promise_test(function() {
  return fetch(OTHER + '/cors?status=403&methods=PUT&headers=x-a', {method: 'PUT', headers: {'X-A': '1'}}).then(function() { assert_unreached('failed preflight'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(ORIGIN + '/counter?name=cors-main&reset=1');
  }).then(function() {
    return fetch(OTHER + '/cors?status=500&methods=PUT', {method: 'PUT', body: 'x'}).then(function() { assert_unreached(); }, function() {});
  }).then(function() { return counter('cors-main'); }).then(function(n) { assert_equals(n, 0, 'the main request is never sent after a failed preflight'); });
}, 'fetch CORS: a failed preflight blocks the request');

promise_test(function() {
  return fetch(ORIGIN + '/fx/redirect-cors?to=' + encodeURIComponent(OTHER + '/cors?acao=' + ORIGIN) + '&acao=' + ORIGIN).then(function(r) {
    assert_equals(r.type, 'cors'); assert_true(r.redirected); assert_equals(r.url, OTHER + '/cors?acao=' + ORIGIN);
    return fetch(ORIGIN + '/fx/redirect-cors?to=' + encodeURIComponent(OTHER + '/hello'));
  }).then(function() { assert_unreached('the redirect target has no ACAO'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch CORS: redirect to another origin');

promise_test(function() {
  var id = 'fx' + Math.random().toString(36).slice(2);
  var url = ORIGIN + '/cacheable?id=' + id + '&cc=max-age=60';
  return fetch(url).then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t, id + ':1:en-US,en;q=0.9');
    return fetch(url).then(function(r) { return r.text(); });
  }).then(function(t) {
    assert_equals(t.split(':')[1], '1', 'second fetch comes from the HTTP cache');
    return fetch(url, {cache: 'reload'}).then(function(r) { return r.text(); });
  }).then(function(t) {
    assert_equals(t.split(':')[1], '2', 'cache: reload goes to the network');
    return fetch(url, {cache: 'force-cache'}).then(function(r) { return r.text(); });
  }).then(function(t) { assert_equals(t.split(':')[1], '2', 'force-cache uses the (refreshed) entry');
    return fetch(ORIGIN + '/cacheable?id=' + id + 'none&cc=max-age=60', {cache: 'only-if-cached', mode: 'same-origin'});
  }).then(function() { assert_unreached('only-if-cached without an entry'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch cache modes');

promise_test(function() {
  return fetch(ORIGIN + '/gzip').then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t.length, 9000); assert_regexp_match(t, /^The quick brown fox/);
    return fetch(ORIGIN + '/br').then(function(r) { return r.text(); });
  }).then(function(t) { assert_regexp_match(t, /lazy dog\. $/);
    return fetch(ORIGIN + '/bad-gzip');
  }).then(function(r) { return r.text(); }).then(function() { assert_unreached('corrupt gzip'); }, function() {});
}, 'fetch decodes Content-Encoding');

promise_test(function() {
  return fetch(ORIGIN + '/fx/bytes?n=300000').then(function(r) { return r.arrayBuffer(); }).then(function(ab) {
    assert_equals(ab.byteLength, 300000);
    var u8 = new Uint8Array(ab);
    assert_equals(u8[255], 255); assert_equals(u8[256], 0); assert_equals(u8[299999], 299999 % 256);
    return fetch(ORIGIN + '/fx/bytes?n=10').then(function(r) { return r.bytes(); });
  }).then(function(u8) { assert_equals(u8.join(','), '0,1,2,3,4,5,6,7,8,9'); });
}, 'fetch large binary bodies');

promise_test(function() {
  return fetch(ORIGIN + '/fx/type?ct=application/json&body=' + encodeURIComponent('{"k":"é"}')).then(function(r) { return r.json(); }).then(function(j) {
    assert_equals(j.k, 'é');
    return fetch(ORIGIN + '/fx/type?ct=text/html&body=x').then(function(r) { return r.blob(); });
  }).then(function(b) { assert_equals(b.type, 'text/html'); assert_equals(b.size, 1);
    return fetch(ORIGIN + '/fx/headers?h=X-One:1&h=X-One:2&h=X-Two:three').then(function(r) { return r.headers; });
  }).then(function(h) { assert_equals(h.get('x-one'), '1, 2'); assert_equals(h.get('X-TWO'), 'three'); });
}, 'fetch response body types and headers');

promise_test(function() {
  var hello = 'sha256-LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=';
  return fetch(ORIGIN + '/hello', {integrity: hello}).then(function(r) { return r.text(); }).then(function(t) {
    assert_equals(t, 'hello');
    return fetch(ORIGIN + '/hello', {integrity: 'sha256-' + 'A'.repeat(43) + '='});
  }).then(function() { assert_unreached('mismatch'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch(OTHER + '/hello', {mode: 'no-cors', integrity: hello});
  }).then(function() { assert_unreached('an opaque response cannot satisfy integrity'); }, function(e) { assert_true(e instanceof TypeError); });
}, 'fetch integrity over http');

promise_test(function() {
  var big = new Uint8Array(70 * 1024);
  return fetch(ORIGIN + '/fx/upload', {method: 'POST', body: big, keepalive: true}).then(function() { assert_unreached('over the keepalive quota'); }, function(e) {
    assert_true(e instanceof TypeError);
    return json(ORIGIN + '/fx/upload', {method: 'POST', body: new Uint8Array(1000), keepalive: true});
  }).then(function(d) { assert_equals(d.length, 1000); });
}, 'fetch keepalive quota');

promise_test(function() {
  var ac = new AbortController();
  return counter('cors-main').then(function(before) {
    var p = fetch(OTHER + '/cors?body=never', {signal: ac.signal});
    ac.abort();
    return p.then(function() { assert_unreached(); }, function(e) {
      assert_equals(e.name, 'AbortError');
      return counter('cors-main').then(function(after) { assert_equals(after, before, 'an aborted fetch never reached the server'); });
    });
  });
}, 'fetch abort before the load starts leaves the server untouched');

promise_test(function() {
  return fetch(ORIGIN + '/echo', {headers: {'Authorization': 'Bearer t'}}).then(function(r) { return r.json(); }).then(function(d) {
    assert_equals(d.headers['authorization'], 'Bearer t');
    return fetch(ORIGIN + '/fx/auth', {headers: {Authorization: 'Basic dXNlcjpwdw=='}}).then(function(r) { return r.text(); });
  }).then(function(t) { assert_equals(t, 'user:pw'); return fetch(ORIGIN + '/fx/auth'); })
  .then(function(r) { assert_equals(r.status, 401); assert_equals(r.headers.get('www-authenticate'), 'Basic realm="fx"'); });
}, 'fetch Authorization header');

promise_test(function() {
  return fetch(ORIGIN + '/truncated').then(function(r) { return r.text(); }).then(function() { assert_unreached('truncated body'); }, function(e) {
    assert_true(e instanceof TypeError);
    return fetch('http://127.0.0.1:1/');
  }).then(function() { assert_unreached('connection refused'); }, function(e) { assert_true(e instanceof TypeError); assert_equals(e.message, 'Failed to fetch'); });
}, 'fetch network errors reject with TypeError');

promise_test(function() {
  return Promise.all([1, 2, 3, 4, 5, 6, 7, 8].map(function(i) { return fetch(ORIGIN + '/fx/type?ct=text/plain&body=' + i).then(function(r) { return r.text(); }); }))
    .then(function(ts) { assert_equals(ts.join(''), '12345678'); });
}, 'many concurrent fetches');

// A pending fetch survives garbage collection: the response promise is rooted until it settles (webapi.md pending
// activity). The allocation below is large enough to trigger several collections before the load completes.
function churn(n) {
  var kept = [];
  for (var i = 0; i < n; i++) { var o = {id: i, name: 'item' + i, tags: [i]}; o.self = o; kept.push(o); }
  return kept.length;
}
promise_test(function() {
  var called = 0;
  var p = fetch(ORIGIN + '/hello').then(function(r) { called++; return r.text(); });
  churn(6000);
  return p.then(function(t) { assert_equals(t, 'hello'); assert_equals(called, 1); });
}, 'a pending fetch().then() callback survives GC');

promise_test(function() {
  var done = 0;
  var all = [];
  for (var i = 0; i < 20; i++) all.push(fetch(ORIGIN + '/hello').then(function() { done++; }));
  churn(6000);
  return Promise.all(all).then(function() { assert_equals(done, 20); });
}, 'many pending fetches survive GC');

promise_test(function() {
  var ready = fetch(ORIGIN + '/hello');
  churn(6000);
  return ready.then(function(r) { return r.json().catch(function(e) { return e.name; }); }).then(function(n) {
    assert_equals(n, 'SyntaxError', 'a body that is not JSON rejects with SyntaxError');
  });
}, 'await fetch() after allocation');

promise_test(function() {
  var done = 0;
  var all = [];
  for (var i = 0; i < 3000; i++) all.push(new Response('[1,2,3]').json().then(function(v) { if (v.length === 3) done++; }));
  churn(6000);
  return Promise.all(all).then(function() { assert_equals(done, 3000); });
}, 'Response.json() promises settle under GC pressure');

promise_test(function() {
  var j = Response.json;
  var r = j({a: 1});
  assert_true(r instanceof Response, 'an unbound Response.json is still the static');
  assert_true(Response.json.call(undefined, {b: 2}) instanceof Response);
  return r.json().then(function(v) { assert_equals(v.a, 1); });
}, 'Response.json with a different receiver');

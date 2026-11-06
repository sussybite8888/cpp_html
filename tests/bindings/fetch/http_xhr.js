// XMLHttpRequest against tools/http_test_server.py (routes: tests/http_routes/webapi-fetch-xhr.py): methods and
// bodies, upload events, headers, CORS and credentials, timeouts, abort, redirects, response types, synchronous mode
// and error events. WPT counterparts: xhr/send-*, xhr/getallresponseheaders, xhr/access-control-*, xhr/timeout-*.
var ORIGIN = new URL(document.URL).origin;
var OTHER = ORIGIN.replace('127.0.0.1', 'localhost');

function run(method, url, opts) {
  opts = opts || {};
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), log = [], up = [];
    ['loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend'].forEach(function(t) {
      x.addEventListener(t, function() { log.push(t); });
      x.upload.addEventListener(t, function(e) { up.push(t + ':' + e.loaded + '/' + e.total); });
    });
    x.addEventListener('readystatechange', function() { log.push('rs' + x.readyState); });
    x.addEventListener('loadend', function() { resolve({x: x, log: log.join(','), up: up.join(',')}); });
    if (opts.username !== undefined) x.open(method, url, true, opts.username, opts.password); else x.open(method, url);
    if (opts.responseType) x.responseType = opts.responseType;
    if (opts.timeout) x.timeout = opts.timeout;
    if (opts.withCredentials) x.withCredentials = true;
    if (opts.override) x.overrideMimeType(opts.override);
    for (var h in (opts.headers || {})) x.setRequestHeader(h, opts.headers[h]);
    if (opts.before) opts.before(x);
    x.send(opts.body === undefined ? null : opts.body);
    if (opts.after) opts.after(x);
  });
}

promise_test(function() {
  return run('GET', ORIGIN + '/hello').then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs2,rs3,progress,rs4,progress,load,loadend');
    assert_equals(r.x.status, 200); assert_equals(r.x.statusText, 'OK'); assert_equals(r.x.responseText, 'hello');
    assert_equals(r.x.responseURL, ORIGIN + '/hello');
    assert_equals(r.x.getResponseHeader('CONTENT-TYPE'), 'text/plain; charset=utf-8');
    assert_equals(r.x.getAllResponseHeaders().split('\r\n').filter(function(l) { return /^(content-type|content-length)/.test(l); }).join('|'),
                  'content-length: 5|content-type: text/plain; charset=utf-8');
    assert_equals(r.up, '', 'no upload events without a body');
  });
}, 'XMLHttpRequest async GET');

promise_test(function() {
  return run('POST', ORIGIN + '/fx/upload', {body: 'upload body'}).then(function(r) {
    assert_equals(r.up, 'loadstart:0/11,progress:11/11,load:11/11,loadend:11/11', 'upload events precede the response');
    var d = JSON.parse(r.x.responseText);
    assert_equals(d.method, 'POST'); assert_equals(d.body, 'upload body'); assert_equals(d.type, 'text/plain;charset=UTF-8');
    return run('PUT', ORIGIN + '/fx/upload', {body: new Blob(['abc'], {type: 'x/y'}), headers: {'X-Extra': 'e'}});
  }).then(function(r) {
    var d = JSON.parse(r.x.responseText);
    assert_equals(d.method, 'PUT'); assert_equals(d.type, 'x/y'); assert_equals(d.length, 3);
    return run('POST', ORIGIN + '/fx/upload', {body: new URLSearchParams({a: '1'})});
  }).then(function(r) {
    assert_equals(JSON.parse(r.x.responseText).type, 'application/x-www-form-urlencoded;charset=UTF-8');
    var fd = new FormData(); fd.append('a', 'b');
    return run('POST', ORIGIN + '/fx/upload', {body: fd});
  }).then(function(r) {
    assert_regexp_match(JSON.parse(r.x.responseText).type, /^multipart\/form-data; boundary=/);
    return run('POST', ORIGIN + '/fx/upload', {body: new Uint8Array([1, 2, 3]), headers: {'Content-Type': 'application/x-custom'}});
  }).then(function(r) {
    var d = JSON.parse(r.x.responseText); assert_equals(d.type, 'application/x-custom'); assert_equals(d.length, 3);
    return run('POST', ORIGIN + '/fx/upload', {body: 'é', headers: {'Content-Type': 'text/plain;charset=latin1'}});
  }).then(function(r) {
    var d = JSON.parse(r.x.responseText); assert_equals(d.type, 'text/plain;charset=UTF-8', 'the charset of a string body is forced to UTF-8'); assert_equals(d.length, 2);
    return run('POST', ORIGIN + '/fx/upload', {body: document.implementation.createHTMLDocument('t')});
  }).then(function(r) {
    var d = JSON.parse(r.x.responseText); assert_equals(d.type, 'text/html;charset=UTF-8'); assert_regexp_match(d.body, /<title>t<\/title>/);
    return run('GET', ORIGIN + '/fx/upload', {body: 'ignored'});
  }).then(function(r) { assert_equals(JSON.parse(r.x.responseText).length, 0, 'GET sends no body'); assert_equals(r.up, '');
    return run('POST', ORIGIN + '/fx/upload', {body: ''});
  }).then(function(r) { assert_equals(JSON.parse(r.x.responseText).length, 0); assert_equals(r.up, '', 'an empty body fires no upload events'); });
}, 'XMLHttpRequest request bodies and upload events');

promise_test(function() {
  return run('GET', ORIGIN + '/echo', {headers: {'X-A': '1', 'x-a': '2', 'Accept': 'text/x'}, before: function(x) { x.setRequestHeader('Cookie', 'bad=1'); x.setRequestHeader('Host', 'bad'); }}).then(function(r) {
    var d = JSON.parse(r.x.responseText);
    assert_equals(d.headers['x-a'], '1, 2', 'same-named headers are combined'); assert_equals(d.headers['accept'], 'text/x');
    assert_equals(d.headers['cookie'], undefined); assert_not_equals(d.headers['host'], 'bad');
    assert_equals(d.headers['referer'], document.URL.split('#')[0]);
    return run('GET', ORIGIN + '/fx/headers?h=X-A:1&h=x-a:2&h=Set-Cookie:z=1&h=X-B:b');
  }).then(function(r) {
    assert_equals(r.x.getResponseHeader('x-a'), '1, 2');
    assert_equals(r.x.getResponseHeader('set-cookie'), null, 'Set-Cookie is hidden');
    var all = r.x.getAllResponseHeaders();
    assert_false(/set-cookie/i.test(all)); assert_regexp_match(all, /x-a: 1, 2\r\nx-b: b\r\n/);
    assert_equals(all.split('\r\n').filter(function(l) { return /[A-Z]/.test(l.split(':')[0]); }).length, 0, 'lowercase names');
  });
}, 'XMLHttpRequest request and response headers');

promise_test(function() {
  return run('GET', ORIGIN + '/fx/status?code=404&text=Missing').then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs2,rs3,progress,rs4,progress,load,loadend', '404 is a load, not an error');
    assert_equals(r.x.status, 404); assert_equals(r.x.statusText, 'Missing'); assert_equals(r.x.responseText, 's404');
    return run('GET', ORIGIN + '/empty-204');
  }).then(function(r) { assert_equals(r.x.status, 204); assert_equals(r.x.responseText, ''); assert_equals(r.log, 'rs1,loadstart,rs2,rs4,progress,load,loadend');
    return run('HEAD', ORIGIN + '/hello'); })
  .then(function(r) { assert_equals(r.x.status, 200); assert_equals(r.x.responseText, ''); assert_equals(r.x.getResponseHeader('content-length'), '5'); });
}, 'XMLHttpRequest status handling');

promise_test(function() {
  return run('GET', ORIGIN + '/redirect?to=' + encodeURIComponent('/fx/type?ct=text/plain&body=landed') + '&code=302').then(function(r) {
    assert_equals(r.x.responseText, 'landed'); assert_equals(r.x.status, 200);
    assert_equals(r.x.responseURL, ORIGIN + '/fx/type?ct=text/plain&body=landed', 'responseURL is the final URL');
    return run('GET', ORIGIN + '/redirect?to=/hello%23frag#ignored');
  }).then(function(r) { assert_equals(r.x.responseURL, ORIGIN + '/hello', 'without the fragment');
    return run('GET', ORIGIN + '/redirect-loop'); })
  .then(function(r) { assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend'); assert_equals(r.x.status, 0);
    return run('POST', ORIGIN + '/redirect?to=/fx/upload&code=307', {body: 'kept'}); })
  .then(function(r) { var d = JSON.parse(r.x.responseText); assert_equals(d.method, 'POST'); assert_equals(d.body, 'kept'); });
}, 'XMLHttpRequest redirects');

promise_test(function() {
  return run('GET', ORIGIN + '/set-cookie?h=xhrck=1;%20Path=/').then(function() { return run('GET', ORIGIN + '/cookies'); }).then(function(r) {
    assert_regexp_match(r.x.responseText, /xhrck=1/, 'same-origin XHR sends cookies');
    return run('GET', OTHER + '/cors?acao=' + ORIGIN + '&acac=true', {withCredentials: true});
  }).then(function(r) { assert_equals(r.x.status, 200); assert_true(r.x.withCredentials);
    return run('GET', OTHER + '/cors?acao=*', {withCredentials: true}); })
  .then(function(r) { assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend', 'wildcard ACAO with credentials is a network error'); assert_equals(r.x.status, 0);
    return run('GET', OTHER + '/cors?acao=' + ORIGIN, {withCredentials: true}); })
  .then(function(r) { assert_equals(r.x.status, 0, 'no Access-Control-Allow-Credentials'); });
}, 'XMLHttpRequest credentials and withCredentials');

promise_test(function() {
  return run('GET', OTHER + '/cors').then(function(r) {
    assert_equals(r.x.status, 200); assert_equals(r.x.responseText, 'cors-body');
    assert_equals(r.x.getResponseHeader('x-secret'), null, 'non-exposed header');
    assert_equals(r.x.getResponseHeader('content-type'), 'text/plain');
    assert_false(/x-secret/.test(r.x.getAllResponseHeaders()));
    return run('GET', OTHER + '/cors?expose=X-Secret');
  }).then(function(r) { assert_equals(r.x.getResponseHeader('x-secret'), '1');
    return run('GET', OTHER + '/cors?acao=');
  }).then(function(r) { assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend'); assert_equals(r.x.status, 0); assert_equals(r.x.responseText, ''); assert_equals(r.x.getAllResponseHeaders(), '');
    return run('PUT', OTHER + '/fx/cors-put', {body: 'p', headers: {'X-Custom': 'c'}}); })
  .then(function(r) { assert_equals(r.x.status, 200); assert_equals(r.x.responseText, 'PUT:p'); assert_equals(r.x.getResponseHeader('x-visible'), 'seen'); assert_equals(r.x.getResponseHeader('x-hidden'), null);
    return run('PUT', OTHER + '/fx/cors-put', {headers: {'X-Nope': '1'}}); })
  .then(function(r) { assert_equals(r.x.status, 0, 'header rejected by the preflight'); assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend'); });
}, 'XMLHttpRequest CORS');

promise_test(function() {
  return run('GET', ORIGIN + '/slow?ms=1500', {timeout: 150}).then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs4,timeout,loadend'); assert_equals(r.x.status, 0); assert_equals(r.x.readyState, 4);
    return run('GET', ORIGIN + '/slow?ms=50', {timeout: 5000});
  }).then(function(r) { assert_equals(r.x.status, 200); assert_equals(r.x.responseText, 'slow'); assert_equals(r.x.timeout, 5000);
    return run('POST', ORIGIN + '/slow?ms=1500', {timeout: 150, body: 'x'}); })
  .then(function(r) { assert_equals(r.up, 'loadstart:0/1,timeout:0/0,loadend:0/0', 'the upload sees the timeout too'); });
}, 'XMLHttpRequest timeout');

promise_test(function() {
  return run('GET', ORIGIN + '/hello', {after: function(x) { x.abort(); }}).then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs4,abort,loadend'); assert_equals(r.x.readyState, 0, 'abort() ends in UNSENT'); assert_equals(r.x.status, 0);
    return run('POST', ORIGIN + '/fx/upload', {body: 'x', after: function(x) { x.abort(); }});
  }).then(function(r) { assert_equals(r.up, 'loadstart:0/1,abort:0/0,loadend:0/0'); });
}, 'XMLHttpRequest abort');

promise_test(function() {
  return run('GET', 'http://127.0.0.1:1/').then(function(r) {
    assert_equals(r.log, 'rs1,loadstart,rs4,error,loadend'); assert_equals(r.x.status, 0); assert_equals(r.x.statusText, ''); assert_equals(r.x.responseText, '');
    return run('GET', ORIGIN + '/truncated');
  }).then(function(r) { assert_equals(r.x.status, 0, 'a truncated body is a network error'); assert_true(r.log.indexOf('error') >= 0);
    return run('GET', ORIGIN + '/bad-gzip'); })
  .then(function(r) { assert_true(r.log.indexOf('error') >= 0, 'corrupt content coding'); });
}, 'XMLHttpRequest network errors');

promise_test(function() {
  return run('GET', ORIGIN + '/fx/bytes?n=70000', {responseType: 'arraybuffer'}).then(function(r) {
    assert_equals(r.x.response.byteLength, 70000); assert_equals(new Uint8Array(r.x.response)[65535], 255);
    return run('GET', ORIGIN + '/fx/type?ct=text/x-t&body=blobby', {responseType: 'blob'});
  }).then(function(r) { assert_equals(r.x.response.type, 'text/x-t'); assert_equals(r.x.response.size, 6);
    return run('GET', ORIGIN + '/fx/json', {responseType: 'json'}); })
  .then(function(r) { assert_equals(r.x.response.b[2], 'x'); assert_equals(r.x.response.a, 1);
    return run('GET', ORIGIN + '/fx/xml', {responseType: 'document'}); })
  .then(function(r) {
    var d = r.x.response; assert_equals(d.getElementsByTagName('item').length, 2); assert_equals(d.getElementsByTagName('item')[1].getAttribute('id'), '2');
    assert_equals(d.URL, ORIGIN + '/fx/xml');
    return run('GET', ORIGIN + '/fx/html', {responseType: 'document'}); })
  .then(function(r) { var d = r.x.responseXML; assert_equals(d.getElementById('p').textContent, 'hello'); assert_equals(d.title, 't'); assert_equals(d.characterSet, 'UTF-8');
    return run('GET', ORIGIN + '/fx/html'); })
  .then(function(r) { assert_equals(r.x.responseXML, null, 'responseType "" does not parse HTML');
    return run('GET', ORIGIN + '/fx/xml'); })
  .then(function(r) { assert_equals(r.x.responseXML.documentElement.localName, 'root'); assert_regexp_match(r.x.responseText, /^<\?xml/);
    return run('GET', ORIGIN + '/fx/json', {override: 'text/plain'}); })
  .then(function(r) { assert_equals(r.x.responseText, '{"a":1,"b":[true,null,"x"]}');
    return run('GET', ORIGIN + '/fx/type?ct=text/plain;charset=iso-8859-1&hex=e9', {}); })
  .then(function(r) { assert_equals(r.x.responseText, 'é', 'the response charset decodes the text');
    return run('GET', ORIGIN + '/fx/type?ct=text/plain&body=%C3%A9', {override: 'text/plain;charset=windows-1252'}); })
  .then(function(r) { assert_equals(r.x.responseText, 'Ã©', 'overrideMimeType charset wins');
    return run('GET', ORIGIN + '/chunked'); })
  .then(function(r) { assert_equals(r.x.responseText, 'abcdefghi'); });
}, 'XMLHttpRequest response types over http');

promise_test(function() {
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), p = [];
    x.onprogress = function(e) { p.push([e.lengthComputable, e.loaded, e.total]); };
    x.onloadend = function() { resolve(p); };
    x.open('GET', ORIGIN + '/fx/bytes?n=1000'); x.send();
  }).then(function(p) {
    assert_equals(JSON.stringify(p[p.length - 1]), '[true,1000,1000]'); assert_true(p.length >= 1);
    return new Promise(function(resolve) {
      var x = new XMLHttpRequest(), states = [];
      x.onreadystatechange = function() { states.push(x.readyState + ':' + x.responseText.length); };
      x.onloadend = function() { resolve(states.join(',')); };
      x.open('GET', ORIGIN + '/hello'); x.send();
    });
  }).then(function(s) { assert_equals(s, '1:0,2:0,3:5,4:5', 'responseText grows with the state'); });
}, 'XMLHttpRequest progress and responseText per state');

test(function() {
  var x = new XMLHttpRequest();
  x.open('GET', ORIGIN + '/hello', false);
  x.send();
  assert_equals(x.status, 200); assert_equals(x.responseText, 'hello'); assert_equals(x.readyState, 4);
  assert_equals(x.getResponseHeader('content-length'), '5');
  var p = new XMLHttpRequest(); p.open('POST', ORIGIN + '/fx/upload', false); p.setRequestHeader('X-A', 'b'); p.send('sync body');
  assert_equals(JSON.parse(p.responseText).body, 'sync body');
  var c = new XMLHttpRequest(); c.open('GET', OTHER + '/cors', false); c.send(); assert_equals(c.responseText, 'cors-body');
  var bad = new XMLHttpRequest(); bad.open('GET', OTHER + '/cors?acao=', false);
  assert_throws_dom('NetworkError', function() { bad.send(); }, 'sync CORS failure');
  assert_equals(bad.readyState, 4); assert_equals(bad.status, 0);
  var down = new XMLHttpRequest(); down.open('GET', 'http://127.0.0.1:1/', false);
  assert_throws_dom('NetworkError', function() { down.send(); });
  var re = new XMLHttpRequest(); re.open('GET', ORIGIN + '/redirect?to=/hello', false); re.send(); assert_equals(re.responseURL, ORIGIN + '/hello');
}, 'XMLHttpRequest synchronous mode over http');

promise_test(function() {
  return run('GET', ORIGIN + '/fx/auth', {username: 'user', password: 'p w'}).then(function(r) {
    assert_equals(r.x.responseText, 'user:p w', 'open() credentials become Basic authorization');
    return run('GET', ORIGIN + '/fx/auth', {headers: {Authorization: 'Basic dTpw'}});
  }).then(function(r) { assert_equals(r.x.responseText, 'u:p'); return run('GET', ORIGIN + '/fx/auth'); })
  .then(function(r) { assert_equals(r.x.status, 401); assert_equals(r.x.getResponseHeader('WWW-Authenticate'), 'Basic realm="fx"'); });
}, 'XMLHttpRequest authentication');

promise_test(function() {
  // reusing one object for a second request resets everything
  return new Promise(function(resolve) {
    var x = new XMLHttpRequest(), n = 0;
    x.onloadend = function() {
      n++;
      if (n === 1) { assert_equals(x.responseText, 'hello'); x.open('GET', ORIGIN + '/fx/type?ct=text/plain&body=second'); assert_equals(x.responseText, ''); assert_equals(x.status, 0); assert_equals(x.getAllResponseHeaders(), ''); x.send(); }
      else resolve(x.responseText);
    };
    x.open('GET', ORIGIN + '/hello'); x.send();
  }).then(function(t) { assert_equals(t, 'second'); });
}, 'XMLHttpRequest object reuse');

promise_test(function() {
  return Promise.all([1, 2, 3, 4, 5, 6].map(function(i) { return run('GET', ORIGIN + '/fx/type?ct=text/plain&body=' + i); })).then(function(rs) {
    assert_equals(rs.map(function(r) { return r.x.responseText; }).join(''), '123456');
  });
}, 'many concurrent XMLHttpRequests');

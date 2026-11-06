// Objects created in an iframe's realm outlive the iframe: once the frame is retired its document (the
// execution context) is freed, and XHR / Request / Response must not touch it afterwards. The retired realm's own
// functions cannot run (the binding layer has no realm for them), so the objects are driven through the live
// realm's prototype functions, which is what script holding such an object does in practice.
function retiredFrame() {
  var iframe = document.createElement('iframe');
  document.body.appendChild(iframe);
  var w = iframe.contentWindow;
  var made = {
    xhrBare: new w.XMLHttpRequest(),
    xhrOpen: new w.XMLHttpRequest(),
    xhrAsync: new w.XMLHttpRequest(),
    req: new w.Request('data:,hello', {method: 'POST', body: 'payload'}),
    req2: new w.Request('data:,hello'),
    res: new w.Response('{"a":1}'),
    res2: new w.Response('text')
  };
  made.xhrOpen.open('GET', 'data:,x');
  made.xhrAsync.open('GET', 'data:,x', true);
  made.xhrAsync.send();   // in flight when the frame goes away
  iframe.remove();
  return made;
}
function later(ms) { return new Promise(function(r) { setTimeout(r, ms); }); }
var X = XMLHttpRequest.prototype;
function getter(proto, name) { return Object.getOwnPropertyDescriptor(proto, name).get; }
function setter(proto, name) { return Object.getOwnPropertyDescriptor(proto, name).set; }

promise_test(function() {
  var m = retiredFrame();
  return later(50).then(function() {
    assert_throws_dom('InvalidStateError', function() { X.open.call(m.xhrBare, 'GET', 'data:,x'); });
    assert_throws_dom('InvalidStateError', function() { X.send.call(m.xhrOpen); });
    assert_throws_dom('InvalidStateError', function() { X.open.call(m.xhrOpen, 'GET', 'data:,y'); });
    // These only read state; they must not crash.
    setter(X, 'timeout').call(m.xhrBare, 5);
    setter(X, 'responseType').call(m.xhrBare, 'text');
    assert_throws_dom('InvalidStateError', function() { X.setRequestHeader.call(m.xhrBare, 'x-a', 'b'); });
    X.abort.call(m.xhrBare);
    X.abort.call(m.xhrAsync);
  });
}, 'XMLHttpRequest from a retired iframe throws InvalidStateError and does not crash');

promise_test(function() {
  var m = retiredFrame();
  return later(50).then(function() {
    assert_equals(getter(Request.prototype, 'method').call(m.req), 'POST');
    assert_equals(getter(Request.prototype, 'url').call(m.req), 'data:,hello');
    assert_throws_js(TypeError, function() { Request.prototype.clone.call(m.req); });
    assert_equals(new Request(m.req2).url, 'data:,hello', 'a Request from the dead realm is read, not dereferenced');
    return Request.prototype.text.call(m.req2).then(function() { assert_unreached('detached body read'); },
                                                    function(e) { assert_true(e.name === 'TypeError'); });
  });
}, 'Request from a retired iframe: clone throws, reads reject, new Request(req) works');

promise_test(function() {
  var m = retiredFrame();
  return later(50).then(function() {
    assert_throws_js(TypeError, function() { Response.prototype.clone.call(m.res2); });
    assert_equals(getter(Response.prototype, 'status').call(m.res2), 200);
    return Response.prototype.json.call(m.res).then(function() { assert_unreached('detached body read'); },
                                                    function(e) { assert_true(e instanceof TypeError); });
  });
}, 'Response from a retired iframe: body reads reject, clone throws, accessors work');

promise_test(function() {
  var m = retiredFrame();
  return later(50).then(function() {
    // fetch() of a Request from the dead realm, issued from the live one: must not use the dead context.
    return fetch(m.req2).then(function(r) { return r.text(); }).then(function(t) { assert_equals(t, 'hello'); });
  });
}, 'fetch() of a Request created in a retired iframe');

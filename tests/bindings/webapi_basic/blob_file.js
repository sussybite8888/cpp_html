// Hand-ported from web-platform-tests/wpt FileAPI/ (Blob-constructor, Blob-slice, Blob-text/arrayBuffer/bytes,
// File-constructor, FileReader-event-handler-attributes, FileReader-readAsText/DataURL/ArrayBuffer/BinaryString,
// FileReader-multiple-reads, FileReader abort).
test(function() {
  var b = new Blob();
  assert_equals(b.size, 0); assert_equals(b.type, '');
  assert_equals(new Blob(['abc', new Uint8Array([100, 101]), new Blob(['f'])]).size, 6);
  assert_equals(new Blob(['é']).size, 2);
  assert_equals(new Blob(['\uD800']).size, 3, 'lone surrogate becomes U+FFFD');
  assert_equals(new Blob(['x'], {type: 'Text/HTML'}).type, 'text/html');
  assert_equals(new Blob(['x'], {type: 'aé'}).type, '', 'a non-ASCII type is dropped');
  assert_equals(new Blob(['a\r\nb\rc\n'], {endings: 'native'}).size, 6);
  assert_equals(new Blob(['a\r\nb'], {endings: 'transparent'}).size, 4);
  assert_equals(new Blob([new ArrayBuffer(3)]).size, 3);
  assert_equals(new Blob([new DataView(new ArrayBuffer(4), 1, 2)]).size, 2);
  assert_equals(new Blob([1, null, {}]).size, 1 + 4 + 15, 'parts are converted with ToString');
  assert_throws_js(TypeError, function() { new Blob('abc'); });
  assert_throws_js(TypeError, function() { new Blob(5); });
  assert_throws_js(TypeError, function() { new Blob([], {endings: 'bad'}); });
  assert_throws_js(TypeError, function() { Blob(); });
  assert_equals(Object.prototype.toString.call(b), '[object Blob]');
}, 'Blob constructor');

test(function() {
  var b = new Blob(['0123456789']);
  assert_equals(b.slice().size, 10);
  assert_equals(b.slice(2).size, 8);
  assert_equals(b.slice(-3).size, 3);
  assert_equals(b.slice(2, 5).size, 3);
  assert_equals(b.slice(5, 2).size, 0);
  assert_equals(b.slice(-100, 100).size, 10);
  assert_equals(b.slice(0, -2).size, 8);
  assert_equals(b.slice(0, 1, 'Text/X').type, 'text/x');
  assert_equals(b.slice(0, 1, 'bad\u0001').type, '');
  assert_equals(new Blob(['x'], {type: 'a/b'}).slice().type, '', 'slice drops the type unless given');
  assert_equals(b.slice(NaN, Infinity).size, 10);
  assert_equals(b.slice(2.9, 4.9).size, 2);
}, 'Blob.slice');

promise_test(function() {
  var b = new Blob(['héllo ', new Uint8Array([0xF0, 0x9F, 0x98, 0x80])]);
  return b.text().then(function(t) {
    assert_equals(t, 'héllo 😀');
    return b.arrayBuffer();
  }).then(function(ab) {
    assert_true(ab instanceof ArrayBuffer);
    assert_equals(ab.byteLength, 11);
    assert_equals(new Uint8Array(ab)[1], 0xC3);
    return b.bytes();
  }).then(function(u8) {
    assert_true(u8 instanceof Uint8Array);
    assert_equals(u8.length, 11);
    return new Blob([new Uint8Array([0xEF, 0xBB, 0xBF, 0x41, 0xFF])]).text();
  }).then(function(t) { assert_equals(t, 'A�', 'the BOM is removed and errors are replaced'); });
}, 'Blob.text, arrayBuffer and bytes');

test(function() {
  var f = new File(['abc'], 'a/b.txt', {type: 'text/plain', lastModified: 12345});
  assert_true(f instanceof Blob);
  assert_equals(f.name, 'a:b.txt');
  assert_equals(f.lastModified, 12345);
  assert_equals(f.size, 3); assert_equals(f.type, 'text/plain');
  assert_equals(f.webkitRelativePath, '');
  assert_equals(Object.prototype.toString.call(f), '[object File]');
  var now = Date.now();
  assert_less_than_equal(Math.abs(new File([], 'x').lastModified - now), 5000);
  assert_throws_js(TypeError, function() { new File(); });
  assert_throws_js(TypeError, function() { new File(['a']); });
  assert_equals(f.slice(1).size, 2);
  assert_false(f.slice(1) instanceof File);
}, 'File');

test(function() {
  var f = new File(['a'], 'x.txt');
  var list = structuredClone({blob: new Blob(['hello'], {type: 'text/x'}), file: f});
  assert_true(list.blob instanceof Blob);
  assert_equals(list.blob.size, 5); assert_equals(list.blob.type, 'text/x');
  assert_true(list.file instanceof File);
  assert_equals(list.file.name, 'x.txt');
  assert_equals(list.file.lastModified, f.lastModified);
}, 'Blob and File are serializable');

function readerEvents(reader, trace) {
  ['loadstart', 'progress', 'load', 'abort', 'error', 'loadend'].forEach(function(t) {
    reader.addEventListener(t, function(e) { trace.push(t + ':' + reader.readyState); });
  });
}

promise_test(function(t) {
  var r = new FileReader(), trace = [];
  assert_equals(r.readyState, FileReader.EMPTY);
  assert_equals(r.result, null); assert_equals(r.error, null);
  assert_equals(FileReader.LOADING, 1); assert_equals(FileReader.DONE, 2);
  assert_equals(r.onload, null);
  readerEvents(r, trace);
  return new Promise(function(resolve) {
    r.onloadend = resolve;
    r.readAsText(new Blob(['hé']));
    assert_equals(r.readyState, FileReader.LOADING);
    assert_equals(r.result, null);
    assert_throws_dom('InvalidStateError', function() { r.readAsText(new Blob(['x'])); });
  }).then(function() {
    assert_equals(r.readyState, FileReader.DONE);
    assert_equals(r.result, 'hé');
    assert_array_equals(trace, ['loadstart:1', 'progress:1', 'load:2', 'loadend:2']);
  });
}, 'FileReader event sequence');

promise_test(function() {
  function read(method, blob, enc) {
    return new Promise(function(resolve, reject) {
      var r = new FileReader();
      r.onload = function() { resolve(r.result); };
      r.onerror = reject;
      r[method](blob, enc);
    });
  }
  var latin = new Blob([new Uint8Array([0xE9])]);
  return Promise.all([
    read('readAsText', new Blob(['x€'])),
    read('readAsText', latin, 'iso-8859-1'),
    read('readAsText', new Blob([new Uint8Array([0xE9])], {type: 'text/plain;charset=windows-1252'})),
    read('readAsText', new Blob([new Uint8Array([0xEF, 0xBB, 0xBF, 0x41])])),
    read('readAsDataURL', new Blob(['hi'], {type: 'text/plain'})),
    read('readAsDataURL', new Blob(['hi'])),
    read('readAsDataURL', new Blob([])),
    read('readAsBinaryString', new Blob([new Uint8Array([0, 0xFF, 0x41])])),
    read('readAsArrayBuffer', new Blob(['abc'])),
  ]).then(function(r) {
    assert_equals(r[0], 'x€');
    assert_equals(r[1], 'é');
    assert_equals(r[2], 'é');
    assert_equals(r[3], 'A');
    assert_equals(r[4], 'data:text/plain;base64,aGk=');
    assert_equals(r[5], 'data:application/octet-stream;base64,aGk=');
    assert_equals(r[6], 'data:application/octet-stream;base64,');
    assert_equals(r[7], '\u0000ÿA');
    assert_true(r[8] instanceof ArrayBuffer);
    assert_equals(r[8].byteLength, 3);
  });
}, 'FileReader result types');

promise_test(function() {
  var big = new Blob([new Uint8Array(600 * 1024)]);
  var r = new FileReader(), loaded = [];
  return new Promise(function(resolve) {
    r.onprogress = function(e) { loaded.push(e.loaded); assert_true(e.lengthComputable); assert_equals(e.total, 600 * 1024); };
    r.onloadend = resolve;
    r.readAsArrayBuffer(big);
  }).then(function() {
    assert_array_equals(loaded, [262144, 524288, 614400]);
    assert_equals(r.result.byteLength, 614400);
  });
}, 'FileReader progress events per chunk');

promise_test(function() {
  var r = new FileReader(), trace = [];
  readerEvents(r, trace);
  r.abort();
  assert_equals(r.readyState, FileReader.EMPTY);
  assert_array_equals(trace, []);
  return new Promise(function(resolve) {
    r.onabort = function(e) { assert_equals(e.type, 'abort'); };
    r.onloadend = function() { setTimeout(resolve, 20); };
    r.readAsText(new Blob(['x']));
    r.abort();
    assert_equals(r.readyState, FileReader.DONE);
    assert_equals(r.result, null);
  }).then(function() {
    assert_array_equals(trace, ['abort:2', 'loadend:2'], 'no load events after abort');
    r.readAsText(new Blob(['y']));
    return new Promise(function(resolve) { r.onload = resolve; });
  }).then(function() { assert_equals(r.result, 'y', 'a reader can be reused'); });
}, 'FileReader abort');

test(function() {
  assert_throws_js(TypeError, function() { new FileReader().readAsText({}); });
  assert_throws_js(TypeError, function() { new FileReader().readAsText(); });
  var r = new FileReader(), f = function() {};
  r.onload = f; assert_equals(r.onload, f);
  r.onload = null; assert_equals(r.onload, null);
  assert_true(r instanceof EventTarget);
  var fl = new File(['a'], 'a');
  assert_equals(typeof FileList, 'function');
}, 'FileReader argument checks and handler attributes');

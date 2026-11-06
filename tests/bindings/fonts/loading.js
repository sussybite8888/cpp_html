// FIXTURE: tests/data/fonts/colr-test.ttf (1.9 KB, glyphs A-Y) as a data URL and as bytes.
var FONT_B64 = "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";
var FONT_URL = "data:font/ttf;base64," + FONT_B64;
function fontBytes() {  // base64 decoding by hand: atob is not part of this package
  var alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", out = [], bits = 0, n = 0;
  for (var i = 0; i < FONT_B64.length; i++) {
    var v = alphabet.indexOf(FONT_B64[i]);
    if (v < 0) continue;
    bits = (bits << 6) | v;
    n += 6;
    if (n >= 8) { n -= 8; out.push((bits >> n) & 255); bits &= (1 << n) - 1; }
  }
  return new Uint8Array(out);
}

// Loading through the document's fetcher and the events around it (Font Loading §2.4, §4.2-§4.4).

function collect(set, types) {
  var log = [];
  types.forEach(function(type) {
    set.addEventListener(type, function(e) {
      log.push(e.type + ':' + e.fontfaces.map(function(f) { return f.family; }).join(','));
    });
  });
  return log;
}

promise_test(function(t) {
  var f = new FontFace('Ld1', 'url(' + FONT_URL + ')');
  assert_equals(f.status, 'unloaded');
  var p = f.load();
  assert_equals(f.status, 'loading', 'load() starts the load synchronously');
  assert_equals(f.load(), p, 'load() returns the same promise');
  assert_equals(p, f.loaded);
  return p.then(function(v) {
    assert_equals(v, f);
    assert_equals(f.status, 'loaded');
  });
}, 'load() of a data: URL face');

promise_test(function(t) {
  var f = new FontFace('Ld2', 'url(data:font/ttf;base64,AAAA)');
  return promise_rejects_dom(t, 'NetworkError', f.load()).then(function() {
    assert_equals(f.status, 'error');
    return promise_rejects_dom(t, 'NetworkError', f.load(), 'an errored face keeps rejecting');
  });
}, 'a source that is not a font is a NetworkError');

promise_test(function(t) {
  var f = new FontFace('Ld3', 'url(data:font/ttf;base64,AAAA), url(' + FONT_URL + ')');
  return f.load().then(function() { assert_equals(f.status, 'loaded', 'the second source is used'); });
}, 'sources are tried in order');

promise_test(function(t) {
  var f = new FontFace('Ld4', 'url(nothing.eot) format("embedded-opentype"), url(' + FONT_URL + ') format("truetype")');
  return f.load().then(function() { assert_equals(f.status, 'loaded'); });
}, 'a source with an unsupported format() is skipped');

promise_test(function(t) {
  var f = new FontFace('Ld5', 'url(' + FONT_URL + ') tech(color-colrv1, variations)');
  return f.load().then(function() { assert_equals(f.status, 'loaded'); });
}, 'supported tech() values keep a source');

promise_test(function(t) {
  var f = new FontFace('Ld6', 'local("No Such Installed Font Name"), url(' + FONT_URL + ')');
  return f.load().then(function() { assert_equals(f.status, 'loaded', 'a missing local() font falls through'); });
}, 'local() falls through to the next source');

promise_test(function(t) {
  var set = document.fonts;
  var log = collect(set, ['loading', 'loadingdone', 'loadingerror']);
  var good = new FontFace('EvGood', 'url(' + FONT_URL + ')');
  var bad = new FontFace('EvBad', 'url(data:text/plain,nope)');
  set.add(good);
  set.add(bad);
  assert_equals(set.status, 'loaded', 'adding unloaded faces does not start loading');
  var ready0 = set.ready;
  good.load();
  bad.load().catch(function() {});
  assert_equals(set.status, 'loading');
  var ready1 = set.ready;
  assert_true(ready1 !== ready0 || ready0 !== undefined);
  return ready1.then(function(v) {
    assert_equals(v, set, 'ready resolves with the set');
    assert_equals(set.status, 'loaded');
    assert_array_equals(log, ['loading:', 'loadingdone:EvGood', 'loadingerror:EvBad']);
    set.delete(good);
    set.delete(bad);
  });
}, 'loading, loadingdone and loadingerror events and ready');

promise_test(function(t) {
  var set = document.fonts;
  var f = new FontFace('Hdl', 'url(' + FONT_URL + ')');
  set.add(f);
  var got = [];
  set.onloading = function(e) { got.push('onloading'); };
  set.onloadingdone = function(e) { got.push('onloadingdone'); assert_equals(e.fontfaces[0], f); };
  f.load();
  return set.ready.then(function() {
    assert_array_equals(got, ['onloading', 'onloadingdone']);
    set.onloading = set.onloadingdone = null;
    set.delete(f);
  });
}, 'event handler attributes fire');

promise_test(function(t) {
  var set = document.fonts;
  var latin = new FontFace('Split', 'url(' + FONT_URL + ')', {unicodeRange: 'U+0-7F'});
  var cyr = new FontFace('Split', 'url(' + FONT_URL + ')', {unicodeRange: 'U+400-4FF'});
  set.add(latin);
  set.add(cyr);
  assert_equals(set.check('16px Split', 'abc'), false, 'check() is false until the face is loaded');
  assert_equals(latin.status, 'unloaded', 'check() never starts a load');
  var p = set.load('16px Split', 'abc');
  assert_equals(latin.status, 'loading');
  assert_equals(cyr.status, 'unloaded', 'the face whose unicode-range does not cover the text stays unloaded');
  return p.then(function(faces) {
    assert_array_equals(faces, [latin]);
    assert_equals(set.check('16px Split', 'abc'), true);
    assert_equals(set.check('16px Split', 'abc Ж'), false);
    return set.load('16px Split', 'Ж');
  }).then(function(faces) {
    assert_array_equals(faces, [cyr]);
    assert_equals(set.check('16px Split', 'abc Ж'), true);
    set.delete(latin);
    set.delete(cyr);
  });
}, 'load() and check() filter faces by unicode-range');

promise_test(function(t) {
  var set = document.fonts;
  var regular = new FontFace('Wt', 'url(' + FONT_URL + ')', {weight: '400'});
  var bold = new FontFace('Wt', 'url(' + FONT_URL + ')', {weight: '700'});
  set.add(regular);
  set.add(bold);
  return set.load('bold 16px Wt').then(function(faces) {
    assert_array_equals(faces, [bold], 'style matching picks the bold face');
    assert_equals(regular.status, 'unloaded');
    return set.load('16px Wt');
  }).then(function(faces) {
    assert_array_equals(faces, [regular]);
    set.delete(regular);
    set.delete(bold);
  });
}, 'load() picks faces with CSS Fonts 4 style matching');

promise_test(function(t) {
  var set = document.fonts;
  var f = new FontFace('Fail', 'url(data:text/plain,x)');
  set.add(f);
  return promise_rejects_dom(t, 'NetworkError', set.load('12px Fail')).then(function() {
    assert_equals(f.status, 'error');
    set.delete(f);
  });
}, 'load() rejects when a matching face fails');

promise_test(function(t) {
  var set = document.fonts;
  var f = new FontFace('Del', 'url(' + FONT_URL + ')');
  set.add(f);
  var log = collect(set, ['loading', 'loadingdone']);
  f.load();
  assert_equals(set.status, 'loading');
  set.delete(f);
  return new Promise(function(resolve) { setTimeout(resolve, 20); }).then(function() {
    assert_equals(set.status, 'loaded', 'removing the only loading face ends the episode');
  });
}, 'deleting a loading face');

promise_test(function(t) {
  var f = new FontFace('Dup', fontBytes());
  var set = document.fonts;
  set.add(f);
  assert_equals(set.status, 'loaded', 'a loaded face does not start an episode');
  assert_equals(set.check('12px Dup'), true);
  return set.load('12px Dup').then(function(faces) {
    assert_array_equals(faces, [f]);
    set.delete(f);
  });
}, 'a face made from bytes is loaded when added');

// The sequence recorded from Chrome in tests/probes/style-fontfaceset/api.chrome.json ("state" rows).
promise_test(function(t) {
  var set = document.fonts;
  var f = new FontFace('S1', 'url(' + FONT_URL + ')');
  assert_equals(f.status + '|' + set.size + '|' + set.status, 'unloaded|0|loaded');
  var p = f.load();
  assert_equals(f.status, 'loading');
  assert_equals(f.load(), p);
  set.add(f);
  assert_equals(set.size + '|' + set.status, '1|loading', 'adding a loading face starts an episode');
  return p.then(function(v) {
    assert_equals(v, f);
    assert_equals(f.status + '|' + set.status, 'loaded|loading', 'the set switches to loaded in a later task');
    assert_equals(set.add(f), set);
    assert_equals(set.delete(f) + '|' + set.delete(f), 'true|false');
    var bad = new FontFace('S2', 'url(data:text/plain,x)');
    return bad.load().then(function() { assert_unreached('resolved'); }, function(e) {
      assert_equals(e.name + '|' + bad.status, 'NetworkError|error');
    });
  });
}, 'the state sequence Chrome records');

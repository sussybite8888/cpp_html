// HTMLImageElement: update the image data, load/error events, complete/naturalWidth/currentSrc, srcset/sizes, picture, decode(), Image().
// Scenarios follow web-platform-tests html/semantics/embedded-content/the-img-element (wpt@02f5da61), restated with data: URLs.
var RED1 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC';
var GREEN2x3 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAADCAIAAAA2iEnWAAAAD0lEQVR4nGNg+M8AQigUAD7WBfvYlYOaAAAAAElFTkSuQmCC';
var BLUE4 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAEElEQVR4nGNgYPiPhIjiAACOsw/xs6MvMwAAAABJRU5ErkJggg==';
var YELLOW8x6 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAGCAIAAABxZ0isAAAAEklEQVR4nGP4/58BK8IuSicJADXqX6HSQH1fAAAAAElFTkSuQmCC';
var CYAN30x20 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAB4AAAAUCAIAAAAVyRqTAAAAHklEQVR4nGNg+P+fVmjU6FGjR40eNXrU6FGjh6LRAKCtq42m0kBuAAAAAElFTkSuQmCC';
var BROKEN = 'data:image/png;base64,AAAA';
// Tests that need a connected tree use the page's <body>, which JS can reach once html-elements-core's wrappers are installed.
var ROOT = document.body || document.documentElement;
function connected(name, fn) { if (ROOT) test(fn, name); else test_skip_until('html-elements-core', name, fn); }

function tick() { return Promise.resolve(); }

promise_test(function() {
  var img = document.createElement('img');
  assert_true(img instanceof HTMLImageElement);
  assert_equals(img.complete, true, 'no src: complete');
  assert_equals(img.naturalWidth, 0);
  assert_equals(img.currentSrc, '');
  img.src = RED1;
  assert_equals(img.complete, false, 'Chrome completes a fresh data: URL in the update microtask, not in the setter');
  assert_equals(img.naturalWidth, 0);
  assert_equals(img.src, RED1);
  return tick().then(function() {
    assert_equals(img.complete, true);
    assert_equals(img.naturalWidth, 1);
    assert_equals(img.naturalHeight, 1);
    assert_equals(img.currentSrc, RED1);
    var second = new Image();
    second.src = RED1;
    assert_equals(second.complete, true, 'a source in the list of available images completes synchronously');
    assert_equals(second.naturalWidth, 1);
    assert_equals(second.currentSrc, RED1);
  });
}, 'img data: URL completes in the update microtask; available images are synchronous');

async_test(function(t) {
  var order = [];
  var a = new Image(), b = new Image();
  a.addEventListener('load', t.step_func(function() { order.push('a'); }));
  b.addEventListener('load', t.step_func(function() {
    order.push('b');
    assert_array_equals(order, ['a', 'b'], 'load events fire in the order the sources were set');
    t.done();
  }));
  a.src = GREEN2x3;
  b.src = BLUE4;
  assert_equals(order.length, 0, 'load is queued as a task, never synchronous');
}, 'load event is asynchronous and ordered');

async_test(function(t) {
  var img = new Image();
  var events = [];
  img.addEventListener('error', t.step_func(function() {
    events.push('error');
    assert_equals(img.complete, true, 'broken images are complete');
    assert_equals(img.naturalWidth, 0);
    assert_equals(img.currentSrc, BROKEN);
    assert_array_equals(events, ['error']);
    t.done();
  }));
  img.addEventListener('load', t.unreached_func('load must not fire for an undecodable image'));
  img.src = BROKEN;
}, 'undecodable image fires error');

async_test(function(t) {
  var img = new Image();
  img.addEventListener('error', t.step_func_done(function() {
    assert_equals(img.complete, true);
    assert_equals(img.currentSrc, '');
  }));
  img.src = '';
}, 'empty src fires error and is complete');

test(function() {
  var img = new Image();
  img.src = RED1;
  img.removeAttribute('src');
  assert_equals(img.complete, true);
  assert_equals(img.naturalWidth, 0);
}, 'removing src is complete');

test(function() {
  var img = new Image(30, 40);
  assert_equals(img.width, 30); assert_equals(img.height, 40);
  assert_equals(img.getAttribute('width'), '30');
  assert_true(img.ownerDocument === document);
  var none = new Image();
  assert_false(none.hasAttribute('width'));
  assert_equals(Image.length, 0);
  assert_throws_js(TypeError, function() { HTMLImageElement(); });
}, 'Image() factory');

promise_test(function() {
  var img = document.createElement('img');
  img.setAttribute('srcset', RED1 + ' 1x, ' + GREEN2x3 + ' 2x');
  return tick().then(function() {
    // data: URLs are preferred and the highest density wins (Blink; tests/probes/html-elements-embedded/images.chrome.json).
    assert_equals(img.currentSrc, GREEN2x3);
    assert_equals(img.naturalWidth, 1, '2px at 2x');
    assert_equals(img.naturalHeight, 1, '3px at 2x truncates 1.5');
  });
}, 'srcset with data: URLs picks the highest density, naturalWidth is density-corrected and truncated');

promise_test(function() {
  var img = document.createElement('img');
  img.sizes = '8px';
  img.srcset = RED1 + ' 1w, ' + YELLOW8x6 + ' 8w';
  return tick().then(function() {
    assert_equals(img.currentSrc, YELLOW8x6);
    img.sizes = '(min-width: 1px) 4px, 100vw';
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, YELLOW8x6, '8w / 4px = 2x');
    assert_equals(img.naturalWidth, 4, 'density-corrected natural width: 8px at 2x');
    assert_equals(img.naturalHeight, 3);
  });
}, 'sizes with width descriptors');

promise_test(function() {
  var img = document.createElement('img');
  img.src = RED1;
  img.srcset = GREEN2x3 + ' 2x';
  return tick().then(function() {
    assert_equals(img.currentSrc, GREEN2x3, 'among data: URLs the highest density wins');
    img.srcset = 'bogus 1q';
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, RED1, 'an unusable srcset falls back to src');
  });
}, 'src and srcset together');

promise_test(function() {
  var pic = document.createElement('picture');
  var s1 = document.createElement('source');
  s1.srcset = GREEN2x3; s1.media = '(min-width: 99999px)';
  var s2 = document.createElement('source');
  s2.srcset = BLUE4; s2.type = 'image/foo';
  var s3 = document.createElement('source');
  s3.srcset = YELLOW8x6; s3.type = 'image/png';
  var img = document.createElement('img');
  img.src = RED1;
  var late = document.createElement('source'); late.srcset = CYAN30x20;
  pic.append(s1, s2, s3, img);
  return tick().then(function() {
    assert_equals(img.currentSrc, YELLOW8x6, 'media mismatch and unsupported type are skipped');
    s3.type = 'image/foo';
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, RED1, 'changing type re-selects');
    s3.type = '';
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, YELLOW8x6);
    s3.remove();
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, RED1, 'removing the chosen source re-selects');
    pic.append(late);
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, RED1, 'sources after the img are ignored');
    pic.prepend(late);
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, CYAN30x20);
    img.remove();
    return tick();
  }).then(function() {
    assert_equals(img.currentSrc, RED1, 'leaving the picture re-selects from the img itself');
  });
}, '<picture> source selection and relevant mutations');

promise_test(function() {
  var ok = new Image(); ok.src = BLUE4;
  var bad = new Image(); bad.src = BROKEN;
  var none = new Image();
  return ok.decode().then(function(v) {
    assert_equals(v, undefined);
    return bad.decode().then(function() { assert_unreached('decoding a broken image must reject'); }, function(e) {
      assert_true(e instanceof DOMException); assert_equals(e.name, 'EncodingError');
      return none.decode().then(function() { assert_unreached('no src'); }, function(e2) { assert_equals(e2.name, 'EncodingError'); });
    });
  });
}, 'decode() resolves for good images and rejects with EncodingError');

test(function() {
  var img = document.createElement('img');
  img.setAttribute('src', 'x.png');
  assert_equals(img.src, 'x.png', 'an unresolvable URL (about:blank base) reflects the attribute value');
  img.setAttribute('src', '  http://a.test/dir/../y.png ');
  assert_equals(img.src, 'http://a.test/y.png', 'the URL is stripped and normalised');
  img.src = 'z.png';
  assert_equals(img.getAttribute('src'), 'z.png');
  assert_equals(img.crossOrigin, null);
  img.crossOrigin = 'use-credentials'; assert_equals(img.crossOrigin, 'use-credentials');
  img.crossOrigin = 'anything'; assert_equals(img.crossOrigin, 'anonymous');
  img.crossOrigin = ''; assert_equals(img.crossOrigin, 'anonymous');
  img.crossOrigin = null; assert_equals(img.crossOrigin, null); assert_false(img.hasAttribute('crossorigin'));
  assert_equals(img.loading, 'auto'); img.loading = 'LAZY'; assert_equals(img.loading, 'lazy'); img.loading = 'x'; assert_equals(img.loading, 'auto'); img.loading = 'eager'; assert_equals(img.loading, 'eager');
  assert_equals(img.decoding, 'auto'); img.decoding = 'Sync'; assert_equals(img.decoding, 'sync');
  assert_equals(img.fetchPriority, 'auto'); img.fetchPriority = 'high'; assert_equals(img.fetchPriority, 'high');
  assert_equals(img.referrerPolicy, ''); img.referrerPolicy = 'origin'; assert_equals(img.referrerPolicy, 'origin'); img.referrerPolicy = 'bogus'; assert_equals(img.referrerPolicy, '');
  img.alt = 'a'; img.useMap = '#m'; img.isMap = true; img.hspace = 3; img.vspace = 4; img.name = 'n'; img.border = '1';
  assert_equals(img.getAttribute('usemap'), '#m'); assert_true(img.hasAttribute('ismap')); assert_equals(img.getAttribute('hspace'), '3');
  img.width = 12; img.height = 7; assert_equals(img.getAttribute('width'), '12'); assert_equals(img.width, 12); assert_equals(img.height, 7);
}, 'img reflection');

promise_test(function() {
  var c = document.createElement('img');
  c.src = BLUE4;
  var d = c.cloneNode(false);
  return tick().then(function() {
    assert_equals(d.naturalWidth, 4, 'a clone loads its image');
    assert_equals(d.currentSrc, BLUE4);
  });
}, 'cloneNode loads the clone');

connected('document.images and connected loading', function() {
  var c = document.createElement('img');
  c.src = GREEN2x3;
  ROOT.appendChild(c);
  assert_true(Array.prototype.indexOf.call(document.getElementsByTagName('img'), c) >= 0);
  c.remove();
});

promise_test(function() {
  var doc = document.implementation.createHTMLDocument('');
  var img = doc.createElement('img');
  img.src = RED1;
  return tick().then(function() {
    assert_equals(img.complete, false, 'documents without a browsing context do not load images');
    assert_equals(img.naturalWidth, 0);
    var adopted = document.adoptNode(img);
    return tick().then(function() { assert_equals(adopted.naturalWidth, 1, 'adoption into the page starts the load'); });
  });
}, 'inert documents defer loading until adopted');

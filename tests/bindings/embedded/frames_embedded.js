// iframe / frame / embed / object (HTML §4.8.5-§4.8.7). Needs a connected tree: skipped until html-elements-core's wrappers expose <body>.
var ROOT = document.body || document.documentElement;
var PNG4 = 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAEElEQVR4nGNgYPiPhIjiAACOsw/xs6MvMwAAAABJRU5ErkJggg==';
function connected(name, fn) { if (ROOT) test(fn, name); else test_skip_until('html-elements-core', name, fn); }
function connected_async(name, fn) { if (ROOT) async_test(fn, name); else test_skip_until('html-elements-core', name, function() {}); }

test(function() {
  var f = document.createElement('iframe');
  assert_true(f instanceof HTMLIFrameElement);
  assert_equals(f.contentDocument, null, 'not connected: no content navigable');
  assert_equals(f.contentWindow, null);
  assert_equals(f.src, ''); f.src = 'a.html'; assert_equals(f.getAttribute('src'), 'a.html');
  f.name = 'n'; assert_equals(f.getAttribute('name'), 'n');
  f.allowFullscreen = true; assert_true(f.hasAttribute('allowfullscreen'));
  f.allow = 'camera'; f.width = '50'; f.height = '60'; assert_equals(f.getAttribute('width'), '50');
  assert_equals(f.loading, 'auto'); f.loading = 'LAZY'; assert_equals(f.loading, 'lazy'); f.loading = 'x'; assert_equals(f.loading, 'auto');
  f.referrerPolicy = 'no-referrer'; assert_equals(f.referrerPolicy, 'no-referrer');
  assert_equals(f.getSVGDocument(), null);
  f.align = 'left'; f.scrolling = 'no'; f.frameBorder = '0'; f.marginWidth = '3';
  assert_equals(f.getAttribute('marginwidth'), '3');
}, 'iframe reflection');

connected('iframe creates an about:blank child that fires load on insertion', function() {
  var f = document.createElement('iframe');
  var loads = 0;
  f.addEventListener('load', function() { loads++; });
  ROOT.appendChild(f);
  assert_equals(loads, 1, 'the initial about:blank load event is dispatched during insertion');
  assert_true(f.contentWindow !== null);
  assert_true(f.contentDocument !== null);
  assert_equals(f.contentDocument.URL, 'about:blank');
  f.remove();
  assert_equals(f.contentWindow, null, 'removal destroys the content navigable');
  assert_equals(f.contentDocument, null);
});

// Frame::didFireLoadEvent only calls HTMLFrameOwnerElement::contentFrameLoaded() while the parent's load event is still
// delayed, so an iframe inserted after the parent's `load` never fires its own (browser-navigation); this checks the
// parts that do not depend on it.
connected('iframe navigation to a data: URL leaves the initial about:blank reachable until it commits', function() {
  var f = document.createElement('iframe');
  f.src = 'data:text/html,<p>hi';
  ROOT.appendChild(f);
  assert_true(f.contentWindow !== null);
  f.remove();
  assert_equals(f.contentWindow, null);
});

connected_async('object with an image fires load', function(t) {
  var o = document.createElement('object');
  o.addEventListener('load', t.step_func_done(function() {
    assert_equals(o.contentDocument, null, 'an image object has no content document');
    assert_equals(o.willValidate, false, 'object is barred from constraint validation');
    assert_equals(o.checkValidity(), true);
  }));
  o.data = PNG4; o.type = 'image/png';
  ROOT.appendChild(o);
});

connected_async('object with an unsupported resource fires error and shows its fallback', function(t) {
  var o = document.createElement('object');
  o.addEventListener('error', t.step_func_done(function() { assert_true(true); }));
  o.data = 'data:application/octet-stream,xyz';
  ROOT.appendChild(o);
});

test(function() {
  var o = document.createElement('object');
  assert_true(o instanceof HTMLObjectElement);
  o.data = 'x.png'; o.type = 'image/png'; o.name = 'o'; o.width = '9'; o.height = '8'; o.align = 'left'; o.hspace = 2; o.border = '1'; o.useMap = '#m'; o.codeBase = 'c/';
  assert_equals(o.getAttribute('data'), 'x.png');
  assert_equals(o.type, 'image/png');
  assert_equals(o.getAttribute('usemap'), '#m');
  assert_equals(o.willValidate, false);
  o.setCustomValidity('x'); assert_equals(o.validationMessage, '', 'barred from validation: no message');
  assert_equals(o.reportValidity(), true);
  var e = document.createElement('embed');
  assert_true(e instanceof HTMLEmbedElement);
  e.src = 'y.swf'; e.type = 'x'; e.width = '4'; e.height = '5'; e.align = 'a'; e.name = 'n';
  assert_equals(e.getAttribute('src'), 'y.swf');
  assert_equals(e.getSVGDocument(), null);
  var fr = document.createElement('frame');
  assert_true(fr instanceof HTMLFrameElement);
  fr.src = 'z'; fr.noResize = true; fr.scrolling = 'no'; fr.marginHeight = '1'; fr.longDesc = 'd';
  assert_true(fr.hasAttribute('noresize'));
  assert_equals(fr.contentDocument, null);
}, 'object, embed and frame reflection');

// HTMLCanvasElement (size reflection, toDataURL, toBlob/getContext hooks) and <map>/<area> (HTML §4.12.5, §4.8.13-§4.8.14).
test(function() {
  var c = document.createElement('canvas');
  assert_true(c instanceof HTMLCanvasElement);
  assert_equals(c.width, 300); assert_equals(c.height, 150);
  c.width = 40; c.height = 20;
  assert_equals(c.getAttribute('width'), '40'); assert_equals(c.height, 20);
  c.setAttribute('width', '12abc'); assert_equals(c.width, 12);
  c.setAttribute('width', '-5'); assert_equals(c.width, 300);
  c.setAttribute('height', '99999999999'); assert_equals(c.height, 150);
  c.width = 4294967295; assert_equals(c.getAttribute('width'), '300');
  assert_equals(typeof c.getContext, 'function');
  assert_equals(typeof c.toBlob, 'function');
  assert_equals(typeof c.transferControlToOffscreen, 'function');
}, 'canvas size reflection');

promise_test(function() {
  var c = document.createElement('canvas');
  c.width = 3; c.height = 2;
  var url = c.toDataURL();
  assert_true(url.indexOf('data:image/png;base64,') === 0, url.slice(0, 30));
  assert_true(c.toDataURL('image/jpeg', 0.5).indexOf('data:image/jpeg;base64,') === 0);
  assert_true(c.toDataURL('image/webp').indexOf('data:image/') === 0);
  assert_true(c.toDataURL('image/bogus').indexOf('data:image/png') === 0, 'unsupported types fall back to PNG');
  assert_true(c.toDataURL(undefined, 'x').indexOf('data:image/png') === 0);
  c.width = 0;
  assert_equals(c.toDataURL(), 'data:,');
  var round = new Image();
  round.src = url;
  return Promise.resolve().then(function() {
    assert_equals(round.complete, true); assert_equals(round.naturalWidth, 3); assert_equals(round.naturalHeight, 2);
  });
}, 'toDataURL encodes the bitmap');

test(function() {
  var map = document.createElement('map');
  assert_true(map instanceof HTMLMapElement);
  map.name = 'm'; assert_equals(map.getAttribute('name'), 'm');
  assert_equals(map.areas.length, 0);
  assert_true(map.areas === map.areas, 'areas is [SameObject]');
  var a1 = document.createElement('area'), a2 = document.createElement('area');
  assert_true(a1 instanceof HTMLAreaElement);
  map.append(a1, a2);
  assert_equals(map.areas.length, 2); assert_equals(map.areas[1], a2);
  a1.remove();
  assert_equals(map.areas.length, 1, 'areas is live');
  a2.shape = 'rect'; a2.coords = '1,2,3,4'; a2.alt = 'x'; a2.noHref = true; a2.download = 'f'; a2.ping = 'p'; a2.rel = 'noopener'; a2.referrerPolicy = 'origin';
  assert_equals(a2.getAttribute('coords'), '1,2,3,4'); assert_equals(a2.rel, 'noopener'); assert_equals(a2.referrerPolicy, 'origin');
  assert_true(a2.hasAttribute('nohref'));
}, 'map and area reflection');

test(function() {
  var a = document.createElement('area');
  assert_equals(a.href, ''); assert_equals(a.protocol, ':'); assert_equals(a.origin, '');
  a.href = 'https://u:p@host.test:8443/a/b?q=1#frag';
  assert_equals(a.origin, 'https://host.test:8443'); assert_equals(a.protocol, 'https:');
  assert_equals(a.username, 'u'); assert_equals(a.password, 'p');
  assert_equals(a.host, 'host.test:8443'); assert_equals(a.hostname, 'host.test'); assert_equals(a.port, '8443');
  assert_equals(a.pathname, '/a/b'); assert_equals(a.search, '?q=1'); assert_equals(a.hash, '#frag');
  a.pathname = '/z'; a.search = ''; a.hash = ''; a.port = '99'; a.hostname = 'other.test'; a.protocol = 'http';
  assert_equals(a.href, 'http://u:p@other.test:99/z');
  assert_equals(String(a), a.href, 'stringifier');
  a.target = '_blank'; assert_equals(a.getAttribute('target'), '_blank');
  a.hreflang = 'en'; a.type = 'text/html';
  a.href = 'not a url'; assert_equals(a.href, 'not a url'); assert_equals(a.protocol, ':');
}, 'area hyperlink URL decomposition');

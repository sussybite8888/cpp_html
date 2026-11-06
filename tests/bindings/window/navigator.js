// Navigator (HTML §8.9.1) with Chrome's identity. tests/probes/browser-core/window_values.chrome.json has Chrome's values;
// webdriver differs on purpose (Chrome under CDP says true, ARCHITECTURE.md §15 says false).
test(function() {
  assert_true(navigator instanceof Navigator);
  assert_equals(navigator, window.navigator);
  assert_equals(navigator, clientInformation);
  assert_equals(navigator.appCodeName, 'Mozilla');
  assert_equals(navigator.appName, 'Netscape');
  assert_equals(navigator.platform, 'MacIntel');
  assert_equals(navigator.product, 'Gecko');
  assert_equals(navigator.productSub, '20030107');
  assert_equals(navigator.vendor, 'Google Inc.');
  assert_equals(navigator.vendorSub, '');
  assert_equals(navigator.language, 'en-US');
  assert_equals(navigator.onLine, true);
  assert_equals(navigator.cookieEnabled, true);
  assert_equals(navigator.pdfViewerEnabled, true);
  assert_equals(navigator.hardwareConcurrency, 8);
  assert_equals(navigator.webdriver, false);
  assert_equals(navigator.maxTouchPoints, 0);
  assert_equals(navigator.javaEnabled(), false);
  assert_regexp_match(navigator.userAgent, /^Mozilla\/5\.0 \(Macintosh; Intel Mac OS X 10_15_7\) AppleWebKit\/537\.36 \(KHTML, like Gecko\) Chrome\/\d+\.0\.0\.0 Safari\/537\.36$/);
  assert_equals('Mozilla/' + navigator.appVersion, navigator.userAgent);
  assert_false('oscpu' in navigator);
  assert_false('taintEnabled' in navigator);
  assert_equals(typeof navigator.sendBeacon, 'function');
}, 'NavigatorID and friends');

test(function() {
  assert_array_equals(navigator.languages, ['en-US', 'en']);
  assert_true(Object.isFrozen(navigator.languages));
  assert_equals(navigator.languages, navigator.languages);
}, 'languages is one frozen array');

test(function() {
  const p = navigator.plugins;
  assert_equals(p, navigator.plugins);
  assert_equals(p.length, 5);
  assert_equals(String(p), '[object PluginArray]');
  assert_equals(p[0].name, 'PDF Viewer');
  assert_equals(p.item(4).name, 'WebKit built-in PDF');
  assert_equals(p.item(5), null);
  assert_equals(p['Chrome PDF Viewer'], p[1]);
  assert_equals(p.namedItem('nope'), null);
  assert_equals(p[0].filename, 'internal-pdf-viewer');
  assert_equals(p[0].description, 'Portable Document Format');
  assert_equals(p[0].length, 2);
  assert_equals(p[0][0].type, 'application/pdf');
  assert_equals(p[0].namedItem('text/pdf').type, 'text/pdf');
  assert_equals(p.refresh(), undefined);
  const m = navigator.mimeTypes;
  assert_equals(m.length, 2);
  assert_equals(m[0], p[0][0]);
  assert_equals(m['text/pdf'].suffixes, 'pdf');
  assert_equals(m[1].enabledPlugin, p[0]);
  assert_array_equals(Array.from(p).map((x) => x.name), ['PDF Viewer', 'Chrome PDF Viewer', 'Chromium PDF Viewer', 'Microsoft Edge PDF Viewer', 'WebKit built-in PDF']);
}, 'plugins and mimeTypes: the PDF viewer list');

test(function() {
  const a = navigator.userActivation;
  assert_true(a instanceof UserActivation);
  assert_equals(a, navigator.userActivation);
  assert_equals(a.hasBeenActive, false);
  assert_equals(a.isActive, false);
}, 'userActivation without a gesture');

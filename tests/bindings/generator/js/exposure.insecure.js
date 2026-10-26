// [SecureContext] (WebIDL section 3.3.17) in a non-secure http: document: the runner gives files named
// *.insecure.js an http://insecure.test/ document.

test(() => {
  assert_false('TestSecureOnly' in globalThis, 'a [SecureContext] interface is not exposed');
  assert_false('secureOnly' in TestThing.prototype, 'a [SecureContext] member is not installed');
  assert_true('TestThing' in globalThis);
  assert_equals(contextUrl, 'http://insecure.test/page.html');
}, '[SecureContext] in a non-secure context');

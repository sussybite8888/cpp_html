// Web Crypto subset: getRandomValues in place, randomUUID, SubtleCrypto.digest (NIST vectors) and the operations that
// reject with NotSupportedError.
const hex = (buffer) => [...new Uint8Array(buffer)].map((b) => b.toString(16).padStart(2, '0')).join('');
const enc = (s) => new TextEncoder().encode(s);

test(() => {
  assert_equals(crypto, window.crypto);
  assert_equals(Object.prototype.toString.call(crypto), '[object Crypto]');
  assert_equals(crypto.subtle, crypto.subtle, '[SameObject]');
  assert_equals(Object.prototype.toString.call(crypto.subtle), '[object SubtleCrypto]');
  assert_true(crypto.subtle instanceof SubtleCrypto);
}, 'crypto and crypto.subtle');

test(() => {
  for (const T of [Int8Array, Uint8Array, Uint8ClampedArray, Int16Array, Uint16Array, Int32Array, Uint32Array, BigInt64Array, BigUint64Array]) {
    const a = new T(16);
    assert_equals(crypto.getRandomValues(a), a, T.name + ': the argument itself is returned');
    assert_true(new Uint8Array(a.buffer).some((b) => b !== 0), T.name + ': filled in place');
  }
  const buffer = new Uint8Array(32);
  const view = buffer.subarray(8, 16);
  crypto.getRandomValues(view);
  assert_array_equals([...buffer.subarray(0, 8)], [0, 0, 0, 0, 0, 0, 0, 0], 'only the view is filled');
  assert_array_equals([...buffer.subarray(16)], new Array(16).fill(0));
  assert_throws_dom('TypeMismatchError', () => crypto.getRandomValues(new DataView(new ArrayBuffer(8))), 'only integer typed arrays');
  assert_equals(crypto.getRandomValues(new Uint8Array(0)).length, 0);
  assert_equals(crypto.getRandomValues(new Uint8Array(65536)).length, 65536);
  assert_throws_dom('QuotaExceededError', () => crypto.getRandomValues(new Uint8Array(65537)));
  assert_throws_dom('TypeMismatchError', () => crypto.getRandomValues(new Float32Array(2)));
  assert_throws_dom('TypeMismatchError', () => crypto.getRandomValues(new Float64Array(2)));
  assert_throws_js(TypeError, () => crypto.getRandomValues());
  assert_throws_js(TypeError, () => crypto.getRandomValues([1, 2]));
  assert_throws_js(TypeError, () => crypto.getRandomValues(new ArrayBuffer(8)), 'an ArrayBuffer is not a view');
  assert_throws_js(TypeError, () => crypto.getRandomValues.call({}, new Uint8Array(1)));
}, 'getRandomValues');

test(() => {
  const seen = new Set();
  for (let i = 0; i < 20; i++) {
    const u = crypto.randomUUID();
    assert_true(/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(u), u);
    seen.add(u);
  }
  assert_equals(seen.size, 20);
}, 'randomUUID');

promise_test(async () => {
  const abc = enc('abc');
  assert_equals(hex(await crypto.subtle.digest('SHA-1', abc)), 'a9993e364706816aba3e25717850c26c9cd0d89d');
  assert_equals(hex(await crypto.subtle.digest('SHA-256', abc)), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
  assert_equals(hex(await crypto.subtle.digest({name: 'sha-384'}, abc)), 'cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7');
  assert_equals(hex(await crypto.subtle.digest('Sha-512', abc.buffer)), 'ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f');
  assert_equals(hex(await crypto.subtle.digest('SHA-256', new Uint8Array(0))), 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855');
  const result = await crypto.subtle.digest('SHA-256', abc);
  assert_true(result instanceof ArrayBuffer);
  // A view over part of a buffer hashes only the view.
  const big = new Uint8Array([9, 9, 97, 98, 99, 9]);
  assert_equals(hex(await crypto.subtle.digest('SHA-1', big.subarray(2, 5))), 'a9993e364706816aba3e25717850c26c9cd0d89d');
  const long = enc('a'.repeat(1000));
  assert_equals(hex(await crypto.subtle.digest('SHA-256', long)), '41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3');
}, 'SubtleCrypto.digest');

promise_test(async () => {
  const rejects = async (promise, name) => {
    try { await promise; } catch (e) { assert_equals(e.name, name); return e; }
    throw new Error('expected a rejection');
  };
  const e = await rejects(crypto.subtle.digest('MD5', enc('x')), 'NotSupportedError');
  assert_true(e instanceof DOMException);
  await rejects(crypto.subtle.digest({}, enc('x')), 'TypeError');
  await rejects(crypto.subtle.digest('SHA-256', 'not a buffer'), 'TypeError');
  const key = {};
  for (const [method, args] of [['encrypt', ['AES-GCM', key, enc('x')]], ['decrypt', ['AES-GCM', key, enc('x')]], ['sign', ['HMAC', key, enc('x')]],
        ['generateKey', ['AES-GCM', true, ['encrypt']]], ['deriveBits', ['PBKDF2', key, 8]], ['exportKey', ['raw', key]]]) {
    let result;
    try { result = crypto.subtle[method](...args); } catch (error) { throw new Error(method + ' threw instead of rejecting: ' + error); }
    assert_true(result instanceof Promise, method + ' returns a promise');
    await rejects(result, 'NotSupportedError');
  }
}, 'rejections');

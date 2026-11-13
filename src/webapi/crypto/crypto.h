// Web Cryptography (subset): Crypto (getRandomValues in place, randomUUID) and SubtleCrypto.digest (SHA-1/256/384/
// 512 in-tree, webapi/crypto/sha.h); every other SubtleCrypto method rejects with NotSupportedError. The random source
// is injectable (seeded deterministically under html_render --deterministic). Owner: webapi-observers-perf.
#pragma once

#include <functional>

#include "webapi/webapi_types.h"

namespace web::webapi {

// WebCrypto §12 AlgorithmIdentifier: (object or DOMString). The object form is a dictionary with a `name` member.
using AlgorithmIdentifier = std::variant<js::ScriptValue, String>;

class SubtleCrypto final : public RefCounted<SubtleCrypto>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §14.3.5 digest(algorithm, data): resolves with an ArrayBuffer of the hash, rejects with NotSupportedError for any
  // algorithm other than SHA-1/256/384/512 (the name matched ASCII case-insensitively) and with TypeError when a
  // dictionary has no usable `name`.
  RefPtr<Promise> digest(const AlgorithmIdentifier& algorithm, const Bytes& data);
  // encrypt, decrypt, sign, verify, generateKey, ...: a promise rejected with NotSupportedError.
  RefPtr<Promise> notSupported(const char* operation);
};

class Crypto final : public RefCounted<Crypto>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Crypto> create(dom::ExecutionContext&) { return makeRef<Crypto>(); }
  // §10.1.1: fills the caller's integer typed array in place (QuotaExceededError above 65536 bytes); the binding
  // (custom, bufferMode inPlace) returns the same array object.
  void getRandomValues(std::span<uint8_t> array, ExceptionState&);
  String randomUUID();     // §10.1.2: RFC 4122 §4.4 version 4, lowercase
  SubtleCrypto& subtle();  // [SameObject]

  using RandomSource = std::function<void(std::span<uint8_t>)>;
  static void setRandomSource(RandomSource source);  // null restores the default (std::random_device)
  // A deterministic xorshift source for --deterministic runs.
  static RandomSource deterministicSource(uint64_t seed);

 private:
  RefPtr<SubtleCrypto> subtle_;
};

}  // namespace web::webapi

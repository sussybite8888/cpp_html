// Web Cryptography (subset): Crypto (getRandomValues in place, randomUUID) and SubtleCrypto.digest (SHA-1/256/384/
// 512 in-tree); every other SubtleCrypto method rejects with NotSupportedError. The random source is injectable
// (seeded deterministically under html_render --deterministic). Owner after wave 0: webapi-observers-perf.
// Wave 0: getRandomValues/randomUUID are real over the injectable source; digest rejects.
#pragma once

#include <functional>

#include "webapi/webapi_types.h"

namespace web::webapi {

class SubtleCrypto final : public RefCounted<SubtleCrypto>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // algorithm is the normalized name ("SHA-256"); data is the BufferSource bytes.
  RefPtr<Promise> digest(const String& algorithm, ByteSpan data);
  RefPtr<Promise> notSupported(const char* operation);  // encrypt, decrypt, sign, verify, generateKey, ...
};

class Crypto final : public RefCounted<Crypto>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Crypto> create(dom::ExecutionContext&) { return makeRef<Crypto>(); }
  // bufferMode "inPlace": fills the caller's integer typed array (QuotaExceededError above 65536 bytes); the
  // binding returns the same array object.
  void getRandomValues(std::span<uint8_t> array, ExceptionState&);
  String randomUUID();  // RFC 4122 §4.4 version 4, lowercase
  SubtleCrypto& subtle();  // [SameObject]

  using RandomSource = std::function<void(std::span<uint8_t>)>;
  static void setRandomSource(RandomSource source);  // null restores the default (std::random_device)
  // A deterministic xorshift source for --deterministic runs.
  static RandomSource deterministicSource(uint64_t seed);

 private:
  RefPtr<SubtleCrypto> subtle_;
};

}  // namespace web::webapi

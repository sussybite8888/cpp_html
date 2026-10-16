// Web Cryptography API §10 Crypto (subset). Owner after wave 0: webapi-observers-perf.
#include "webapi/crypto/crypto.h"

#include <memory>
#include <random>

namespace web::webapi {

namespace {
Crypto::RandomSource& source() {
  static auto* s = new Crypto::RandomSource();
  return *s;
}
void fill(std::span<uint8_t> out) {
  if (source()) {
    source()(out);
    return;
  }
  static std::random_device device;
  for (size_t i = 0; i < out.size(); i += 4) {
    uint32_t r = device();
    for (size_t j = 0; j < 4 && i + j < out.size(); ++j) out[i + j] = static_cast<uint8_t>(r >> (8 * j));
  }
}
}  // namespace

void Crypto::setRandomSource(RandomSource s) { source() = std::move(s); }

Crypto::RandomSource Crypto::deterministicSource(uint64_t seed) {
  auto state = std::make_shared<uint64_t>(seed ? seed : 0x9E3779B97F4A7C15ULL);
  return [state](std::span<uint8_t> out) {
    for (uint8_t& b : out) {
      uint64_t x = *state;  // xorshift64*
      x ^= x >> 12, x ^= x << 25, x ^= x >> 27;
      *state = x;
      b = static_cast<uint8_t>((x * 0x2545F4914F6CDD1DULL) >> 56);
    }
  };
}

// WebCrypto §10.1.1 getRandomValues(): QuotaExceededError when the array is longer than 65536 bytes.
void Crypto::getRandomValues(std::span<uint8_t> array, ExceptionState& es) {
  if (array.size() > 65536) {
    es.throwDOMException(DOMExceptionCode::QuotaExceededError,
                         String("Failed to execute 'getRandomValues' on 'Crypto': The ArrayBufferView's byte length (") +
                             String::number(static_cast<uint64_t>(array.size())) +
                             ") exceeds the number of bytes of entropy available via this API (65536).");
    return;
  }
  fill(array);
}

// WebCrypto §10.1.2 randomUUID(): RFC 4122 version 4 / variant 10xx.
String Crypto::randomUUID() {
  uint8_t b[16];
  fill(std::span<uint8_t>(b, 16));
  b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
  b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
  static const char kHex[] = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
    s += kHex[b[i] >> 4];
    s += kHex[b[i] & 15];
  }
  return String::fromUtf8(s);
}

SubtleCrypto& Crypto::subtle() {
  if (!subtle_) subtle_ = makeRef<SubtleCrypto>();
  return *subtle_;
}

RefPtr<Promise> SubtleCrypto::digest(const String&, ByteSpan) { return notSupported("digest"); }

RefPtr<Promise> SubtleCrypto::notSupported(const char* operation) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(DOMExceptionCode::NotSupportedError,
                            String("Failed to execute '") + operation + "' on 'SubtleCrypto': Algorithm: Unrecognized name");
  return p;
}

}  // namespace web::webapi

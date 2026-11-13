// Web Cryptography API §10 Crypto (subset). Owner after wave 0: webapi-observers-perf.
#include "webapi/crypto/crypto.h"

#include <memory>
#include <random>

#include "js/realm.h"
#include "webapi/crypto/sha.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#endif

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

namespace {
// WebCrypto §18.4.4 "normalize an algorithm": the registered name of an AlgorithmIdentifier. A string is the name; an
// object is a dictionary whose `name` member is converted to a DOMString (undefined -> TypeError).
std::optional<String> algorithmName(const AlgorithmIdentifier& algorithm, String& typeError) {
  if (const String* name = std::get_if<String>(&algorithm)) return *name;
#if CPP_HTML_ENABLE_JS
  const js::ScriptValue& object = std::get<js::ScriptValue>(algorithm);
  if (js::Realm* realm = js::Realm::current()) {
    JSContext* ctx = js::context(*realm);
    JSValue name = JS_GetPropertyStr(ctx, js::raw(object), "name");
    if (JS_IsException(name)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
    } else if (!JS_IsUndefined(name)) {
      std::optional<String> text = js::toStringValue(ctx, name);
      if (!text) JS_FreeValue(ctx, JS_GetException(ctx));
      JS_FreeValue(ctx, name);
      if (text) return text;
      typeError = "Algorithm: name: Failed to convert the value to a string.";
      return std::nullopt;
    } else {
      JS_FreeValue(ctx, name);
    }
  }
#endif
  typeError = "Algorithm: name: Missing required property";
  return std::nullopt;
}
}  // namespace

RefPtr<Promise> SubtleCrypto::digest(const AlgorithmIdentifier& algorithm, const Bytes& data) {
  String typeError;
  std::optional<String> name = algorithmName(algorithm, typeError);
  if (!name) {
    PromiseRejection r;
    r.kind = ExceptionState::Kind::TypeError;
    r.message = String("Failed to execute 'digest' on 'SubtleCrypto': ") + typeError;
    return Promise::rejected(std::move(r));
  }
  std::optional<ShaAlgorithm> sha = shaAlgorithmFromName(name->toUtf8());
  if (!sha) return notSupported("digest");
  return Promise::resolved(PromiseValue(shaDigest(*sha, data)));
}

// Chrome's message for an algorithm (or operation) this implementation lacks.
RefPtr<Promise> SubtleCrypto::notSupported(const char*) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(DOMExceptionCode::NotSupportedError, "Algorithm: Unrecognized name");
  return p;
}

}  // namespace web::webapi

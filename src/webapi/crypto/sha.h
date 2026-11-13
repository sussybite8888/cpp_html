// FIPS 180-4 secure hash functions (SHA-1, SHA-256, SHA-384, SHA-512) for SubtleCrypto.digest (WebCrypto §30 "SHA").
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "base/bytes.h"

namespace web::webapi {

enum class ShaAlgorithm : uint8_t { Sha1, Sha256, Sha384, Sha512 };

// WebCrypto §18.4.4 "normalize an algorithm" for the digest operation: the registered name matched ASCII
// case-insensitively ("sha-256" -> Sha256); nullopt for any other name.
std::optional<ShaAlgorithm> shaAlgorithmFromName(std::string_view name);
// FIPS 180-4 §6: the message digest of `data` (20, 32, 48 or 64 bytes).
Bytes shaDigest(ShaAlgorithm algorithm, ByteSpan data);

}  // namespace web::webapi

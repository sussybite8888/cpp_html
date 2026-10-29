// Subresource Integrity for module scripts (W3C SRI §3.3, HTML §8.1.5.3
// "fetch a single module script" with the module's integrity metadata) and
// the SHA-2 digests it needs (FIPS 180-4). Pure C++, compiled with and without
// JavaScript.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "base/bytes.h"

namespace web::js {

enum class DigestAlgorithm : uint8_t { Sha256, Sha384, Sha512 };

// FIPS 180-4 §6.2 (SHA-256) and §6.4-§6.5 (SHA-512, SHA-384): the digest
// bytes (32, 48 or 64 of them).
std::string sha2Digest(DigestAlgorithm algorithm, ByteSpan data);

// SRI §3.3.5 "does response match metadataList": true when the metadata has
// no valid token (§3.3.3 "parse metadata"), else when one of the tokens of
// the strongest algorithm present (§3.3.4) matches `body`. Chrome parity:
// "sha256-" and "sha-256-" prefixes (any case) and base64 or base64url
// values are accepted; "?options" suffixes are ignored.
bool integrityMatches(std::string_view metadata, ByteSpan body);

}  // namespace web::js

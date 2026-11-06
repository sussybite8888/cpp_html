// Subresource Integrity (W3C SRI §3.3): SHA-2 digests and "does response match metadataList". Fetch's main fetch step
// "if request's integrity metadata is not the empty string, the response's body must match" is ResourceFetcher's.
//
// Both copies of this check that used to exist (html's classic scripts, js's module loader) follow Chrome: "sha256-" and
// "sha-256-" prefixes in any case, base64 or base64url values, "?options" ignored.
#pragma once

#include <string>
#include <string_view>

#include "base/bytes.h"

namespace web::loader {

enum class IntegrityAlgorithm : uint8_t { Sha256, Sha384, Sha512 };

// FIPS 180-4 §6.2 (SHA-256) and §6.4-§6.5 (SHA-512, SHA-384): the digest bytes.
std::string sha2(IntegrityAlgorithm algorithm, ByteSpan data);

// SRI §3.3.5 "does response match metadataList": true when the metadata has no valid token (§3.3.3), else when a
// token of the strongest algorithm present (§3.3.4) matches `body`.
bool integrityMatches(std::string_view metadata, ByteSpan body);

}  // namespace web::loader

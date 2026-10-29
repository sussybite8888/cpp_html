// Subresource Integrity for classic scripts (W3C SRI §3.3; HTML §4.12.1.1 step 22 and §8.1.5.2 "fetch a classic
// script", where Fetch's main fetch checks the response against the request's integrity metadata).
//
// The html module cannot depend on js (ARCHITECTURE.md §2.2), whose module loader has the same check
// (js/script/integrity.h); the loader does not verify ResourceRequest::integrity yet. Both copies follow Chrome:
// "sha256-" and "sha-256-" prefixes in any case, base64 or base64url values, "?options" ignored.
#pragma once

#include <string>
#include <string_view>

#include "base/bytes.h"

namespace web::html {

enum class IntegrityAlgorithm : uint8_t { Sha256, Sha384, Sha512 };

// FIPS 180-4 §6.2 (SHA-256) and §6.4-§6.5 (SHA-512, SHA-384): the digest bytes.
std::string sha2(IntegrityAlgorithm algorithm, ByteSpan data);

// SRI §3.3.5 "does response match metadataList": true when the metadata has no valid token (§3.3.3), else when a
// token of the strongest algorithm present (§3.3.4) matches `body`.
bool scriptIntegrityMatches(std::string_view metadata, ByteSpan body);

}  // namespace web::html

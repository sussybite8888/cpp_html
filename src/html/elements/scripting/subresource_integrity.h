// Subresource Integrity for classic scripts (W3C SRI §3.3; HTML §4.12.1.1 step 22 and §8.1.5.2 "fetch a classic
// script"). The implementation is the loader's (loader/integrity.h), which also verifies ResourceRequest::integrity in
// the fetcher's main fetch; these are the names html's tests and callers use.
#pragma once

#include "loader/integrity.h"

namespace web::html {

using loader::IntegrityAlgorithm;
using loader::sha2;
inline bool scriptIntegrityMatches(std::string_view metadata, ByteSpan body) { return loader::integrityMatches(metadata, body); }

}  // namespace web::html

// Unicode normalization (UAX #15). Used by String.prototype.normalize (via
// the js module), form submission, font matching (NFC of family names), and
// the IDNA mapping step.
#pragma once

#include "base/string.h"

namespace web::unicode {

enum class NormalizationForm { NFC, NFD, NFKC, NFKD };

String normalize(const String& s, NormalizationForm form);
// Fast check: true if the string is already in the given form (quick check
// using canonical combining classes and composition data).
bool isNormalized(const String& s, NormalizationForm form);
// Canonical decomposition of a single code point (including Hangul).
void decompose(uint32_t cp, bool compat, std::u16string& out);
// Canonical composition of a pair; returns 0 when none exists.
uint32_t composePair(uint32_t first, uint32_t second);

}  // namespace web::unicode

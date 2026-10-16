// IDNA (UTS #46) and Punycode (RFC 3492) for URL host parsing.
// domainToASCII/domainToUnicode implement the URL Standard's wrappers
// (beStrict = false, CheckHyphens = false, CheckBidi = true, CheckJoiners =
// true, UseSTD3ASCIIRules = false, Transitional_Processing = false,
// VerifyDnsLength = beStrict).
#pragma once

#include <optional>
#include <string>

#include "base/string.h"

namespace web::unicode {

std::optional<std::string> domainToASCII(const String& domain, bool beStrict = false);
std::optional<String> domainToUnicode(std::string_view asciiDomain, bool beStrict = false);
std::optional<std::string> punycodeEncode(StringView label);
std::optional<String> punycodeDecode(std::string_view label);

}  // namespace web::unicode

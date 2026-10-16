// Owner: url-idna. UTS #46 IDNA and Punycode stub. Moved verbatim from unicode_stubs.cpp by w0-lower-modules;
// the owning package replaces this file with the real algorithm (ASCII-only IDNA until then).
#include "base/string_utils.h"
#include "unicode/idna.h"

namespace web::unicode {

std::optional<std::string> domainToASCII(const String& domain, bool) {
  std::string out;
  for (char16_t c : domain.view()) {
    if (c >= 0x80) return std::nullopt;  // non-ASCII: unicode-idna package
    out.push_back(static_cast<char>(toASCIILower(c)));
  }
  return out;
}

std::optional<String> domainToUnicode(std::string_view ascii, bool) { return String::fromLatin1(ascii); }
std::optional<std::string> punycodeEncode(StringView) { return std::nullopt; }
std::optional<String> punycodeDecode(std::string_view) { return std::nullopt; }

}  // namespace web::unicode

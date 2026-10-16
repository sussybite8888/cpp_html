// CSSOM §2.1 common serializing idioms; Chrome's number format (css.md §7).
#include "css/om/serialize.h"

#include <cmath>
#include <cstdio>

#include "base/string_utils.h"
#include "base/utf.h"

namespace web::css {

// Blink FormatNumber -> NumberToFixedPrecisionString(v, 6, truncate trailing
// zeros), which behaves as printf("%.6g") for finite values. Test vectors in
// css.md §7 (verified against Chrome).
String serializeNumber(double v) {
  if (std::isnan(v)) return String("NaN");
  if (std::isinf(v)) return String(v > 0 ? "infinity" : "-infinity");
  if (v == 0) return String("0");  // also -0
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return String(buf);
}

void appendEscapedCodePoint(char32_t c, StringBuilder& out) {
  out.append(u'\\');
  out.appendLatin1(toHex(c, 1, false));
  out.append(u' ');
}

// CSSOM §2.1 "serialize an identifier".
void serializeIdentifier(StringView s, StringBuilder& out) {
  size_t i = 0;
  size_t index = 0;
  char32_t first = 0;
  while (i < s.size()) {
    CodePoint c = decodeUtf16(s, i);
    if (c == 0) {
      out.append(char16_t(0xFFFD));
    } else if ((c >= 1 && c <= 0x1F) || c == 0x7F) {
      appendEscapedCodePoint(c, out);
    } else if (index == 0 && isASCIIDigit(c)) {
      appendEscapedCodePoint(c, out);
    } else if (index == 1 && isASCIIDigit(c) && first == '-') {
      appendEscapedCodePoint(c, out);
    } else if (index == 0 && c == '-' && s.size() == 1) {
      out.append(StringView(u"\\-"));
    } else if (c >= 0x80 || c == '-' || c == '_' || isASCIIAlphanumeric(c)) {
      out.appendCodePoint(c);
    } else {
      out.append(u'\\');
      out.appendCodePoint(c);
    }
    if (index == 0) first = c;
    ++index;
  }
}

String serializeIdentifier(StringView s) {
  StringBuilder b;
  serializeIdentifier(s, b);
  return b.releaseString();
}

// CSSOM §2.1 "serialize a string".
void serializeString(StringView s, StringBuilder& out) {
  out.append(u'"');
  size_t i = 0;
  while (i < s.size()) {
    CodePoint c = decodeUtf16(s, i);
    if (c == 0) {
      out.append(char16_t(0xFFFD));
    } else if ((c >= 1 && c <= 0x1F) || c == 0x7F) {
      appendEscapedCodePoint(c, out);
    } else if (c == '"' || c == '\\') {
      out.append(u'\\');
      out.appendCodePoint(c);
    } else {
      out.appendCodePoint(c);
    }
  }
  out.append(u'"');
}

String serializeString(StringView s) {
  StringBuilder b;
  serializeString(s, b);
  return b.releaseString();
}

String serializeURL(StringView s) {
  StringBuilder b;
  b.append(StringView(u"url("));
  serializeString(s, b);
  b.append(u')');
  return b.releaseString();
}

}  // namespace web::css

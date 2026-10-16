// CSSOM §2.1 serialization helpers and Chrome's CSS number formatting.
#pragma once

#include "base/string.h"

namespace web::css {

// Every number in a specified, computed or resolved CSS value is serialized
// with this (Blink FormatNumber / WTF::String::Number(double)): 6 significant
// digits, fixed or exponential like printf %g, trailing zeros removed, -0 -> 0.
String serializeNumber(double);

// CSSOM §2.1 "serialize an identifier".
void serializeIdentifier(StringView, StringBuilder&);
String serializeIdentifier(StringView);
// CSSOM §2.1 "serialize a string" (double quotes).
void serializeString(StringView, StringBuilder&);
String serializeString(StringView);
// CSSOM §2.1 "serialize a URL": url("...").
String serializeURL(StringView);
// "Escape a character as code point": "\" + lowercase hex + " ".
void appendEscapedCodePoint(char32_t, StringBuilder&);

}  // namespace web::css

// Data files compiled in from src/fonts/mac (see src/fonts/CMakeLists.txt).
#pragma once

namespace web::fonts::mac {

// NSFontManager members: family, PostScript name, style, AppKit weight, trait mask (tab separated, one per line).
extern const char* const kAppKitMembersTsv;
// System fallback measured from Chrome (chrome_fallback.json).
extern const char* const kChromeFallbackJson;
// Built-in last-resort TrueType font (base64), builtin_font.cpp.
extern const char* const kBuiltinFontBase64;

}  // namespace web::fonts::mac

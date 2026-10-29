// Font value types of the style module (types/fonts.h).
#include "style/types/fonts.h"

namespace web::style {

namespace {
bool isNameStart(char16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
bool isNameChar(char16_t c) { return isNameStart(c) || (c >= '0' && c <= '9') || c == '-'; }
}  // namespace

bool isGenericFamilyKeyword(const String& n) {
  static const char* const kGenerics[] = {"serif",     "sans-serif",   "monospace",  "cursive",       "fantasy",
                                          "system-ui", "math",         "emoji",      "fangsong",      "ui-serif",
                                          "ui-sans-serif", "ui-monospace", "ui-rounded", "-webkit-body"};
  for (const char* g : kGenerics) {
    if (n == String(g)) return true;
  }
  return false;
}

// CSS Syntax 3 §4.3.10 ident start/continue; an ident that would read as a CSS-wide keyword or `default` is not
// printed bare (CSS Fonts 4 §2.1: those are not valid unquoted family names).
bool isPlainIdentifier(const String& name) {
  if (name.isEmpty()) return false;
  size_t i = 0;
  if (name[0] == '-') {
    if (name.length() < 2) return false;
    if (name[1] == '-') return false;  // dashed idents serialize quoted
    i = 1;
  }
  if (!isNameStart(name[i])) return false;
  for (size_t k = i; k < name.length(); ++k) {
    if (!isNameChar(name[k])) return false;
  }
  static const char* const kReserved[] = {"inherit", "initial", "unset", "revert", "revert-layer", "default"};
  for (const char* r : kReserved) {
    if (name.length() == std::char_traits<char>::length(r)) {
      bool same = true;
      for (size_t k = 0; k < name.length() && same; ++k) {
        char16_t c = name[k];
        if (c >= 'A' && c <= 'Z') c = static_cast<char16_t>(c + 32);
        same = c == static_cast<char16_t>(r[k]);
      }
      if (same) return false;
    }
  }
  return true;
}

bool FontFamilyList::isMonospaceOnly() const {
  return entries.size() == 1 && entries[0].kind == FontFamilyEntry::Kind::Generic && entries[0].name == String("monospace");
}

std::vector<String> FontFamilyList::names() const {
  std::vector<String> out;
  out.reserve(entries.size());
  for (const auto& e : entries) out.push_back(e.name);
  return out;
}

FontFamilyList initialFontFamilyList() {
  FontFamilyList l;
  l.entries.push_back({String("Times"), FontFamilyEntry::Kind::Ident});
  return l;
}

}  // namespace web::style

// Pseudo-class / pseudo-element name tables (Selectors 4 §3.5, CSS Pseudo 4).
// Owned later by css-selectors.
#include "css/selectors/pseudo.h"

#include "css/parser/token.h"

namespace web::css {

namespace {

struct PseudoEntry {
  std::string_view name;
  bool functional;
  uint8_t uaOnly;   // 1 = UA sheets only, 2 = @page selectors only
};

constexpr PseudoEntry kClasses[] = {
#define WEB_CSS_PSEUDO_ENTRY(id, name, fn, ua) {name, fn != 0, static_cast<uint8_t>(ua)},
    WEB_CSS_PSEUDO_CLASSES(WEB_CSS_PSEUDO_ENTRY)
#undef WEB_CSS_PSEUDO_ENTRY
};

constexpr PseudoEntry kElements[] = {
#define WEB_CSS_PSEUDO_ENTRY(id, name, fn, ua) {name, fn != 0, static_cast<uint8_t>(ua)},
    WEB_CSS_PSEUDO_ELEMENTS(WEB_CSS_PSEUDO_ENTRY)
#undef WEB_CSS_PSEUDO_ENTRY
};

bool startsWithASCII(StringView s, std::string_view prefix) {
  return s.size() > prefix.size() && identEquals(s.substr(0, prefix.size()), prefix);
}

}  // namespace

std::optional<PseudoClass> pseudoClassFromName(StringView name, bool function, ParserMode mode) {
  for (size_t i = 0; i < std::size(kClasses); ++i) {
    const PseudoEntry& e = kClasses[i];
    if (e.functional != function || !identEquals(name, e.name)) continue;
    if (e.uaOnly == 2) continue;
    if (e.uaOnly == 1 && mode != ParserMode::UserAgent) return std::nullopt;
    return static_cast<PseudoClass>(i);
  }
  return std::nullopt;
}

std::optional<PseudoElement> pseudoElementFromName(StringView name, bool function, ParserMode mode) {
  for (size_t i = 0; i < std::size(kElements); ++i) {
    const PseudoEntry& e = kElements[i];
    if (e.functional != function || !identEquals(name, e.name)) continue;
    if (e.uaOnly && mode != ParserMode::UserAgent) return std::nullopt;
    return static_cast<PseudoElement>(i);
  }
  // Blink accepts any ::-webkit-* name as a (possibly unknown) UA shadow
  // pseudo-element; ::-internal-* only in UA sheets.
  if (!function && startsWithASCII(name, "-webkit-")) return PseudoElement::WebkitCustom;
  if (!function && mode == ParserMode::UserAgent && startsWithASCII(name, "-internal-"))
    return PseudoElement::InternalCustom;
  return std::nullopt;
}

std::string_view pseudoClassName(PseudoClass p) {
  size_t i = static_cast<size_t>(p);
  return i < std::size(kClasses) ? kClasses[i].name : "";
}

std::string_view pseudoElementName(PseudoElement p) {
  size_t i = static_cast<size_t>(p);
  return i < std::size(kElements) ? kElements[i].name : "";
}

bool isPseudoClassFunctional(PseudoClass p) {
  size_t i = static_cast<size_t>(p);
  return i < std::size(kClasses) && kClasses[i].functional;
}

bool isPseudoElementFunctional(PseudoElement p) {
  size_t i = static_cast<size_t>(p);
  return i < std::size(kElements) && kElements[i].functional;
}

bool isLegacyPseudoElementName(StringView name) {
  return identEquals(name, "before") || identEquals(name, "after") || identEquals(name, "first-line") ||
         identEquals(name, "first-letter");
}

}  // namespace web::css

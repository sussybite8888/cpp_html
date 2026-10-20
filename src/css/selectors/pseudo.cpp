// Pseudo-class / pseudo-element name tables (Selectors 4 §3.5, CSS Pseudo 4)
// and the groupings the parser's "valid after a pseudo-element" rules use.
#include "css/selectors/pseudo.h"

#include "css/parser/token.h"

namespace web::css {

namespace {

struct PseudoEntry {
  std::string_view name;
  bool functional;
  uint8_t availability;   // pseudo.h: 0 everywhere, 1 UA only, 2 @page only, 3 not shipped (UA only)
};

// Selectors 4 §3.5: names match ASCII case-insensitively; availability per the pseudo.h table.
bool available(uint8_t availability, ParserMode mode) {
  if (availability == 2) return false;
  return availability == 0 || mode == ParserMode::UserAgent;
}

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
    if (e.availability == 2) continue;   // ":first" etc. exist only in @page selectors
    if (!available(e.availability, mode)) return std::nullopt;
    return static_cast<PseudoClass>(i);
  }
  return std::nullopt;
}

std::optional<PseudoElement> pseudoElementFromName(StringView name, bool function, ParserMode mode) {
  for (size_t i = 0; i < std::size(kElements); ++i) {
    const PseudoEntry& e = kElements[i];
    auto p = static_cast<PseudoElement>(i);
    if (p == PseudoElement::WebkitCustom || p == PseudoElement::InternalCustom) continue;   // prefixes, below
    if (e.functional != function || !identEquals(name, e.name)) continue;
    if (!available(e.availability, mode)) return std::nullopt;
    return p;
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

bool isShadowCrossingPseudoElement(PseudoElement p) {
  switch (p) {
    case PseudoElement::Part: case PseudoElement::Slotted: case PseudoElement::WebkitCustom:
    case PseudoElement::InternalCustom: case PseudoElement::Placeholder: case PseudoElement::WebkitInputPlaceholder:
    case PseudoElement::FileSelectorButton: case PseudoElement::WebkitFileUploadButton:
    case PseudoElement::DetailsContent: case PseudoElement::PermissionIcon: case PseudoElement::Cue:
    case PseudoElement::CueFunction: case PseudoElement::SliderTrack: case PseudoElement::SliderFill:
    case PseudoElement::SliderThumb:
      return true;
    default: return false;
  }
}

bool isUserActionPseudoClass(PseudoClass p) {
  return p == PseudoClass::Hover || p == PseudoClass::Active || p == PseudoClass::Focus ||
         p == PseudoClass::FocusVisible || p == PseudoClass::FocusWithin;
}

bool isStructuralPseudoClass(PseudoClass p) {
  switch (p) {
    case PseudoClass::Root: case PseudoClass::Empty: case PseudoClass::FirstChild: case PseudoClass::LastChild:
    case PseudoClass::OnlyChild: case PseudoClass::FirstOfType: case PseudoClass::LastOfType:
    case PseudoClass::OnlyOfType: case PseudoClass::NthChild: case PseudoClass::NthLastChild:
    case PseudoClass::NthOfType: case PseudoClass::NthLastOfType: case PseudoClass::Has: case PseudoClass::Host:
    case PseudoClass::HostFunction: case PseudoClass::HostContext: case PseudoClass::Scope:
      return true;
    default: return false;
  }
}

}  // namespace web::css

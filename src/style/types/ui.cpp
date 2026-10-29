// Color Adjust 1 §2: which schemes a color-scheme value allows.
#include "style/types/ui.h"

namespace web::style {

namespace {
bool listed(const std::vector<AtomicString>& schemes, const char* name) {
  for (const AtomicString& s : schemes)
    if (s == AtomicString(name)) return true;
  return false;
}
}  // namespace

// `normal` (and a list naming only unknown schemes) is the default light scheme.
bool ColorSchemeList::allowsLight() const { return listed(schemes, "light") || !listed(schemes, "dark"); }
bool ColorSchemeList::allowsDark() const { return listed(schemes, "dark"); }

}  // namespace web::style

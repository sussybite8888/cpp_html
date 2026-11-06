#include "style/fonts/font_loading_glue.h"

#include <unordered_map>

#include "dom/document.h"
#include "style/style_engine.h"

namespace web::style {

namespace {
std::unordered_map<const dom::Document*, RefPtr<FontFaceSet>>& standalone() {
  static auto* sets = new std::unordered_map<const dom::Document*, RefPtr<FontFaceSet>>();
  return *sets;
}
}  // namespace

FontFaceSet* documentFonts(dom::Document& document) {
  if (document.renderingHost()) return &StyleEngine::from(document).fontFaceSet();
  auto& sets = standalone();
  auto it = sets.find(&document);
  if (it == sets.end()) it = sets.emplace(&document, makeRef<FontFaceSet>(document)).first;
  return it->second.get();
}

void forgetStandaloneFontFaceSet(FontFaceSet& set) {
  RefPtr<FontFaceSet> keep(&set);
  auto& sets = standalone();
  for (auto it = sets.begin(); it != sets.end(); ++it)
    if (it->second.get() == &set) {
      sets.erase(it);
      return;
    }
}

}  // namespace web::style

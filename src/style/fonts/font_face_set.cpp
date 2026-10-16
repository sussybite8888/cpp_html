// FontFaceSet (CSS Font Loading 3 §4). Wave-0 stub by w0-style: no web font ever matches, so FontCache uses
// installed fonts only; owned by style-fontfaceset.
#include "style/fonts/font_face_set.h"

#include <algorithm>

#include "dom/document.h"

namespace web::style {

FontFaceSet::FontFaceSet(dom::Document& document) : document_(document) { (void)document_; }
FontFaceSet::~FontFaceSet() = default;

void FontFaceSet::rebuildFromRules(const std::vector<const css::CSSFontFaceRule*>& rules) {
  cssFaces_.clear();
  for (const auto* rule : rules) cssFaces_.push_back(makeRef<FontFace>(String(), String(), rule));
  ++generation_;
}

RefPtr<fonts::FontData> FontFaceSet::matchWebFont(const fonts::FontDescription&, const String&, bool& stillLoading) {
  stillLoading = false;
  return nullptr;
}

void FontFaceSet::add(FontFace& face) {
  if (!has(face)) faces_.push_back(&face);
}

bool FontFaceSet::deleteFace(FontFace& face) {
  auto it = std::find_if(faces_.begin(), faces_.end(), [&](const RefPtr<FontFace>& f) { return f.get() == &face; });
  if (it == faces_.end()) return false;
  faces_.erase(it);
  return true;
}

bool FontFaceSet::has(const FontFace& face) const {
  return std::any_of(faces_.begin(), faces_.end(), [&](const RefPtr<FontFace>& f) { return f.get() == &face; });
}

RefPtr<Promise> FontFaceSet::ready() {
  if (!ready_) ready_ = Promise::resolved({});
  return ready_;
}

}  // namespace web::style

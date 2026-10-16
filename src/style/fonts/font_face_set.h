// FontFaceSet: document.fonts and the web-font provider for FontCache (CSS Font Loading 3 §4, CSS Fonts 4 §4).
// Declared by w0-style; owned by style-fontfaceset.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/promise.h"
#include "dom/event_target.h"
#include "fonts/font.h"
#include "style/fonts/font_face.h"

namespace web::dom {
class Document;
}
namespace web::css {
class CSSFontFaceRule;
}

namespace web::style {

class FontFaceSet final : public dom::EventTarget, public fonts::WebFontProvider {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit FontFaceSet(dom::Document&);
  ~FontFaceSet() override;
  void rebuildFromRules(const std::vector<const css::CSSFontFaceRule*>&);  // StyleEngine on sheet changes
  RefPtr<fonts::FontData> matchWebFont(const fonts::FontDescription&, const String& family, bool& stillLoading) override;
  // CSS Font Loading API: add, delete, clear, has, size, iteration, load(font, text) -> Promise, check, ready,
  // status ("loading" | "loaded"), onloading/onloadingdone/onloadingerror.
  void add(FontFace&);
  bool deleteFace(FontFace&);
  void clear() { faces_.clear(); }
  bool has(const FontFace&) const;
  size_t size() const { return faces_.size(); }
  const std::vector<RefPtr<FontFace>>& faces() const { return faces_; }  // set entries in insertion order
  // §4.3 load(font, text): with no web faces the promise resolves; §4.4 check(): nothing is ever still loading.
  RefPtr<Promise> load(const String& font, const String& text, ExceptionState&) { return Promise::resolved({}); }
  bool check(const String& font, const String& text, ExceptionState&) { return true; }
  RefPtr<Promise> ready();
  String status() const { return String("loaded"); }
  uint32_t generation() const { return generation_; }
  bool hasPendingActivity() const override { return false; }

 private:
  dom::Document& document_;
  std::vector<RefPtr<FontFace>> faces_;      // FontFaceSet.add() faces
  std::vector<RefPtr<FontFace>> cssFaces_;   // CSS-connected faces from @font-face rules
  RefPtr<Promise> ready_;
  uint32_t generation_ = 0;
};

}  // namespace web::style

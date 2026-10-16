// FontFace (CSS Font Loading 3 §2). Declared by w0-style; owned by style-fontfaceset (sources, descriptors, loading
// through the document's fetcher, WOFF/WOFF2 decoding via fonts). Wave 0: faces never load.
#pragma once

#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "fonts/font_data.h"

namespace web::css {
class CSSFontFaceRule;
}

namespace web::style {

class FontFace final : public RefCounted<FontFace>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Status : uint8_t { Unloaded, Loading, Loaded, Error };
  // new FontFace(family, source, descriptors) with CSS src text; CSS-connected faces (§2.2) carry their rule.
  FontFace(const String& family, const String& source, const css::CSSFontFaceRule* rule = nullptr)
      : family(family), source(source), rule(rule) {}
  // §2.4 load(): until style-fontfaceset fetches sources, every load fails with a NetworkError.
  RefPtr<Promise> load() {
    if (status == Status::Unloaded) status = Status::Error;
    return loaded();
  }
  RefPtr<Promise> loaded() {
    if (!loaded_) loaded_ = Promise::create();
    if (status == Status::Error) loaded_->rejectWithDOMException(DOMExceptionCode::NetworkError);
    return loaded_;
  }
  String family, source;
  const css::CSSFontFaceRule* rule;
  Status status = Status::Unloaded;
  RefPtr<fonts::FontData> data;  // null until loaded

 private:
  RefPtr<Promise> loaded_;
};

}  // namespace web::style

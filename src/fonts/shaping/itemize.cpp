// Owner: shaping-ot. itemize(): splitting text into runs of uniform script, direction and font.
// Split out of fonts_stub.cpp by w0-lower-modules (moved verbatim, adapted to the ItemizeOptions/GlyphOrientation contract).
#include "base/string_utils.h"
#include "fonts/shaper.h"
#include "unicode/properties.h"

namespace web::fonts {

namespace {
// The single code point at `i` as a one-code-point "cluster" (the stub does not
// segment grapheme clusters; shaping-ot passes whole clusters).
StringView clusterAt(StringView text, size_t i) {
  size_t j = i;
  decodeUtf16(text, j);
  return text.substr(i, j - i);
}

// CSS Writing Modes 4 §5.1: in vertical text `upright` sets every glyph upright,
// `sideways` rotates every glyph, `mixed` keeps ideographic scripts upright and
// rotates the rest.
GlyphOrientation orientationFor(const ItemizeOptions& options, unicode::Script script) {
  if (!options.vertical) return GlyphOrientation::Horizontal;
  switch (options.textOrientation) {
    case gfx::TextOrientation::Upright: return GlyphOrientation::VerticalUpright;
    case gfx::TextOrientation::Sideways: return GlyphOrientation::VerticalRotated;
    case gfx::TextOrientation::Mixed: break;
  }
  switch (script) {
    case unicode::Script::Han:
    case unicode::Script::Hiragana:
    case unicode::Script::Katakana:
    case unicode::Script::Hangul:
    case unicode::Script::Bopomofo: return GlyphOrientation::VerticalUpright;
    default: return GlyphOrientation::VerticalRotated;
  }
}
}  // namespace

std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& levels, FontList& fonts, const ItemizeOptions& options) {
  std::vector<Run> runs;
  size_t i = 0;
  while (i < text.size()) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    unicode::Script script = unicode::script(cp);
    if (script == unicode::Script::Common || script == unicode::Script::Inherited) script = unicode::Script::Latin;
    RefPtr<Font> font = fonts.fontForCluster(clusterAt(text, start), script, EmojiPresentation::Default, options.locale);
    uint8_t level = start < levels.size() ? levels[start] : 0;
    while (i < text.size()) {
      size_t j = i;
      uint32_t next = decodeUtf16(text, j);
      unicode::Script ns = unicode::script(next);
      bool sameScript = ns == script || ns == unicode::Script::Common || ns == unicode::Script::Inherited;
      uint8_t nl = i < levels.size() ? levels[i] : 0;
      RefPtr<Font> nf = sameScript ? fonts.fontForCluster(clusterAt(text, i), script, EmojiPresentation::Default, options.locale) : nullptr;
      if (!sameScript || nl != level || nf != font) break;
      i = j;
    }
    GlyphOrientation orientation = orientationFor(options, script);
    runs.push_back({start, i, script, (level & 1) ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr, orientation, font});
  }
  return runs;
}

}  // namespace web::fonts

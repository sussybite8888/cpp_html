// Font: a sized, styled face ready for shaping and painting, plus the
// FontList that implements CSS font fallback across families.
//
// Sizes are CSS px. Metrics are rounded the way Blink rounds on macOS
// (ascent/descent rounded to integers for line box computation when the
// font is not subpixel-positioned; see SimpleFontData::PlatformInit) so
// that line heights match Chrome to the pixel. `normal` line-height is
// ascent + descent + lineGap from hhea (rounded individually).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "fonts/font_data.h"
#include "fonts/font_database.h"
#include "gfx/geometry.h"

namespace web::fonts {

struct ScaledMetrics {
  float ascent = 0;         // px, rounded like Chrome
  float descent = 0;        // px, positive
  float lineGap = 0;
  float lineSpacing = 0;    // ascent + descent + lineGap
  float xHeight = 0;
  float capHeight = 0;
  float zeroAdvance = 0;    // '0' advance for the ch unit
  float spaceAdvance = 0;
  float ideographicAdvance = 0;  // for ic unit (water ideograph or 1em)
  float underlinePosition = 0, underlineThickness = 0;
  float strikeoutPosition = 0, strikeoutThickness = 0;
  bool hasZeroGlyph = false;
};

class Font : public RefCounted<Font> {
 public:
  Font(RefPtr<FontData> data, float size, bool syntheticBold, bool syntheticItalic, float obliqueSkew);

  const FontData& data() const { return *data_; }
  RefPtr<FontData> dataRef() const { return data_; }
  float size() const { return size_; }
  float scale() const { return scale_; }  // px per font unit
  const ScaledMetrics& metrics() const { return metrics_; }
  bool syntheticBold() const { return syntheticBold_; }
  bool syntheticItalic() const { return syntheticItalic_; }

  float advance(GlyphId g) const { return data_->advance(g) * scale_; }
  // Outline scaled to px, y down (ready for ExtCanvas::drawGlyphs), cached.
  const gfx::Path& glyphPath(GlyphId g) const;
  gfx::Rect glyphBoundsPx(GlyphId g) const;  // y down
  uint64_t uniqueId() const { return uniqueId_; }

 private:
  RefPtr<FontData> data_;
  float size_, scale_;
  bool syntheticBold_, syntheticItalic_;
  float obliqueSkew_;
  ScaledMetrics metrics_;
  uint64_t uniqueId_;
  mutable std::map<GlyphId, gfx::Path> pathCache_;
};

// The ordered list of fonts for a FontDescription: one entry per family that
// resolved to an installed or web font, plus system fallback on demand.
class FontList : public RefCounted<FontList> {
 public:
  explicit FontList(FontDescription description);
  const FontDescription& description() const { return description_; }
  // Primary font: the first available family (used for line metrics, units).
  const Font& primaryFont() const;
  // Font for a code point: first family in the list whose font covers it,
  // then system fallback (FontDatabase::fallbackFor). Never null; returns the
  // primary font (with .notdef) when nothing covers cp.
  RefPtr<Font> fontForCodePoint(uint32_t cp, unicode::Script script);
  // All fonts tried so far (for the layout JSON dump / devtools).
  const std::vector<RefPtr<Font>>& fonts() const { return fonts_; }
  // Web fonts: the style module registers FontData for family names before
  // the list is resolved. A FontList is rebuilt when a web font finishes
  // loading (FontFaceSet bumps a generation the style system compares).
  uint32_t generation() const { return generation_; }

 private:
  FontDescription description_;
  std::vector<RefPtr<Font>> fonts_;
  std::vector<bool> resolvedFamilies_;
  std::map<uint32_t, RefPtr<Font>> fallbackCache_;
  uint32_t generation_ = 0;
};

// Provider of web fonts (implemented by style::FontFaceSet). The fonts
// module asks it before the system database when resolving a family.
class WebFontProvider {
 public:
  virtual ~WebFontProvider() = default;
  // Returns face data for the family/style if a loaded @font-face matches,
  // nullptr otherwise. `stillLoading` is set when a matching face exists but
  // has not finished loading (so the caller can use a fallback and remember
  // to relayout).
  virtual RefPtr<FontData> matchWebFont(const FontDescription& desc, const String& family, bool& stillLoading) = 0;
};

// Font cache: FontData per file/face/variations, Font per (data, size, style).
class FontCache {
 public:
  static FontCache& instance();
  RefPtr<Font> font(RefPtr<FontData> data, float size, bool syntheticBold, bool syntheticItalic, float obliqueSkew);
  RefPtr<FontList> fontList(const FontDescription& desc, WebFontProvider* webFonts);
  void setWebFontGeneration(uint32_t generation);  // invalidates FontLists using web fonts
  void clear();

 private:
  struct Impl;
  FontCache();
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::fonts

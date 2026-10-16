// Font: a sized, styled face ready for shaping and painting, plus the
// FontList that implements CSS font fallback across families.
//
// Sizes are CSS px. Metrics are rounded the way Blink rounds on macOS
// (ascent/descent rounded to integers for line box computation when the
// font is not subpixel-positioned; see SimpleFontData::PlatformInit) so
// that line heights match Chrome to the pixel. `normal` line-height is
// ascent + descent + lineGap from hhea (rounded individually).
#pragma once

#include <map>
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
  // Text-control sizing (Blink's PreferredContentLogicalWidth adds
  // maxCharWidth - avgCharWidth unless the family is excluded).
  float avgCharWidth = 0;   // OS/2 xAvgCharWidth, px
  float maxCharWidth = 0;   // px
  bool hasValidAvgCharWidth = false;  // false for Blink's HasValidAvgCharWidth exclusion list
  // Baselines for canvas TextMetrics and vertical-align, px relative to the
  // alphabetic baseline, positive up.
  float ideographicBaseline = 0;
  float hangingBaseline = 0;
};

// Synthesis applied to a face that lacks the requested weight or style
// (CSS Fonts 4 §5.4, Skia's factors on macOS in Chrome).
struct FontSynthesis {
  bool bold = false;            // outline emboldening
  bool italic = false;          // x-skew
  float obliqueSkew = 0.25f;    // tan of the slant; Chrome's default synthetic italic is -0.25 (14 degrees)
  bool operator==(const FontSynthesis&) const = default;
};

// Metrics descriptors from `@font-face` (CSS Fonts 5 §2.x): FontData stays
// shared and immutable, the override lives on the Font and in the FontCache key.
struct MetricsOverride {
  std::optional<float> ascent, descent, lineGap;  // fractions of the font size (0.9 = 90%); unset = the font's own
  float sizeAdjust = 1;                           // factor applied to glyph scale and metrics
  bool operator==(const MetricsOverride&) const = default;
};

class Font : public RefCounted<Font> {
 public:
  Font(RefPtr<FontData> data, float size, FontSynthesis synthesis, std::optional<MetricsOverride> metricsOverride = std::nullopt);

  const FontData& data() const { return *data_; }
  RefPtr<FontData> dataRef() const { return data_; }
  float size() const { return size_; }
  float scale() const { return scale_; }  // px per font unit
  const ScaledMetrics& metrics() const { return metrics_; }
  bool syntheticBold() const { return synthesis_.bold; }
  bool syntheticItalic() const { return synthesis_.italic; }
  const FontSynthesis& synthesis() const { return synthesis_; }
  const std::optional<MetricsOverride>& metricsOverride() const { return override_; }

  float advance(GlyphId g) const { return data_->advance(g) * scale_; }
  // Outline scaled to px, y down (ready for ExtCanvas::drawGlyphs), cached.
  const gfx::Path& glyphPath(GlyphId g) const;
  gfx::Rect glyphBoundsPx(GlyphId g) const;  // y down
  uint64_t uniqueId() const { return uniqueId_; }

 private:
  RefPtr<FontData> data_;
  float size_, scale_;
  FontSynthesis synthesis_;
  std::optional<MetricsOverride> override_;
  ScaledMetrics metrics_;
  uint64_t uniqueId_;
  mutable std::map<GlyphId, gfx::Path> pathCache_;
};

// Emoji presentation requested for a cluster (UTS #51): from VS15/VS16 or
// `font-variant-emoji`. Default lets the code point's own Emoji_Presentation decide.
enum class EmojiPresentation : uint8_t { Default, Text, Emoji };

// The ordered list of fonts for a FontDescription: one entry per family that
// resolved to an installed or web font, plus system fallback on demand.
class FontList : public RefCounted<FontList> {
 public:
  explicit FontList(FontDescription description);
  const FontDescription& description() const { return description_; }
  // Primary font: the first available family (used for line metrics, units).
  const Font& primaryFont() const;
  // Font for one grapheme cluster (ZWJ sequences, VS15/VS16, keycaps, base +
  // combining marks stay in one font; locale-sensitive CJK fallback): first
  // family in the list whose font covers the cluster, then system fallback
  // (FontDatabase::fallbackFor). Never null; returns the primary font (with
  // .notdef) when nothing covers it. Wave-0 stub: first family covering the
  // cluster's first code point (fonts-database implements the full rules).
  RefPtr<Font> fontForCluster(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale);
  // True when `font` was chosen as a stand-in while a web font is still in
  // its block period: layout uses its metrics, paint draws it transparent.
  bool isLoadingFallback(const Font& font) const;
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
  RefPtr<Font> fontForCodePoint(uint32_t cp, unicode::Script script);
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
  // The cache key includes the data, size, synthesis and the metrics override.
  RefPtr<Font> font(RefPtr<FontData> data, float size, FontSynthesis synthesis,
                    std::optional<MetricsOverride> metricsOverride = std::nullopt);
  RefPtr<FontList> fontList(const FontDescription& desc, WebFontProvider* webFonts);
  void setWebFontGeneration(uint32_t generation);  // invalidates FontLists using web fonts
  void clear();

 private:
  struct Impl;
  FontCache();
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::fonts

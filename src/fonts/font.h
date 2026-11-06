// Font: a sized, styled face ready for shaping and painting, plus the
// FontList that implements CSS font fallback across families.
//
// Sizes are CSS px. Metrics follow Chrome on macOS (SimpleFontData::
// PlatformInit; verified against canvas measureText and line boxes in
// tests/probes/fonts-database/metrics.chrome.json): hhea ascent/descent/
// lineGap, each rounded to an integer, except that ascent and descent stay
// unrounded when -ascent < 3 or ascent + descent < 2; Times, Helvetica and
// Courier get round(0.15 * (ascent + descent)) added to the ascent. `normal`
// line-height is lineSpacing = round(ascent) + round(descent) + round(lineGap).
#pragma once

#include <functional>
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

class WebFontProvider;

// One @font-face of a family after style matching (CSS Fonts 4 section 5.2): the faces of a family that are split by
// `unicode-range` (Google Fonts and most CDNs serve one face per script subset) are all returned, and FontList picks
// the one whose range contains the text (section 5.2 "character map": the last declared face covering a code point wins).
struct WebFontSegment {
  enum class State : uint8_t {
    Loaded,    // `data` is usable
    Blocking,  // loading, in its font-display block period: text in its range is laid out with the fallback, drawn invisible
    Unloaded,  // not requested yet: `request` starts the load the first time text in its range needs the face
    Fallback   // loading in its swap/failure period: the next family draws the text
  };
  State state = State::Fallback;
  RefPtr<FontData> data;
  std::optional<MetricsOverride> metricsOverride;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;  // inclusive code point intervals; empty = every code point
  // The face's @font-face style descriptors, which decide synthetic bold and italic (CSS Fonts 4 section 5.4); when
  // absent the loaded file's own weight and style decide.
  struct FaceStyle {
    float weightMax = 400;
    bool italicCapable = false;  // font-style italic or oblique declared
  };
  std::optional<FaceStyle> faceStyle;
  // Starts the load of an Unloaded face and returns the segment as it is afterwards (a local() source can finish at
  // once). Null for the other states.
  std::function<WebFontSegment()> request;
  bool covers(uint32_t cp) const {
    if (ranges.empty()) return true;
    for (const auto& [first, last] : ranges)
      if (cp >= first && cp <= last) return true;
    return false;
  }
};

class Font : public RefCounted<Font> {
 public:
  // `cssFamily` is the first family of the FontDescription the font was made for ("Helvetica", "serif"): Blink's
  // HasValidAvgCharWidth exclusion list is keyed by that author-visible name, not by the font's own family. Empty when
  // the font is made without a description (then every font with an OS/2 average width is valid).
  Font(RefPtr<FontData> data, float size, FontSynthesis synthesis, std::optional<MetricsOverride> metricsOverride = std::nullopt,
       String cssFamily = String());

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
  // Width of the extra stroke Skia adds for synthetic bold (SkFont::setEmbolden, kStdFakeBoldInterp: size/24 at 9px
  // down to size/32 at 36px, interpolated in the size); 0 when the font is not synthetic bold. Paint fills the glyph
  // path and strokes it with this width (stroke and fill); glyphPath() itself stays the plain outline.
  float syntheticBoldExtra() const;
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
  // `webFonts` (may be null) is consulted before the installed fonts for every family, and for its metrics
  // overrides; families whose web font is still loading get an invisible stand-in (isLoadingFallback).
  FontList(FontDescription description, WebFontProvider* webFonts);
  const FontDescription& description() const { return description_; }
  // Primary font: the first available family (used for line metrics, units).
  const Font& primaryFont() const;
  // Font for one grapheme cluster (ZWJ sequences, VS15/VS16, keycaps, base +
  // combining marks stay in one font; locale-sensitive CJK fallback): first
  // family in the list whose font covers the cluster, then system fallback
  // (FontDatabase::fallbackFor). Never null; returns the primary font (with
  // .notdef) when nothing covers it. A font covers a cluster when its cmap has
  // every code point except default-ignorables (ZWJ, selectors, tags); emoji
  // presentation (VS16, ZWJ/keycap/flag/modifier sequences, Emoji_Presentation,
  // font-variant-emoji) takes the first colour font, text presentation (VS15)
  // avoids colour fonts; `locale` selects the CJK system fallback.
  RefPtr<Font> fontForCluster(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale);
  // Starts a new shaping run: Blink shapes the characters a run's fonts lack with the system fallback font chosen for
  // the first of them and gives it every later character it covers (FontFallbackIterator), instead of asking
  // CoreText per character. fontForCluster keeps the fallback fonts it picked since the last beginRun() and tries
  // them first; itemize() calls beginRun() at the start of each text run.
  void beginRun() { runFallbacks_.clear(); }
  // True when `font` was chosen as a stand-in while a web font is still in
  // its block period: layout uses its metrics, paint draws it transparent.
  bool isLoadingFallback(const Font& font) const;
  // All fonts tried so far (for the layout JSON dump / devtools).
  const std::vector<RefPtr<Font>>& fonts() const { return fonts_; }
  // PostScript name of the installed face behind `font` (the CSS.getPlatformFontsForNode name): family fonts,
  // loading stand-ins and system fallback fonts of this list; the data's own name for web fonts.
  String postScriptNameFor(const Font& font) const;
  // The PostScript name Chrome would report for the cluster (CSS.getPlatformFontsForNode), selected exactly like
  // fontForCluster but also choosing fonts whose outlines the engine cannot read (PingFang's 'hvgl'): layout JSON
  // dumps and the Chrome-parity tests use it.
  String faceNameForCluster(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale);
  // Web fonts: the style module registers FontData for family names before
  // the list is resolved. A FontList is rebuilt when a web font finishes
  // loading (FontFaceSet bumps a generation the style system compares).
  uint32_t generation() const { return generation_; }

 private:
  FontDescription description_;
  struct Entry {
    const FaceRecord* face = nullptr;  // installed face (nullptr: web font or the built-in font)
    RefPtr<Font> font;                 // null when the face's file cannot be loaded (e.g. PingFang's hvgl outlines)
    bool substitute = false;           // added because no family produced a font
    bool loadingStandIn = false;       // stands in for a web font in its block period
    // A web family split into unicode-range segments (or whose single face is not loaded yet): the segment for a
    // cluster is chosen per cluster. `font` is the representative loaded segment (null while none is loaded).
    std::vector<WebFontSegment> segments;
    std::vector<RefPtr<Font>> segmentFonts;  // parallel to `segments`; null until the segment is loaded
    RefPtr<Font> standIn;                    // invisible stand-in for a segment in its block period (made on demand)
  };
  struct Choice {
    const Entry* entry = nullptr;
    const FaceRecord* fallback = nullptr;
    RefPtr<Font> font;  // set for a web font segment: the font of that segment (overrides entry->font)
  };
  RefPtr<Font> segmentFont(Entry& entry, size_t index);
  RefPtr<Font> standInFor(size_t entryIndex);
  // The font of the web family `entry` for a cluster needing `needed` (CSS Fonts 4 section 5.2); `blocked` is set when
  // the face for the text is in its block period (the returned stand-in is drawn invisible).
  RefPtr<Font> webFontFor(size_t entryIndex, const std::vector<uint32_t>& needed, bool lenientBase);
  void rememberFallback(const FaceRecord* face);
  Choice choose(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale, bool renderableOnly);
  std::vector<Entry> entries_;
  std::vector<RefPtr<Font>> fonts_;
  std::vector<const FaceRecord*> faces_;  // parallel to fonts_ (nullptr for web fonts)
  std::vector<const FaceRecord*> runFallbacks_;  // most recent first, at most 3
  std::map<std::string, RefPtr<Font>> fallbackCache_;
  std::map<const Font*, const FaceRecord*> fallbackFaces_;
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
  // Metrics descriptors (ascent-override, descent-override, line-gap-override, size-adjust) of the face
  // matchWebFont returned for this family; the Font carries them and the FontCache keys on them.
  virtual std::optional<MetricsOverride> metricsOverrideFor(const FontDescription& desc, const String& family) {
    (void)desc;
    (void)family;
    return std::nullopt;
  }
  // Every face of the family that style matching keeps for the request, highest priority first (later declared
  // faces first), including faces not loaded yet. The default wraps matchWebFont as one segment without a range.
  virtual std::vector<WebFontSegment> matchWebFonts(const FontDescription& desc, const String& family);
};

// Font cache: FontData per file/face/variations, Font per (data, size, style).
class FontCache {
 public:
  static FontCache& instance();
  // The cache key includes the data, size, synthesis and the metrics override.
  RefPtr<Font> font(RefPtr<FontData> data, float size, FontSynthesis synthesis,
                    std::optional<MetricsOverride> metricsOverride = std::nullopt, String cssFamily = String());
  RefPtr<FontList> fontList(const FontDescription& desc, WebFontProvider* webFonts);
  void setWebFontGeneration(uint32_t generation);  // invalidates FontLists using web fonts
  void clear();

 private:
  struct Impl;
  FontCache();
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::fonts

// FontBuilder: font-* computed values -> fonts::FontDescription (CSS Fonts 4 §2-§3, docs/design/style.md §8).
// Created by w0-style; later owned by props-fonts-text.
#pragma once

#include <optional>
#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "base/string.h"
#include "dom/document.h"
#include "fonts/font_database.h"
#include "generated/css/keyword_ids.h"

namespace web::style {

class ComputedStyle;

// Specified font-size before resolution against the parent (CSS Fonts 4 §2.5).
struct FontSizeSpec {
  enum class Kind : uint8_t { Keyword, Length, Percentage, Larger, Smaller, Math } kind = Kind::Keyword;
  css::Keyword keyword{};   // Keyword: xx-small ... xxx-large
  float value = 0;          // Length: px (absolute, before zoom); Percentage: percent of the parent size
  bool isQuirky = false;
};

class FontBuilder {
 public:
  void setFamilies(std::vector<String>);  // -> families (generic keywords kept as names)
  void setSize(FontSizeSpec);             // -> specifiedSize, computedSize (keywords, %, math, monospace rule)
  void setWeight(int);
  void setStyle(fonts::FontStyle, float obliqueAngle);
  void setWidth(float);
  void setVariantLigatures(fonts::FontVariantLigatures);
  void setVariantCaps(fonts::FontVariantCaps);
  void setVariantNumeric(fonts::FontVariantNumeric);
  void setVariantEastAsian(fonts::FontVariantEastAsian);
  void setVariantAlternates(fonts::FontVariantAlternates);
  void setVariantPosition(fonts::FontVariantPosition);
  void setVariantEmoji(fonts::FontVariantEmoji);
  void setFeatureSettings(std::vector<fonts::Feature>);
  void setVariationSettings(std::vector<std::pair<uint32_t, float>>);
  void setKerning(fonts::FontKerning);
  void setOpticalSizing(bool auto_);
  void setPalette(const AtomicString& name);
  void setSizeAdjust(std::optional<float>);  // font-size-adjust (property)
  void setSynthesis(bool weight, bool style, bool smallCaps, bool position);
  void setTextRendering(fonts::TextRendering);
  void setOrientation(fonts::FontOrientation);
  void setLocale(const String&);  // lang / -webkit-locale
  // Resets every font property to its initial value (CSS-wide `initial` on a font longhand).
  void setInitialFamilies();
  void setInitialSize();
  bool hasChanges() const { return changed_; }
  void reset() { *this = FontBuilder(); }

  // The description for the element: the parent's (inherited) description with every property set here applied.
  fonts::FontDescription build(const ComputedStyle* parent, const dom::Document&) const;
  // CSS Fonts 4 §2.5 absolute-size keywords via Blink's FontSizeFunctions tables (strict and quirks variants,
  // bases 9-16 px); `fixedPitchBase` is the monospace rule (base 13 px when the family list is exactly monospace).
  static float keywordSize(css::Keyword, bool fixedPitchBase, dom::DocumentMode);
  static bool isMonospaceOnly(const std::vector<String>& families);

 private:
  std::optional<std::vector<String>> families_;
  std::optional<FontSizeSpec> size_;
  std::optional<int> weight_;
  std::optional<std::pair<fonts::FontStyle, float>> style_;
  std::optional<float> width_;
  fonts::FontDescription overrides_;  // variant/feature/... values, applied where the matching bit is set
  uint32_t setBits_ = 0;
  bool changed_ = false;
};

}  // namespace web::style

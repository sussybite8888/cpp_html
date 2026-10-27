// Owner: shaping-ot. The OpenType shaping pipeline (HarfBuzz hb_ot_shape_internal) and its plan cache, used by
// fonts::shape() (shaper.cpp) when the AAT planner does not take the run.
#pragma once

#include <memory>
#include <vector>

#include "fonts/shaping/ot_layout.h"

namespace web::fonts::ot {

// A feature applied to the clusters [start, end) only (hb_feature_t with a range).
struct RangeFeature {
  uint32_t tag, value, start, end;
};

// One run of characters in logical order: code points with the UTF-16 offset of each in the caller's text, plus
// up to five code points of context on either side (hb_buffer_add_utf16 pre/post context).
struct ShapeInput {
  std::vector<uint32_t> codepoints;
  std::vector<uint32_t> clusters;
  std::vector<uint32_t> preContext, postContext;
  bool beginningOfText = false, endOfText = false;
  std::vector<RangeFeature> rangeFeatures;
};

// The user features HarfBuzz receives for `options` (Blink's FontFeatures order: kern, ligatures, the
// variant and author features; letter-spacing disables liga/clig/calt/dlig/hlig before the author features).
std::vector<Feature> userFeaturesFor(const ShapeOptions& options);

// Parsed tables of a face, shared between plans (cached per FontData).
std::shared_ptr<const Face> faceFor(const Font& font);
// The shaping plan for (face, script, direction, language, features), cached like Blink's shape plan cache.
// `rangeTags` are features some runs apply to character ranges (non-global, HarfBuzz F_NONE).
std::shared_ptr<const Plan> planFor(const Font& font, const ShapeOptions& options, const std::vector<uint32_t>& rangeTags = {});

// Blink's HanKerning for `text-spacing-trim: normal`: `halt` / `vhal` on fullwidth punctuation that is
// adjacent to other punctuation (see han_kerning.cpp), for text[start, end) shaped with `font`.
std::vector<RangeFeature> hanKerningFeatures(const Font& font, StringView text, size_t start, size_t end, bool vertical);

// Shapes `input` with the OpenType tables of `font` (GSUB/GPOS, or the default positioning with legacy `kern`,
// `kerx` and `trak` where HarfBuzz's planner applies them); glyphs come out in visual order.
void shapeOpenType(const Font& font, const ShapeInput& input, const ShapeOptions& options, ShapeResult& out);

// Blink's OpenTypeCapsSupport::SupportsOpenTypeFeature: the feature is listed in the default language system of
// the GSUB script chosen for `script`, or, for fonts without GSUB, in the AAT `feat` table (smcp, c2sc, pcap,
// c2pc, unic map to the lower/upper case small and petite caps selectors).
bool fontSupportsCapsFeature(const FontData& data, unicode::Script script, uint32_t feature);

}  // namespace web::fonts::ot

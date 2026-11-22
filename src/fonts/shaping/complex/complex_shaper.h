// Owner: shaping-complex. Script-specific shapers (Arabic, Hebrew, Indic, USE,
// Khmer, Myanmar, Thai/Lao, Hangul, Tibetan). Created by w0-lower-modules as the
// dispatch point declared in WORKPLAN §2.1; shaping-ot's shape() asks
// complexShaperFor(script) and falls back to the default shaper when null.
#pragma once

#include <vector>

#include "fonts/font_database.h"
#include "generated/unicode/ucd_tables.h"

namespace web::fonts {

class ComplexShaper {
 public:
  virtual ~ComplexShaper() = default;
  // Short name for diagnostics ("arabic", "indic", "use", ...).
  virtual const char* name() const = 0;
  // Appends the script's default OpenType features, in application order,
  // before the CSS features of shapeOptionsFor().
  virtual void collectFeatures(std::vector<Feature>& features) const = 0;
};

// The shaper for `script`, or nullptr when the default shaper handles it. The returned object also derives
// from ot::ShaperHooks; per plan it chooses the shaper HarfBuzz's hb_ot_shaper_categorize would for the GSUB
// script the font provides (Arabic, Hebrew, Thai/Lao, Hangul, Indic, Khmer, Myanmar, USE, or the default).
const ComplexShaper* complexShaperFor(unicode::Script script);

}  // namespace web::fonts

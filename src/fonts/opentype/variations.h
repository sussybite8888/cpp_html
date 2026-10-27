// Owner: fonts-outlines. OpenType font variations: fvar, avar (v1 and v2), gvar, HVAR/VVAR/MVAR and the shared
// ItemVariationStore / DeltaSetIndexMap structures (also used by CFF2 blend and, through shaping-ot, by GDEF/GPOS
// variation indices).
//
// Specs: OpenType 1.9 §fvar, §avar, §gvar, §HVAR, §VVAR, §MVAR, "OpenType Font Variations Common Table Formats"
// (tuple variation stores, packed numbers, ItemVariationStore, DeltaSetIndexMap) and the avar version 2 draft that
// shipped in OpenType 1.9. Normalized coordinates are floats in [-1, 1] quantized to F2Dot14 like HarfBuzz and
// FreeType do, one per fvar axis in axis order.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"
#include "gfx/geometry.h"

namespace web::fonts::opentype {

using NormalizedCoords = std::vector<float>;

// --- Item variation store ------------------------------------------------------------------

// DeltaSetIndexMap (formats 0 and 1): entry -> (outer, inner) index.
class DeltaSetIndexMap {
 public:
  bool init(ByteSpan data);  // `data` starts at the map header
  bool valid() const { return count_ != 0; }
  // Indices past the last entry use the last entry (OpenType: "the last entry is repeated").
  bool map(uint32_t index, uint16_t& outer, uint16_t& inner) const;

 private:
  ByteSpan data_;
  uint32_t count_ = 0;
  uint8_t entrySize_ = 0, innerBits_ = 0;
  size_t entriesAt_ = 0;
};

class ItemVariationStore {
 public:
  bool init(ByteSpan store);  // `store` starts at the ItemVariationStore header (format 1)
  bool valid() const { return dataCount_ != 0; }
  uint32_t dataCount() const { return dataCount_; }  // number of ItemVariationData subtables
  // Sum over the regions of delta set (outer, inner) of scalar(region) * delta. 0 for out-of-range indices.
  float delta(uint16_t outer, uint16_t inner, const NormalizedCoords& coords) const;
  // Number of regions referenced by the ItemVariationData subtable `outer` (CFF2 blend: k), 0 if out of range.
  uint32_t regionIndexCount(uint16_t outer) const;
  // The scalars of those regions at `coords` (size regionIndexCount(outer)); false if `outer` is out of range.
  bool regionScalars(uint16_t outer, const NormalizedCoords& coords, std::vector<float>& out) const;

 private:
  float regionScalar(uint32_t region, const NormalizedCoords& coords) const;
  ByteSpan data_;
  uint32_t dataCount_ = 0;
  size_t regionListAt_ = 0;
  uint32_t axisCount_ = 0, regionCount_ = 0;
};

// --- fvar / avar ---------------------------------------------------------------------------

struct FvarAxis {
  uint32_t tag = 0;
  float minValue = 0, defaultValue = 0, maxValue = 0;
  uint16_t flags = 0;  // bit 0 HIDDEN_AXIS
  uint16_t nameId = 0;
};
struct FvarInstance {
  uint16_t nameId = 0;
  uint16_t postScriptNameId = 0xFFFF;  // 0xFFFF when the record has none
  std::vector<float> coordinates;      // user-space values, one per axis
};

class Fvar {
 public:
  bool init(ByteSpan data);
  const std::vector<FvarAxis>& axes() const { return axes_; }
  const std::vector<FvarInstance>& instances() const { return instances_; }
  // User-space value -> [-1, 1] before avar (clamped to the axis range).
  float normalize(size_t axis, float value) const;

 private:
  std::vector<FvarAxis> axes_;
  std::vector<FvarInstance> instances_;
};

class Avar {
 public:
  bool init(ByteSpan data);
  bool valid() const { return axisCount_ != 0; }
  // Applies the segment maps (v1) and, for version 2, the variation-store deltas to normalized coordinates.
  void apply(NormalizedCoords& coords) const;

 private:
  float mapSegment(size_t axis, float v) const;
  ByteSpan data_;
  std::vector<size_t> segmentAt_;  // offset of axis i's SegmentMap
  uint16_t axisCount_ = 0;
  DeltaSetIndexMap axisIndexMap_;
  ItemVariationStore store_;
};

// Full user -> normalized pipeline: fvar normalize, avar v1/v2, F2Dot14 quantization. Unknown axis tags are
// ignored; axes not mentioned get their default (0).
NormalizedCoords normalizeCoordinates(const Fvar& fvar, const Avar* avar, const std::vector<std::pair<uint32_t, float>>& user);
inline bool allZero(const NormalizedCoords& c) {
  for (float v : c)
    if (v != 0) return false;
  return true;
}

// --- gvar ----------------------------------------------------------------------------------

class Gvar {
 public:
  bool init(ByteSpan data, uint32_t numGlyphs);
  bool hasData(GlyphId g) const;
  // Per-point deltas of glyph `g` at `coords` (§gvar "Processing"). `points` is the glyph's unmodified point array
  // followed by the four phantom points; `contourEnds` are the end-point indices of its contours (empty for a
  // composite glyph, where each "point" is a component offset and no IUP inference is done). `deltas` is resized
  // to points.size(). Returns false when the glyph has no variation data or it is malformed (deltas then all 0).
  bool deltas(GlyphId g, const NormalizedCoords& coords, const std::vector<gfx::Point>& points,
              const std::vector<uint16_t>& contourEnds, std::vector<gfx::Point>& deltas) const;

 private:
  ByteSpan glyphData(GlyphId g) const;
  ByteSpan data_;
  uint32_t numGlyphs_ = 0;
  uint16_t axisCount_ = 0, sharedTupleCount_ = 0, flags_ = 0;
  size_t sharedTuplesAt_ = 0, offsetsAt_ = 0, dataArrayAt_ = 0;
};

// --- HVAR / VVAR / MVAR --------------------------------------------------------------------

class MetricsVariations {
 public:
  enum class Kind : uint8_t { Advance = 0, LeadingBearing = 1, TrailingBearing = 2, VerticalOrigin = 3 };
  bool init(ByteSpan data, bool vertical);
  bool valid() const { return store_.valid(); }
  bool has(Kind k) const;
  // Delta in font units (float); Advance without a mapping uses (outer 0, inner = glyph id).
  float delta(Kind k, GlyphId g, const NormalizedCoords& coords) const;

 private:
  ByteSpan data_;
  ItemVariationStore store_;
  uint32_t mapOffset_[4] = {0, 0, 0, 0};
};

class Mvar {
 public:
  bool init(ByteSpan data);
  bool valid() const { return store_.valid(); }
  // Delta for a value tag ('hasc', 'hdsc', 'hlgp', 'vasc', 'vdsc', 'vlgp', 'xhgt', 'cpht', 'undo', 'unds', 'stro',
  // 'strs', ...); 0 when the tag has no record.
  float delta(uint32_t tag, const NormalizedCoords& coords) const;

 private:
  ByteSpan data_;
  ItemVariationStore store_;
  size_t recordsAt_ = 0;
  uint32_t recordCount_ = 0, recordSize_ = 0;
};

}  // namespace web::fonts::opentype

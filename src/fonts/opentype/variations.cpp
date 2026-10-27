// Owner: fonts-outlines. Font variations (see variations.h).
#include "fonts/opentype/variations.h"

#include <algorithm>
#include <cmath>

namespace web::fonts::opentype {

namespace {
constexpr size_t kMaxAxes = 128;
constexpr float kF2Dot14 = 1.0f / 16384.0f;

float f2dot14At(const ByteReader& r, size_t at) { return static_cast<float>(r.i16beAt(at)) * kF2Dot14; }
float fixedAt(const ByteReader& r, size_t at) { return static_cast<float>(static_cast<int32_t>(r.u32beAt(at))) / 65536.0f; }
}  // namespace

// --- DeltaSetIndexMap ------------------------------------------------------------------------

bool DeltaSetIndexMap::init(ByteSpan data) {
  // §DeltaSetIndexMap: u8 format (0: u16 mapCount, 1: u32 mapCount), u8 entryFormat, mapCount, mapData.
  ByteReader r(data);
  if (data.size() < 4) return false;
  uint8_t format = r.u8At(0), entryFormat = r.u8At(1);
  if (format > 1) return false;
  uint64_t count = format == 0 ? r.u16beAt(2) : r.u32beAt(2);
  entriesAt_ = format == 0 ? 4 : 6;
  entrySize_ = static_cast<uint8_t>(((entryFormat >> 4) & 3) + 1);
  innerBits_ = static_cast<uint8_t>((entryFormat & 0xF) + 1);
  if (entriesAt_ > data.size()) return false;
  count_ = static_cast<uint32_t>(std::min<uint64_t>(count, (data.size() - entriesAt_) / entrySize_));
  data_ = data;
  return count_ != 0;
}

bool DeltaSetIndexMap::map(uint32_t index, uint16_t& outer, uint16_t& inner) const {
  if (!count_) return false;
  index = std::min(index, count_ - 1);
  ByteReader r(data_);
  uint32_t v = 0;
  for (uint8_t i = 0; i < entrySize_; ++i) v = (v << 8) | r.u8At(entriesAt_ + static_cast<size_t>(index) * entrySize_ + i);
  uint32_t mask = innerBits_ >= 32 ? 0xFFFFFFFFu : ((1u << innerBits_) - 1);
  inner = static_cast<uint16_t>(v & mask);
  outer = static_cast<uint16_t>(innerBits_ >= 32 ? 0 : v >> innerBits_);
  return true;
}

// --- ItemVariationStore ------------------------------------------------------------------------

bool ItemVariationStore::init(ByteSpan store) {
  // §ItemVariationStore: u16 format (1), Offset32 variationRegionListOffset, u16 itemVariationDataCount, Offset32[].
  if (store.size() < 8) return false;
  ByteReader r(store);
  if (r.u16beAt(0) != 1) return false;
  size_t regionList = r.u32beAt(2);
  uint32_t count = r.u16beAt(6);
  if (regionList + 4 > store.size() || 8 + static_cast<size_t>(count) * 4 > store.size()) return false;
  axisCount_ = r.u16beAt(regionList);
  regionCount_ = r.u16beAt(regionList + 2);
  if (axisCount_ > kMaxAxes || regionList + 4 + static_cast<size_t>(axisCount_) * regionCount_ * 6 > store.size()) return false;
  data_ = store;
  regionListAt_ = regionList;
  dataCount_ = count;
  return count != 0;
}

float ItemVariationStore::regionScalar(uint32_t region, const NormalizedCoords& coords) const {
  // §Algorithm for interpolation of instance values: product of per-axis factors.
  ByteReader r(data_);
  float scalar = 1;
  for (uint32_t a = 0; a < axisCount_; ++a) {
    size_t at = regionListAt_ + 4 + (static_cast<size_t>(region) * axisCount_ + a) * 6;
    float start = f2dot14At(r, at), peak = f2dot14At(r, at + 2), end = f2dot14At(r, at + 4);
    float c = a < coords.size() ? coords[a] : 0;
    if (start > peak || peak > end) continue;                 // invalid axis record: ignored
    if (start < 0 && end > 0 && peak != 0) continue;          // region spans the default: ignored
    if (peak == 0 || c == peak) continue;
    if (c <= start || c >= end) return 0;
    scalar *= c < peak ? (c - start) / (peak - start) : (end - c) / (end - peak);
  }
  return scalar;
}

uint32_t ItemVariationStore::regionIndexCount(uint16_t outer) const {
  if (outer >= dataCount_) return 0;
  ByteReader r(data_);
  size_t at = r.u32beAt(8 + static_cast<size_t>(outer) * 4);
  return at + 6 <= data_.size() ? r.u16beAt(at + 4) : 0;
}

bool ItemVariationStore::regionScalars(uint16_t outer, const NormalizedCoords& coords, std::vector<float>& out) const {
  out.clear();
  if (outer >= dataCount_) return false;
  ByteReader r(data_);
  size_t at = r.u32beAt(8 + static_cast<size_t>(outer) * 4);
  if (at + 6 > data_.size()) return false;
  uint32_t n = r.u16beAt(at + 4);
  if (at + 6 + static_cast<size_t>(n) * 2 > data_.size()) return false;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t region = r.u16beAt(at + 6 + static_cast<size_t>(i) * 2);
    out.push_back(region < regionCount_ ? regionScalar(region, coords) : 0.0f);
  }
  return true;
}

float ItemVariationStore::delta(uint16_t outer, uint16_t inner, const NormalizedCoords& coords) const {
  if (outer >= dataCount_) return 0;
  ByteReader r(data_);
  size_t at = r.u32beAt(8 + static_cast<size_t>(outer) * 4);
  if (at + 6 > data_.size()) return 0;
  uint32_t itemCount = r.u16beAt(at), wordField = r.u16beAt(at + 2), regions = r.u16beAt(at + 4);
  if (inner >= itemCount) return 0;
  bool longWords = (wordField & 0x8000) != 0;
  uint32_t words = std::min<uint32_t>(wordField & 0x7FFF, regions);
  size_t small = longWords ? 2 : 1, big = longWords ? 4 : 2;
  size_t rowSize = words * big + (regions - words) * small;
  size_t row = at + 6 + static_cast<size_t>(regions) * 2 + static_cast<size_t>(inner) * rowSize;
  if (row + rowSize > data_.size()) return 0;
  float sum = 0;
  size_t p = row;
  for (uint32_t i = 0; i < regions; ++i) {
    int32_t d;
    if (i < words) {
      d = longWords ? static_cast<int32_t>(r.u32beAt(p)) : r.i16beAt(p);
      p += big;
    } else {
      d = longWords ? r.i16beAt(p) : static_cast<int8_t>(r.u8At(p));
      p += small;
    }
    if (d == 0) continue;
    uint32_t region = r.u16beAt(at + 6 + static_cast<size_t>(i) * 2);
    if (region >= regionCount_) continue;
    float s = regionScalar(region, coords);
    if (s != 0) sum += s * static_cast<float>(d);
  }
  return sum;
}

// --- fvar --------------------------------------------------------------------------------------

bool Fvar::init(ByteSpan data) {
  // §fvar: u16 major, minor, Offset16 axesArrayOffset, u16 reserved, axisCount, axisSize, instanceCount, instanceSize.
  if (data.size() < 16) return false;
  ByteReader r(data);
  size_t axesAt = r.u16beAt(4);
  size_t axisCount = r.u16beAt(8), axisSize = r.u16beAt(10), instanceCount = r.u16beAt(12), instanceSize = r.u16beAt(14);
  if (axisCount == 0 || axisCount > kMaxAxes || axisSize < 20) return false;
  if (axesAt + axisCount * axisSize > data.size()) return false;
  for (size_t i = 0; i < axisCount; ++i) {
    size_t at = axesAt + i * axisSize;
    FvarAxis a;
    a.tag = r.u32beAt(at);
    a.minValue = fixedAt(r, at + 4);
    a.defaultValue = fixedAt(r, at + 8);
    a.maxValue = fixedAt(r, at + 12);
    a.flags = r.u16beAt(at + 16);
    a.nameId = r.u16beAt(at + 18);
    if (a.maxValue < a.minValue) std::swap(a.minValue, a.maxValue);
    a.defaultValue = std::max(a.minValue, std::min(a.maxValue, a.defaultValue));
    axes_.push_back(a);
  }
  size_t instancesAt = axesAt + axisCount * axisSize;
  if (instanceSize >= 4 + axisCount * 4) {
    for (size_t i = 0; i < std::min<size_t>(instanceCount, 4096); ++i) {
      size_t at = instancesAt + i * instanceSize;
      if (at + instanceSize > data.size()) break;
      FvarInstance in;
      in.nameId = r.u16beAt(at);
      for (size_t a = 0; a < axisCount; ++a) in.coordinates.push_back(fixedAt(r, at + 4 + a * 4));
      if (instanceSize >= 6 + axisCount * 4) in.postScriptNameId = r.u16beAt(at + 4 + axisCount * 4);
      instances_.push_back(std::move(in));
    }
  }
  return true;
}

float Fvar::normalize(size_t axis, float value) const {
  // §Algorithm for normalization of user coordinates.
  if (axis >= axes_.size() || !std::isfinite(value)) return 0;
  const FvarAxis& a = axes_[axis];
  float v = std::max(a.minValue, std::min(a.maxValue, value));
  if (v == a.defaultValue) return 0;
  if (v < a.defaultValue) return (v - a.defaultValue) / (a.defaultValue - a.minValue);
  return (v - a.defaultValue) / (a.maxValue - a.defaultValue);
}

// --- avar --------------------------------------------------------------------------------------

bool Avar::init(ByteSpan data) {
  // §avar: u16 majorVersion (1 or 2), minorVersion, reserved, axisCount, then axisCount SegmentMaps
  // (u16 positionMapCount, {F2Dot14 fromCoordinate, toCoordinate}[]); version 2 appends
  // Offset32 axisIndexMapOffset and Offset32 varStoreOffset.
  if (data.size() < 8) return false;
  ByteReader r(data);
  uint16_t major = r.u16beAt(0);
  if (major != 1 && major != 2) return false;
  uint16_t axes = r.u16beAt(6);
  if (axes > kMaxAxes) return false;
  size_t pos = 8;
  segmentAt_.clear();
  for (uint16_t i = 0; i < axes; ++i) {
    if (pos + 2 > data.size()) return false;
    segmentAt_.push_back(pos);
    pos += 2 + static_cast<size_t>(r.u16beAt(pos)) * 4;
    if (pos > data.size()) return false;
  }
  data_ = data;
  axisCount_ = axes;
  if (major == 2 && pos + 8 <= data.size()) {
    size_t mapOff = r.u32beAt(pos), storeOff = r.u32beAt(pos + 4);
    if (mapOff && mapOff < data.size()) axisIndexMap_.init(data.subspan(mapOff));
    if (storeOff && storeOff < data.size()) store_.init(data.subspan(storeOff));
  }
  return axes != 0;
}

float Avar::mapSegment(size_t axis, float v) const {
  ByteReader r(data_);
  size_t at = segmentAt_[axis];
  size_t n = r.u16beAt(at);
  if (n == 0) return v;
  auto from = [&](size_t i) { return f2dot14At(r, at + 2 + i * 4); };
  auto to = [&](size_t i) { return f2dot14At(r, at + 2 + i * 4 + 2); };
  if (n == 1) return v - from(0) + to(0);  // HarfBuzz: a single mapping is a pure shift
  size_t i = 0;
  while (i < n && v > from(i)) ++i;
  if (i == n) return v - from(n - 1) + to(n - 1);
  if (v == from(i)) return to(i);
  if (i == 0) return v - from(0) + to(0);
  float f0 = from(i - 1), f1 = from(i), t0 = to(i - 1), t1 = to(i);
  return f1 == f0 ? t0 : t0 + (t1 - t0) * (v - f0) / (f1 - f0);
}

void Avar::apply(NormalizedCoords& coords) const {
  if (!axisCount_) return;
  for (size_t i = 0; i < std::min<size_t>(axisCount_, coords.size()); ++i) coords[i] = std::max(-1.0f, std::min(1.0f, mapSegment(i, coords[i])));
  if (!store_.valid()) return;
  // Version 2: deltas (in F2Dot14 units) keyed by the post-segment coordinates move each axis again.
  const NormalizedCoords mapped = coords;
  for (size_t i = 0; i < coords.size(); ++i) {
    uint16_t outer = 0, inner = static_cast<uint16_t>(i);
    if (axisIndexMap_.valid() && !axisIndexMap_.map(static_cast<uint32_t>(i), outer, inner)) continue;
    float d = store_.delta(outer, inner, mapped) * kF2Dot14;
    coords[i] = std::max(-1.0f, std::min(1.0f, mapped[i] + d));
  }
}

NormalizedCoords normalizeCoordinates(const Fvar& fvar, const Avar* avar, const std::vector<std::pair<uint32_t, float>>& user) {
  NormalizedCoords out(fvar.axes().size(), 0.0f);
  for (size_t i = 0; i < out.size(); ++i)
    for (auto it = user.rbegin(); it != user.rend(); ++it)
      if (it->first == fvar.axes()[i].tag) {
        out[i] = fvar.normalize(i, it->second);
        break;
      }
  if (avar && avar->valid()) avar->apply(out);
  for (float& v : out) v = std::round(std::max(-1.0f, std::min(1.0f, v)) * 16384.0f) * kF2Dot14;  // F2Dot14 like HarfBuzz
  return out;
}

// --- gvar --------------------------------------------------------------------------------------

namespace {
bool readPackedPoints(ByteReader& r, std::vector<uint16_t>& points, bool& all) {
  // §Packed point numbers.
  points.clear();
  all = false;
  uint32_t count = r.u8();
  if (count == 0) {
    all = true;
    return !r.failed();
  }
  if (count & 0x80) count = ((count & 0x7F) << 8) | r.u8();
  uint32_t value = 0;
  while (points.size() < count && !r.failed()) {
    uint8_t control = r.u8();
    uint32_t run = (control & 0x7F) + 1;
    bool words = (control & 0x80) != 0;
    for (uint32_t i = 0; i < run && points.size() < count; ++i) {
      value += words ? r.u16be() : r.u8();
      if (r.failed()) return false;
      points.push_back(static_cast<uint16_t>(std::min<uint32_t>(value, 0xFFFF)));
    }
  }
  return !r.failed();
}

bool readPackedDeltas(ByteReader& r, size_t n, std::vector<float>& out) {
  // §Packed deltas.
  out.assign(n, 0.0f);
  size_t i = 0;
  while (i < n) {
    uint8_t control = r.u8();
    if (r.failed()) return false;
    size_t run = (control & 0x3F) + 1;
    for (size_t k = 0; k < run && i < n; ++k, ++i) {
      if (control & 0x80) continue;  // DELTAS_ARE_ZERO
      float v = (control & 0x40) ? static_cast<float>(r.i16be()) : static_cast<float>(static_cast<int8_t>(r.u8()));
      if (r.failed()) return false;
      out[i] = v;
    }
  }
  return true;
}

float inferDelta(float target, float c1, float d1, float c2, float d2) {
  // Interpolation of an untouched coordinate between two touched ones (§IUP; HarfBuzz infer_delta).
  if (c1 == c2) return d1 == d2 ? d1 : 0.0f;
  if (target <= std::min(c1, c2)) return c1 < c2 ? d1 : d2;
  if (target >= std::max(c1, c2)) return c1 > c2 ? d1 : d2;
  return d1 + (target - c1) / (c2 - c1) * (d2 - d1);
}

// Interpolates the untouched points of one contour [first, last] for one dimension.
void iupContour(size_t first, size_t last, const std::vector<float>& orig, std::vector<float>& delta, const std::vector<uint8_t>& touched) {
  std::vector<size_t> refs;
  for (size_t i = first; i <= last; ++i)
    if (touched[i]) refs.push_back(i);
  if (refs.empty()) return;
  if (refs.size() == 1) {
    for (size_t i = first; i <= last; ++i)
      if (i != refs[0]) delta[i] = delta[refs[0]];
    return;
  }
  const size_t n = last - first + 1;
  for (size_t k = 0; k < refs.size(); ++k) {
    size_t a = refs[k], b = refs[(k + 1) % refs.size()];
    for (size_t i = (a - first + 1) % n; (i + first) != b; i = (i + 1) % n) {
      size_t p = i + first;
      delta[p] = inferDelta(orig[p], orig[a], delta[a], orig[b], delta[b]);
    }
  }
}
}  // namespace

bool Gvar::init(ByteSpan data, uint32_t numGlyphs) {
  // §gvar header: u16 major, minor, axisCount, sharedTupleCount, Offset32 sharedTuplesOffset, u16 glyphCount,
  // u16 flags (bit 0: long offsets), Offset32 glyphVariationDataArrayOffset, then glyphCount + 1 offsets.
  if (data.size() < 20) return false;
  ByteReader r(data);
  if (r.u16beAt(0) != 1) return false;
  axisCount_ = r.u16beAt(4);
  sharedTupleCount_ = r.u16beAt(6);
  sharedTuplesAt_ = r.u32beAt(8);
  numGlyphs_ = std::min<uint32_t>(r.u16beAt(12), numGlyphs);
  flags_ = r.u16beAt(14);
  dataArrayAt_ = r.u32beAt(16);
  offsetsAt_ = 20;
  size_t entry = (flags_ & 1) ? 4 : 2;
  if (axisCount_ == 0 || axisCount_ > kMaxAxes || offsetsAt_ + (static_cast<size_t>(numGlyphs_) + 1) * entry > data.size() ||
      dataArrayAt_ > data.size() || sharedTuplesAt_ + static_cast<size_t>(sharedTupleCount_) * axisCount_ * 2 > data.size())
    return false;
  data_ = data;
  return true;
}

ByteSpan Gvar::glyphData(GlyphId g) const {
  if (g >= numGlyphs_) return {};
  ByteReader r(data_);
  size_t a, b;
  if (flags_ & 1) {
    a = r.u32beAt(offsetsAt_ + static_cast<size_t>(g) * 4);
    b = r.u32beAt(offsetsAt_ + static_cast<size_t>(g) * 4 + 4);
  } else {
    a = static_cast<size_t>(r.u16beAt(offsetsAt_ + static_cast<size_t>(g) * 2)) * 2;
    b = static_cast<size_t>(r.u16beAt(offsetsAt_ + static_cast<size_t>(g) * 2 + 2)) * 2;
  }
  if (b <= a || dataArrayAt_ + b > data_.size()) return {};
  return data_.subspan(dataArrayAt_ + a, b - a);
}

bool Gvar::hasData(GlyphId g) const { return !glyphData(g).empty(); }

bool Gvar::deltas(GlyphId g, const NormalizedCoords& coords, const std::vector<gfx::Point>& points,
                  const std::vector<uint16_t>& ends, std::vector<gfx::Point>& out) const {
  out.assign(points.size(), gfx::Point(0, 0));
  ByteSpan gd = glyphData(g);
  if (gd.size() < 4) return false;
  ByteReader hr(gd, 4);
  const uint16_t countField = ByteReader(gd).u16beAt(0);
  const size_t serialized = ByteReader(gd).u16beAt(2);
  const uint32_t tupleCount = countField & 0x0FFF;
  if (serialized > gd.size()) return false;
  ByteReader dr(gd, serialized);
  std::vector<uint16_t> sharedPoints;
  bool sharedAll = false;
  if ((countField & 0x8000) && !readPackedPoints(dr, sharedPoints, sharedAll)) return false;
  size_t dataPos = dr.position();
  ByteReader tupleReader(gd);
  const size_t realPoints = points.size() >= 4 ? points.size() - 4 : 0;
  std::vector<float> ox, oy, tdx, tdy, px, py;
  std::vector<uint8_t> touched;
  std::vector<float> peak(axisCount_), start(axisCount_), end(axisCount_);
  bool any = false;
  for (uint32_t t = 0; t < tupleCount; ++t) {
    size_t dataSize = hr.u16be();
    uint16_t tupleIndex = hr.u16be();
    if (tupleIndex & 0x8000) {
      for (float& p : peak) p = static_cast<float>(hr.i16be()) * kF2Dot14;
    } else {
      size_t shared = tupleIndex & 0x0FFF;
      for (uint16_t a = 0; a < axisCount_; ++a)
        peak[a] = shared < sharedTupleCount_ ? f2dot14At(ByteReader(data_), sharedTuplesAt_ + (shared * axisCount_ + a) * 2) : 0.0f;
    }
    const bool intermediate = (tupleIndex & 0x4000) != 0;
    if (intermediate) {
      for (float& s : start) s = static_cast<float>(hr.i16be()) * kF2Dot14;
      for (float& e : end) e = static_cast<float>(hr.i16be()) * kF2Dot14;
    }
    if (hr.failed()) break;
    const size_t mine = dataPos;
    dataPos += dataSize;
    if (mine + dataSize > gd.size()) break;

    float scalar = 1;
    for (uint16_t a = 0; a < axisCount_ && scalar != 0; ++a) {
      float c = a < coords.size() ? coords[a] : 0, pk = peak[a];
      if (pk == 0 || c == pk) continue;
      if (!intermediate) {
        if (c == 0 || c < std::min(0.0f, pk) || c > std::max(0.0f, pk)) scalar = 0;
        else scalar *= c / pk;
      } else if (start[a] > pk || pk > end[a] || (start[a] < 0 && end[a] > 0)) {
        continue;  // invalid intermediate region on this axis (OpenType gvar, HarfBuzz): the axis does not participate
      } else if (c <= start[a] || c >= end[a]) {
        scalar = 0;
      } else {
        scalar *= c < pk ? (c - start[a]) / (pk - start[a]) : (end[a] - c) / (end[a] - pk);
      }
    }
    if (scalar == 0) continue;

    ByteReader pr(gd.subspan(mine, dataSize));
    std::vector<uint16_t> privatePoints;
    bool all = sharedAll;
    const std::vector<uint16_t>* pts = &sharedPoints;
    if (tupleIndex & 0x2000) {
      if (!readPackedPoints(pr, privatePoints, all)) continue;
      pts = &privatePoints;
    }
    size_t n = all ? points.size() : pts->size();
    if (!readPackedDeltas(pr, n, px) || !readPackedDeltas(pr, n, py)) continue;
    any = true;
    if (all) {
      for (size_t i = 0; i < n; ++i) {
        out[i].x += scalar * px[i];
        out[i].y += scalar * py[i];
      }
      continue;
    }
    tdx.assign(points.size(), 0.0f);
    tdy.assign(points.size(), 0.0f);
    touched.assign(points.size(), 0);
    for (size_t k = 0; k < n; ++k) {
      size_t idx = (*pts)[k];
      if (idx >= points.size()) continue;
      tdx[idx] = px[k];
      tdy[idx] = py[k];
      touched[idx] = 1;
    }
    if (!ends.empty()) {  // simple glyph: infer the untouched outline points (not the phantoms)
      ox.resize(points.size());
      oy.resize(points.size());
      for (size_t i = 0; i < points.size(); ++i) ox[i] = points[i].x, oy[i] = points[i].y;
      size_t first = 0;
      for (uint16_t e : ends) {
        if (e < first || e >= realPoints) break;
        iupContour(first, e, ox, tdx, touched);
        iupContour(first, e, oy, tdy, touched);
        first = static_cast<size_t>(e) + 1;
      }
    }
    for (size_t i = 0; i < points.size(); ++i) {
      out[i].x += scalar * tdx[i];
      out[i].y += scalar * tdy[i];
    }
  }
  return any;
}

// --- HVAR / VVAR / MVAR ----------------------------------------------------------------------

bool MetricsVariations::init(ByteSpan data, bool vertical) {
  // §HVAR / §VVAR: u16 major, minor, Offset32 itemVariationStoreOffset, then Offset32 mappings:
  // HVAR advanceWidth, lsb, rsb; VVAR advanceHeight, tsb, bsb, vOrg.
  if (data.size() < 20) return false;
  ByteReader r(data);
  size_t storeAt = r.u32beAt(4);
  if (storeAt == 0 || storeAt >= data.size() || !store_.init(data.subspan(storeAt))) return false;
  data_ = data;
  for (int i = 0; i < (vertical ? 4 : 3); ++i) mapOffset_[i] = r.u32beAt(8 + static_cast<size_t>(i) * 4);
  return true;
}

bool MetricsVariations::has(Kind k) const { return store_.valid() && (k == Kind::Advance || mapOffset_[static_cast<int>(k)] != 0); }

float MetricsVariations::delta(Kind k, GlyphId g, const NormalizedCoords& coords) const {
  if (!store_.valid()) return 0;
  uint32_t off = mapOffset_[static_cast<int>(k)];
  uint16_t outer = 0, inner = g;
  if (off == 0) {
    if (k != Kind::Advance) return 0;
  } else {
    DeltaSetIndexMap map;
    if (off >= data_.size() || !map.init(data_.subspan(off)) || !map.map(g, outer, inner)) return 0;
  }
  return store_.delta(outer, inner, coords);
}

bool Mvar::init(ByteSpan data) {
  // §MVAR: u16 major, minor, reserved, valueRecordSize, valueRecordCount, Offset16 itemVariationStoreOffset;
  // records {Tag valueTag, u16 deltaSetOuterIndex, u16 deltaSetInnerIndex}.
  if (data.size() < 12) return false;
  ByteReader r(data);
  recordSize_ = r.u16beAt(6);
  recordCount_ = r.u16beAt(8);
  size_t storeAt = r.u16beAt(10);
  recordsAt_ = 12;
  if (recordSize_ < 8 || storeAt == 0 || storeAt >= data.size() || recordsAt_ + static_cast<size_t>(recordCount_) * recordSize_ > data.size()) return false;
  if (!store_.init(data.subspan(storeAt))) return false;
  data_ = data;
  return true;
}

float Mvar::delta(uint32_t tag, const NormalizedCoords& coords) const {
  if (!store_.valid()) return 0;
  ByteReader r(data_);
  for (uint32_t i = 0; i < recordCount_; ++i) {
    size_t at = recordsAt_ + static_cast<size_t>(i) * recordSize_;
    if (r.u32beAt(at) == tag) return store_.delta(r.u16beAt(at + 4), r.u16beAt(at + 6), coords);
  }
  return 0;
}

}  // namespace web::fonts::opentype

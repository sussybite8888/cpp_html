// Owner: shaping-ot. OpenType Layout common structures (Coverage, ClassDef, GDEF, ScriptList/FeatureList/
// LookupList, FeatureVariations), the shaping buffer, the feature map builder and OpenType script/language tags.
//
// Specs: OpenType 1.9.1 "OpenType Layout Common Table Formats" and "GDEF". Behaviour follows HarfBuzz:
// hb-ot-layout-common.hh (Coverage, ClassDef, FeatureVariations), hb-ot-layout.cc (script/language selection,
// GDEF blocklist), hb-buffer.cc (buffer operations), hb-ot-map.cc (feature map compilation), hb-ot-tag.cc (tags).
#include "fonts/shaping/ot_layout.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "base/utf.h"
#include "unicode/normalize.h"

namespace web::fonts::ot {

// --- Coverage and ClassDef (Common Table Formats §Coverage Table, §Class Definition Table) ------------------

unsigned coverageIndex(Table cov, uint32_t glyph) {
  switch (cov.u16(0)) {
    case 1: {  // sorted glyph array
      unsigned lo = 0, hi = cov.u16(2);
      while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        uint16_t g = cov.u16(4 + 2 * static_cast<size_t>(mid));
        if (glyph < g) hi = mid;
        else if (glyph > g) lo = mid + 1;
        else return mid;
      }
      return kNotCovered;
    }
    case 2: {  // range records (start, end, startCoverageIndex)
      unsigned lo = 0, hi = cov.u16(2);
      while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        size_t r = 4 + 6 * static_cast<size_t>(mid);
        uint16_t first = cov.u16(r), last = cov.u16(r + 2);
        if (glyph < first) hi = mid;
        else if (glyph > last) lo = mid + 1;
        else return cov.u16(r + 4) + (glyph - first);
      }
      return kNotCovered;
    }
    default:
      return kNotCovered;
  }
}

unsigned classOf(Table cd, uint32_t glyph) {
  switch (cd.u16(0)) {
    case 1: {  // startGlyphID, glyphCount, classValueArray
      uint32_t start = cd.u16(2), count = cd.u16(4);
      return glyph >= start && glyph - start < count ? cd.u16(6 + 2 * static_cast<size_t>(glyph - start)) : 0;
    }
    case 2: {  // ClassRangeRecords
      unsigned lo = 0, hi = cd.u16(2);
      while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        size_t r = 4 + 6 * static_cast<size_t>(mid);
        uint16_t first = cd.u16(r), last = cd.u16(r + 2);
        if (glyph < first) hi = mid;
        else if (glyph > last) lo = mid + 1;
        else return cd.u16(r + 4);
      }
      return 0;
    }
    default:
      return 0;
  }
}

// --- GDEF -----------------------------------------------------------------------------------------------

namespace {
// GDEF::is_blocklisted (hb-ot-layout.cc): GDEF tables known to classify spacing glyphs as marks (Times New Roman
// Italic's U+0022, Tahoma's IPA letters, Courier New on macOS 15) are dropped, keyed by the lengths of GDEF,
// GSUB and GPOS. Only the entries that ship with macOS (and their Windows siblings) are kept.
bool gdefBlocklisted(size_t gdef, size_t gsub, size_t gpos) {
  static constexpr uint32_t kList[][3] = {
      {442, 2874, 42038},   {430, 2874, 40662},   {442, 2874, 39116},  {430, 2874, 39374},   // Times New Roman (Win)
      {490, 3046, 41638},   {478, 3046, 41902},                                            // Times New Roman (OS X)
      {898, 12554, 46470},  {910, 12566, 46502},  {928, 23298, 59332}, {940, 23310, 59344},  // Tahoma (Win)
      {964, 23836, 60072},  {976, 23832, 61456},  {994, 24474, 60336}, {1006, 24470, 61740},
      {1006, 24576, 61346}, {1018, 24572, 62828}, {1006, 24576, 61352}, {1018, 24572, 62834},
      {832, 7324, 47162},   {844, 7302, 45474},                                            // Tahoma (OS X)
      {180, 13054, 7254},   {192, 12638, 7254},   {192, 12690, 7254},                      // Himalaya
      {588, 5078, 14418},   {588, 5078, 14238},                                            // Courier New (macOS)
  };
  for (const auto& e : kList)
    if (e[0] == gdef && e[1] == gsub && e[2] == gpos) return true;
  return false;
}
}  // namespace

void Gdef::init(ByteSpan bytes, size_t gsubLength, size_t gposLength) {
  Table t(bytes);
  if (t.u16(0) != 1 || gdefBlocklisted(bytes.size(), gsubLength, gposLength)) return;
  unsigned minor = t.u16(2);
  glyphClasses_ = t.at16(4);
  markAttachClasses_ = t.at16(10);
  if (minor >= 2) markGlyphSets_ = t.at16(12);
  if (minor >= 3) {
    Table store = t.at32(14);
    if (!store.empty()) store_.init(ByteSpan(store.data, store.size));
  }
}

uint16_t Gdef::glyphProps(uint32_t glyph) const {
  switch (classOf(glyphClasses_, glyph)) {
    case 1: return kPropsBaseGlyph;
    case 2: return kPropsLigature;
    case 3: return static_cast<uint16_t>(kPropsMark | (classOf(markAttachClasses_, glyph) << 8));
    default: return 0;
  }
}

bool Gdef::markSetCovers(unsigned set, uint32_t glyph) const {
  // MarkGlyphSetsDef format 1: count, Offset32 coverage[count].
  if (markGlyphSets_.u16(0) != 1 || set >= markGlyphSets_.u16(2)) return false;
  return coverageIndex(markGlyphSets_.at32(4 + 4 * static_cast<size_t>(set)), glyph) != kNotCovered;
}

// --- GSUB/GPOS header, ScriptList, FeatureList, FeatureVariations ---------------------------------------

void LayoutTable::init(ByteSpan bytes) {
  Table t(bytes);
  if (t.u16(0) != 1 || t.u16(2) > 1 || !t.has(0, 10)) return;
  table_ = t;
  scriptList_ = t.at16(4);
  featureList_ = t.at16(6);
  lookupList_ = t.at16(8);
  if (t.u16(2) == 1) featureVariations_ = t.at32(10);
}

namespace {
// Binary search over (tag, Offset16) records sorted by tag, as HarfBuzz's bfind.
bool findTagged(Table list, size_t countAt, size_t recordsAt, size_t recordSize, uint32_t tag, unsigned& index) {
  unsigned lo = 0, hi = list.u16(countAt);
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    uint32_t t = list.u32(recordsAt + recordSize * mid);
    if (tag < t) hi = mid;
    else if (tag > t) lo = mid + 1;
    else {
      index = mid;
      return true;
    }
  }
  return false;
}
}  // namespace

bool LayoutTable::selectScript(const uint32_t* tags, unsigned count, unsigned& scriptIndex, uint32_t& chosen) const {
  for (unsigned i = 0; i < count; ++i)
    if (findTagged(scriptList_, 0, 2, 6, tags[i], scriptIndex)) {
      chosen = tags[i];
      return true;
    }
  // DFLT, then 'dflt' (a common typo), then 'latn' (old fonts put everything there).
  for (uint32_t t : {tagOf("DFLT"), tagOf("dflt"), tagOf("latn")})
    if (findTagged(scriptList_, 0, 2, 6, t, scriptIndex)) {
      chosen = t;
      return false;
    }
  scriptIndex = kNoIndex;
  chosen = 0;
  return false;
}

bool LayoutTable::selectLanguage(unsigned scriptIndex, const uint32_t* tags, unsigned count, unsigned& languageIndex) const {
  Table script = scriptIndex == kNoIndex ? Table() : scriptList_.at16(2 + 6 * static_cast<size_t>(scriptIndex) + 4);
  for (unsigned i = 0; i < count; ++i)
    if (findTagged(script, 2, 4, 6, tags[i], languageIndex)) return true;
  if (findTagged(script, 2, 4, 6, tagOf("dflt"), languageIndex)) return false;
  languageIndex = kNoIndex;
  return false;
}

Table LayoutTable::langSys(unsigned scriptIndex, unsigned languageIndex) const {
  if (scriptIndex == kNoIndex || scriptIndex >= scriptList_.u16(0)) return Table();
  Table script = scriptList_.at16(2 + 6 * static_cast<size_t>(scriptIndex) + 4);
  if (languageIndex == kNoIndex) return script.at16(0);  // default LangSys
  if (languageIndex >= script.u16(2)) return Table();
  return script.at16(4 + 6 * static_cast<size_t>(languageIndex) + 4);
}

bool LayoutTable::findFeature(unsigned scriptIndex, unsigned languageIndex, uint32_t tag, unsigned& featureIndex) const {
  Table l = langSys(scriptIndex, languageIndex);
  unsigned count = l.u16(4);
  for (unsigned i = 0; i < count; ++i) {
    unsigned f = l.u16(6 + 2 * static_cast<size_t>(i));
    if (f < featureCount() && featureTag(f) == tag) {
      featureIndex = f;
      return true;
    }
  }
  featureIndex = kNoIndex;
  return false;
}

bool LayoutTable::findFeatureAnywhere(uint32_t tag, unsigned& featureIndex) const {
  for (unsigned f = 0; f < featureCount(); ++f)
    if (featureTag(f) == tag) {
      featureIndex = f;
      return true;
    }
  featureIndex = kNoIndex;
  return false;
}

unsigned LayoutTable::requiredFeature(unsigned scriptIndex, unsigned languageIndex, uint32_t& tag) const {
  Table l = langSys(scriptIndex, languageIndex);
  unsigned f = l.u16(2);
  if (l.empty() || f >= featureCount()) {
    tag = 0;
    return kNoIndex;
  }
  tag = featureTag(f);
  return f;
}

// FeatureVariations (Common Table Formats §FeatureVariations Table): the first record whose ConditionSet holds.
unsigned LayoutTable::findVariationsIndex(const std::vector<int>& coords) const {
  Table fv = featureVariations_;
  if (fv.u16(0) != 1) return kNoIndex;
  uint32_t count = fv.u32(4);
  for (uint32_t i = 0; i < count && fv.has(8 + 8 * static_cast<size_t>(i), 8); ++i) {
    Table set = fv.at32(8 + 8 * static_cast<size_t>(i));
    bool match = true;
    unsigned conditions = set.u16(0);
    for (unsigned k = 0; match && k < conditions; ++k) {
      Table cond = set.at32(2 + 4 * static_cast<size_t>(k));
      if (cond.u16(0) != 1) {  // only ConditionFormat1 (axis range) is defined
        match = false;
        break;
      }
      unsigned axis = cond.u16(2);
      int coord = axis < coords.size() ? coords[axis] : 0;
      match = cond.i16(4) <= coord && coord <= cond.i16(6);
    }
    if (match) return i;  // a null or empty ConditionSet always matches
  }
  return kNoIndex;
}

Table LayoutTable::feature(unsigned index, unsigned variationsIndex) const {
  if (index >= featureCount()) return Table();
  if (variationsIndex != kNoIndex && featureVariations_.u16(0) == 1 && variationsIndex < featureVariations_.u32(4)) {
    Table subst = featureVariations_.at32(8 + 8 * static_cast<size_t>(variationsIndex) + 4);
    unsigned n = subst.u16(4);
    for (unsigned k = 0; k < n; ++k) {
      size_t r = 6 + 6 * static_cast<size_t>(k);
      if (subst.u16(r) == index) {
        Table alt = subst.at32(r + 2);
        if (!alt.empty()) return alt;
      }
    }
  }
  return featureList_.at16(2 + 6 * static_cast<size_t>(index) + 4);
}

std::vector<unsigned> LayoutTable::featureLookups(unsigned featureIndex, unsigned variationsIndex) const {
  std::vector<unsigned> out;
  Table f = feature(featureIndex, variationsIndex);
  unsigned n = f.u16(2);
  out.reserve(n);
  for (unsigned i = 0; i < n && f.has(4 + 2 * static_cast<size_t>(i), 2); ++i) out.push_back(f.u16(4 + 2 * static_cast<size_t>(i)));
  return out;
}

// --- Buffer (hb-buffer.cc) -----------------------------------------------------------------------------

void Buffer::enter() {
  // HB_BUFFER_MAX_LEN_FACTOR 64 / MIN 16384, HB_BUFFER_MAX_OPS_FACTOR 1024 / MIN 16384.
  maxLen = std::max<size_t>(info.size() * 64, 16384);
  maxOps = std::max<int64_t>(static_cast<int64_t>(info.size()) * 1024, 16384);
  serial = 0;
  successful = true;
}

uint8_t Buffer::allocateLigId() {
  // _hb_allocate_lig_id: three bits of the serial, never 0.
  uint8_t id = static_cast<uint8_t>(nextSerial() & 7);
  if (!id) id = static_cast<uint8_t>(nextSerial() & 7);
  return id;
}

void Buffer::clearOutput() {
  haveOutput = true;
  out.clear();
}

void Buffer::clearPositions() {
  haveOutput = false;
  pos.assign(info.size(), GlyphPos());
}

bool Buffer::makeRoom() {
  if (info.size() + out.size() >= maxLen) {
    successful = false;
    return false;
  }
  return true;
}

bool Buffer::sync() {
  bool ret = successful;
  if (successful) {
    while (idx < info.size()) out.push_back(info[idx++]);
    info.swap(out);
  }
  haveOutput = false;
  out.clear();
  idx = 0;
  return ret;
}

bool Buffer::nextGlyph() {
  if (haveOutput) {
    if (!makeRoom()) return false;
    out.push_back(info[idx]);
  }
  ++idx;
  return true;
}

bool Buffer::nextGlyphs(unsigned n) {
  for (unsigned i = 0; i < n && successful; ++i)
    if (!nextGlyph()) return false;
  return successful;
}

bool Buffer::copyGlyph() {
  if (!makeRoom()) return false;
  out.push_back(info[idx]);
  return true;
}

bool Buffer::replaceGlyph(uint32_t glyph) {
  if (!haveOutput) {
    info[idx++].codepoint = glyph;
    return true;
  }
  if (!makeRoom()) return false;
  out.push_back(info[idx]);
  out.back().codepoint = glyph;
  ++idx;
  return true;
}

bool Buffer::replaceGlyphs(unsigned numIn, unsigned numOut, const uint32_t* glyphs) {
  if (!makeRoom() || idx + numIn > info.size()) return false;
  GlyphInfo orig = idx < info.size() ? info[idx] : (out.empty() ? GlyphInfo() : out.back());
  unsigned cluster = orig.cluster;
  if (numIn > 1) {
    for (unsigned i = 1; i < numIn; ++i) cluster = std::min<unsigned>(cluster, info[idx + i].cluster);
  }
  for (unsigned i = 0; i < numOut; ++i) {
    GlyphInfo g = orig;
    g.codepoint = glyphs[i];
    if (numIn > 1) setCluster(g, cluster);
    out.push_back(g);
  }
  idx += numIn;
  return true;
}

GlyphInfo* Buffer::outputGlyph(uint32_t glyph) {
  if (!makeRoom()) return nullptr;
  if (idx == info.size() && out.empty()) {
    successful = false;
    return nullptr;
  }
  out.push_back(idx < info.size() ? info[idx] : out.back());
  out.back().codepoint = glyph;
  return &out.back();
}

bool Buffer::outputInfo(const GlyphInfo& g) {
  if (!makeRoom()) return false;
  out.push_back(g);
  return true;
}

void Buffer::deleteGlyph() {
  // hb_buffer_t::delete_glyph: keep the cluster alive by merging into a neighbour.
  uint32_t cluster = info[idx].cluster;
  bool survives = (idx + 1 < len() && cluster == info[idx + 1].cluster) || (!out.empty() && cluster == out.back().cluster);
  if (!survives) {
    if (!out.empty()) {
      if (cluster < out.back().cluster) {
        uint32_t mask = info[idx].mask, old = out.back().cluster;
        for (size_t i = out.size(); i && out[i - 1].cluster == old; --i) setCluster(out[i - 1], cluster, mask);
      }
    } else if (idx + 1 < len()) {
      mergeClusters(idx, idx + 2);
    }
  }
  skipGlyph();
}

bool Buffer::moveTo(unsigned i) {
  if (!haveOutput) {
    if (i > len()) return false;
    idx = i;
    return true;
  }
  if (!successful) return false;
  if (i > out.size() + (len() - idx)) return false;
  if (out.size() < i) {
    unsigned count = i - static_cast<unsigned>(out.size());
    if (out.size() + count > maxLen) {
      successful = false;
      return false;
    }
    out.insert(out.end(), info.begin() + idx, info.begin() + idx + count);
    idx += count;
  } else if (out.size() > i) {
    // Rewind: move the tail of the output back in front of the cursor.
    unsigned count = static_cast<unsigned>(out.size()) - i;
    if (idx < count) {
      info.insert(info.begin() + idx, count - idx, GlyphInfo());
      idx = count;
    }
    idx -= count;
    std::copy(out.end() - count, out.end(), info.begin() + idx);
    out.resize(i);
  }
  return true;
}

void Buffer::mergeClusters(unsigned start, unsigned end) {
  if (end - start < 2 || end > len()) return;
  uint32_t cluster = info[start].cluster;
  for (unsigned i = start + 1; i < end; ++i) cluster = std::min(cluster, info[i].cluster);
  // Extend end.
  if (cluster != info[end - 1].cluster)
    while (end < len() && info[end - 1].cluster == info[end].cluster) ++end;
  // Extend start.
  if (cluster != info[start].cluster)
    while (idx < start && info[start - 1].cluster == info[start].cluster) --start;
  // If we hit the start of the buffer, continue in the output.
  if (idx == start && info[start].cluster != cluster && haveOutput)
    for (size_t i = out.size(); i && out[i - 1].cluster == info[start].cluster; --i) setCluster(out[i - 1], cluster);
  for (unsigned i = start; i < end; ++i) setCluster(info[i], cluster);
}

void Buffer::mergeOutClusters(unsigned start, unsigned end) {
  if (end - start < 2 || end > out.size()) return;
  uint32_t cluster = out[start].cluster;
  for (unsigned i = start + 1; i < end; ++i) cluster = std::min(cluster, out[i].cluster);
  while (start && out[start - 1].cluster == out[start].cluster) --start;
  while (end < out.size() && out[end - 1].cluster == out[end].cluster) ++end;
  // If we hit the end of the output, continue in the input.
  if (end == out.size())
    for (unsigned i = idx; i < len() && info[i].cluster == out[end - 1].cluster; ++i) setCluster(info[i], cluster);
  for (unsigned i = start; i < end; ++i) setCluster(out[i], cluster);
}

void Buffer::infosSetGlyphFlags(std::vector<GlyphInfo>& infos, unsigned start, unsigned end, unsigned cluster, uint32_t mask) {
  if (start >= end || end > infos.size()) return;
  unsigned first = infos[start].cluster, last = infos[end - 1].cluster;
  if (cluster != first && cluster != last) {
    for (unsigned i = start; i < end; ++i)
      if (infos[i].cluster != cluster) {
        hasGlyphFlags = true;
        infos[i].mask |= mask;
      }
    return;
  }
  // Monotone clusters.
  if (cluster == first) {
    for (unsigned i = end; start < i && infos[i - 1].cluster != first; --i) {
      hasGlyphFlags = true;
      infos[i - 1].mask |= mask;
    }
  } else {
    for (unsigned i = start; i < end && infos[i].cluster != last; ++i) {
      hasGlyphFlags = true;
      infos[i].mask |= mask;
    }
  }
}

void Buffer::setGlyphFlags(uint32_t mask, unsigned start, unsigned end, bool interior, bool fromOutBuffer) {
  end = std::min(end, len());
  if (interior && !fromOutBuffer && (end < start || end - start < 2)) return;
  hasGlyphFlags = true;
  if (!fromOutBuffer || !haveOutput) {
    if (start > end) return;
    if (!interior) {
      for (unsigned i = start; i < end; ++i) info[i].mask |= mask;
    } else {
      unsigned cluster = ~0u;
      for (unsigned i = start; i < end; ++i) cluster = std::min<unsigned>(cluster, info[i].cluster);
      infosSetGlyphFlags(info, start, end, cluster, mask);
    }
    return;
  }
  start = std::min<unsigned>(start, static_cast<unsigned>(out.size()));
  unsigned from = std::min(idx, end);
  if (!interior) {
    for (unsigned i = start; i < out.size(); ++i) out[i].mask |= mask;
    for (unsigned i = from; i < end; ++i) info[i].mask |= mask;
  } else {
    unsigned cluster = ~0u;
    for (unsigned i = from; i < end; ++i) cluster = std::min<unsigned>(cluster, info[i].cluster);
    for (unsigned i = start; i < out.size(); ++i) cluster = std::min<unsigned>(cluster, out[i].cluster);
    infosSetGlyphFlags(out, start, static_cast<unsigned>(out.size()), cluster, mask);
    infosSetGlyphFlags(info, from, end, cluster, mask);
  }
}

void Buffer::unsafeToBreakAll() {
  for (GlyphInfo& g : info) g.mask |= kUnsafeToBreak | kUnsafeToConcat;
  hasGlyphFlags = true;
}

void Buffer::setMasks(uint32_t value, uint32_t mask, unsigned clusterStart, unsigned clusterEnd) {
  if (!mask) return;
  uint32_t notMask = ~mask;
  value &= mask;
  for (GlyphInfo& g : info)
    if (clusterStart <= g.cluster && g.cluster < clusterEnd) g.mask = (g.mask & notMask) | value;
}

void Buffer::reverseRange(unsigned start, unsigned end) {
  end = std::min(end, len());
  if (end <= start) return;
  std::reverse(info.begin() + start, info.begin() + end);
  if (pos.size() >= end) std::reverse(pos.begin() + start, pos.begin() + end);
}

void Buffer::reverseGraphemes() {
  unsigned start = 0, n = len();
  for (unsigned i = 1; i <= n; ++i)
    if (i == n || !isContinuation(info[i])) {
      reverseRange(start, i);
      start = i;
    }
  reverse();
}

// --- Feature map (hb-ot-map.cc) -------------------------------------------------------------------------

const Map::FeatureMap* Map::find(uint32_t tag) const {
  auto it = std::lower_bound(features.begin(), features.end(), tag, [](const FeatureMap& f, uint32_t t) { return f.tag < t; });
  return it != features.end() && it->tag == tag ? &*it : nullptr;
}

uint32_t Map::mask(uint32_t tag, unsigned* shift) const {
  const FeatureMap* f = find(tag);
  if (shift) *shift = f ? f->shift : 0;
  return f ? f->mask : 0;
}

uint32_t Map::oneMask(uint32_t tag) const {
  const FeatureMap* f = find(tag);
  return f ? f->oneMask : 0;
}

bool Map::needsFallback(uint32_t tag) const {
  const FeatureMap* f = find(tag);
  return f && f->needsFallback;
}

MapBuilder::MapBuilder(const Face& f, const uint32_t* scriptTagList, unsigned scriptCount, const uint32_t* languageTagList,
                       unsigned languageCount)
    : face(f) {
  const LayoutTable* tables[2] = {&f.gsub, &f.gpos};
  for (unsigned t = 0; t < 2; ++t) {
    foundScript[t] = tables[t]->selectScript(scriptTagList, scriptCount, scriptIndex[t], chosenScript[t]);
    tables[t]->selectLanguage(scriptIndex[t], languageTagList, languageCount, languageIndex[t]);
  }
}

void MapBuilder::addFeature(uint32_t tag, unsigned flags, unsigned value) {
  if (!tag) return;
  FeatureInfo info;
  info.tag = tag;
  info.seq = static_cast<unsigned>(infos_.size()) + 1;
  info.maxValue = value;
  info.flags = flags;
  info.defaultValue = (flags & kFeatureGlobal) ? value : 0;
  info.stage[0] = currentStage_[0];
  info.stage[1] = currentStage_[1];
  infos_.push_back(info);
}

bool MapBuilder::hasFeature(uint32_t tag) const {
  const LayoutTable* tables[2] = {&face.gsub, &face.gpos};
  for (unsigned t = 0; t < 2; ++t) {
    unsigned index;
    if (tables[t]->findFeature(scriptIndex[t], languageIndex[t], tag, index)) return true;
  }
  return false;
}

void MapBuilder::addPause(unsigned table, PauseFunc f) {
  StageInfo s;
  s.index = currentStage_[table];
  s.pause = f;
  stages_[table].push_back(s);
  currentStage_[table]++;
}

void MapBuilder::addLookups(Map& m, unsigned table, unsigned featureIndex, unsigned variationsIndex, uint32_t mask,
                            bool autoZwnj, bool autoZwj, bool random, bool perSyllable, uint32_t tag) {
  const LayoutTable& t = table ? face.gpos : face.gsub;
  unsigned lookupCount = t.lookupCount();
  for (unsigned index : t.featureLookups(featureIndex, variationsIndex)) {
    if (index >= lookupCount) continue;
    Map::LookupMap l;
    l.index = index;
    l.mask = mask;
    l.featureTag = tag;
    l.autoZwnj = autoZwnj;
    l.autoZwj = autoZwj;
    l.random = random;
    l.perSyllable = perSyllable;
    m.lookups[table].push_back(l);
  }
}

static unsigned bitStorage(unsigned v) { return v ? 32 - static_cast<unsigned>(__builtin_clz(v)) : 0; }

void MapBuilder::compile(Map& m, const unsigned variationsIndex[2]) {
  // HB_GLYPH_FLAG_DEFINED takes the low bits; the global bit is the top bit.
  constexpr unsigned kGlobalBitShift = 31;
  constexpr uint32_t kGlobalBitMask = 1u << kGlobalBitShift;
  m.globalMask = kGlobalBitMask;
  for (unsigned t = 0; t < 2; ++t) {
    m.chosenScript[t] = chosenScript[t];
    m.foundScript[t] = foundScript[t];
  }
  const LayoutTable* tables[2] = {&face.gsub, &face.gpos};
  unsigned requiredIndex[2], requiredStage[2] = {0, 0};
  uint32_t requiredTag[2];
  for (unsigned t = 0; t < 2; ++t) requiredIndex[t] = tables[t]->requiredFeature(scriptIndex[t], languageIndex[t], requiredTag[t]);

  // Sort features (stable by insertion order) and merge duplicates: a later global setting wins.
  std::stable_sort(infos_.begin(), infos_.end(), [](const FeatureInfo& a, const FeatureInfo& b) {
    return a.tag != b.tag ? a.tag < b.tag : a.seq < b.seq;
  });
  if (!infos_.empty()) {
    size_t j = 0;
    for (size_t i = 1; i < infos_.size(); ++i) {
      FeatureInfo& a = infos_[j];
      const FeatureInfo& b = infos_[i];
      if (b.tag != a.tag) {
        infos_[++j] = b;
        continue;
      }
      if (b.flags & kFeatureGlobal) {
        a.flags |= kFeatureGlobal;
        a.maxValue = b.maxValue;
        a.defaultValue = b.defaultValue;
      } else {
        if (a.flags & kFeatureGlobal) a.flags ^= kFeatureGlobal;
        a.maxValue = std::max(a.maxValue, b.maxValue);
      }
      a.flags |= b.flags & kFeatureHasFallback;
      a.stage[0] = std::min(a.stage[0], b.stage[0]);
      a.stage[1] = std::min(a.stage[1], b.stage[1]);
    }
    infos_.resize(j + 1);
  }

  // Allocate mask bits.
  unsigned nextBit = 4;  // popcount(HB_GLYPH_FLAG_DEFINED) + 1
  for (const FeatureInfo& info : infos_) {
    bool usesGlobalBit = (info.flags & kFeatureGlobal) && info.maxValue == 1;
    unsigned bitsNeeded = usesGlobalBit ? 0 : std::min(kMapMaxBits, bitStorage(info.maxValue));
    if (!info.maxValue || nextBit + bitsNeeded >= kGlobalBitShift) continue;  // disabled, or out of bits
    bool found = false;
    unsigned featureIndex[2] = {kNoIndex, kNoIndex};
    for (unsigned t = 0; t < 2; ++t) {
      if (requiredTag[t] == info.tag) requiredStage[t] = info.stage[t];
      found |= tables[t]->findFeature(scriptIndex[t], languageIndex[t], info.tag, featureIndex[t]);
    }
    if (!found && (info.flags & kFeatureGlobalSearch))
      for (unsigned t = 0; t < 2; ++t) found |= tables[t]->findFeatureAnywhere(info.tag, featureIndex[t]);
    if (!found && !(info.flags & kFeatureHasFallback)) continue;
    Map::FeatureMap f;
    f.tag = info.tag;
    f.index[0] = featureIndex[0];
    f.index[1] = featureIndex[1];
    f.stage[0] = info.stage[0];
    f.stage[1] = info.stage[1];
    f.autoZwnj = !(info.flags & kFeatureManualZwnj);
    f.autoZwj = !(info.flags & kFeatureManualZwj);
    f.random = info.flags & kFeatureRandom;
    f.perSyllable = info.flags & kFeaturePerSyllable;
    if (usesGlobalBit) {
      f.shift = kGlobalBitShift;
      f.mask = kGlobalBitMask;
    } else {
      f.shift = nextBit;
      f.mask = static_cast<uint32_t>((1ull << (nextBit + bitsNeeded)) - (1ull << nextBit));
      nextBit += bitsNeeded;
      m.globalMask |= (info.defaultValue << f.shift) & f.mask;
    }
    f.oneMask = (1u << f.shift) & f.mask;
    f.needsFallback = !found;
    m.features.push_back(f);
  }
  infos_.clear();

  addGsubPause(nullptr);
  addGposPause(nullptr);

  // Collect lookup indices per stage; within a stage, lookups are sorted by index and duplicates merged.
  for (unsigned t = 0; t < 2; ++t) {
    std::vector<Map::LookupMap>& lookups = m.lookups[t];
    size_t stageIndex = 0, last = 0;
    for (unsigned stage = 0; stage < currentStage_[t]; ++stage) {
      if (requiredIndex[t] != kNoIndex && requiredStage[t] == stage)
        addLookups(m, t, requiredIndex[t], variationsIndex[t], kGlobalBitMask, true, true, false, false, requiredTag[t]);
      for (const Map::FeatureMap& f : m.features)
        if (f.stage[t] == stage && f.index[t] != kNoIndex)
          addLookups(m, t, f.index[t], variationsIndex[t], f.mask, f.autoZwnj, f.autoZwj, f.random, f.perSyllable, f.tag);
      if (last + 1 < lookups.size()) {
        std::stable_sort(lookups.begin() + static_cast<long>(last), lookups.end(),
                         [](const Map::LookupMap& a, const Map::LookupMap& b) { return a.index < b.index; });
        size_t j = last;
        for (size_t i = j + 1; i < lookups.size(); ++i) {
          if (lookups[i].index != lookups[j].index) {
            lookups[++j] = lookups[i];
          } else {
            lookups[j].mask |= lookups[i].mask;
            lookups[j].autoZwnj &= lookups[i].autoZwnj;
            lookups[j].autoZwj &= lookups[i].autoZwj;
          }
        }
        lookups.resize(j + 1);
      }
      last = lookups.size();
      if (stageIndex < stages_[t].size() && stages_[t][stageIndex].index == stage) {
        Map::StageMap s;
        s.lastLookup = static_cast<unsigned>(last);
        s.pause = stages_[t][stageIndex].pause;
        m.stages[t].push_back(s);
        ++stageIndex;
      }
    }
  }
}

// --- Face and font scale --------------------------------------------------------------------------------

Face::Face(RefPtr<FontData> d) : data_(std::move(d)) {
  const FontData& f = *data_;
  numGlyphs = static_cast<unsigned>(std::max(f.glyphCount(), 0));
  upem = std::max(f.unitsPerEm(), 1);
  gsub.init(f.gsub());
  gpos.init(f.gpos());
  gdef.init(f.gdef(), f.gsub().size(), f.gpos().size());
  normalized = f.normalizedCoordinates();
  for (float c : normalized) coords.push_back(static_cast<int>(std::lround(c * 16384.f)));
  auto version = [](ByteSpan t) { return Table(t).u16(0); };
  hasMorx = version(f.morx()) >= 2;
  hasKerx = version(f.kerx()) >= 2;
  hasKern = Table(f.kern()).u32(0) != 0;
  hasTrak = Table(f.table(tagOf("trak"))).u32(0) != 0 && Table(f.table(tagOf("STAT"))).u32(0) != 0;
}

void FontScale::init(const Face& f, const Font& fnt) {
  face = &f;
  font = &fnt;
  // Blink: hb_font_set_scale(font, SkiaScalarToHarfBuzzPosition(size)): the em size in 16.16 pixels.
  size = fnt.scale() * static_cast<float>(f.upem);
  double s = static_cast<double>(size) * 65536.0;
  xScale = yScale = static_cast<int64_t>(std::clamp(s, 0.0, 2147483647.0));
  xMult = (xScale << 16) / f.upem;
  yMult = (yScale << 16) / f.upem;
}

int64_t FontScale::emScalefX(float v) const { return std::llround(static_cast<double>(v) * static_cast<double>(xScale) / face->upem); }
int64_t FontScale::emScalefY(float v) const { return std::llround(static_cast<double>(v) * static_cast<double>(yScale) / face->upem); }

bool FontScale::nominalGlyph(uint32_t cp, uint32_t& glyph) const {
  glyph = face->data().glyphForCodePoint(cp);
  return glyph != kMissingGlyph;
}

bool FontScale::variationGlyph(uint32_t cp, uint32_t selector, uint32_t& glyph) const {
  // hb-ot cmap get_variation_glyph: format 14 decides; "default" falls back to the nominal glyph.
  GlyphId g = 0;
  switch (face->data().variationSequence(cp, selector, g)) {
    case FontData::VariationSequence::NotListed: return false;
    case FontData::VariationSequence::VariantGlyph: glyph = g; return true;
    case FontData::VariationSequence::DefaultGlyph: break;
  }
  return nominalGlyph(cp, glyph);
}

int64_t FontScale::hAdvance(uint32_t glyph) const {
  if (glyph >= face->numGlyphs) return 0;
  return emScaleX(face->data().advance(static_cast<GlyphId>(glyph)));
}

int64_t FontScale::vAdvance(uint32_t glyph) const {
  const FontData& d = face->data();
  if (d.metrics().hasVerticalMetrics) return glyph < face->numGlyphs ? emScaleY(d.verticalAdvance(static_cast<GlyphId>(glyph))) : 0;
  // Blink (HarfBuzzFontData::height_fallback_): the rounded ascent + descent of the font's metrics.
  float px = font->metrics().ascent + font->metrics().descent;
  return size > 0 ? static_cast<int64_t>(std::llround(static_cast<double>(px) * static_cast<double>(yScale) / size)) : 0;
}

bool FontScale::extents(uint32_t glyph, Extents& e) const {
  if (glyph >= face->numGlyphs) return false;
  gfx::Rect r = face->data().glyphBounds(static_cast<GlyphId>(glyph));  // font units, y up
  e.xBearing = emScalefX(r.x);
  e.yBearing = emScalefY(r.y + r.height);
  e.width = emScalefX(r.x + r.width) - e.xBearing;
  e.height = emScalefY(r.y) - e.yBearing;
  return true;
}

// --- Default shaper hooks ---------------------------------------------------------------------------------

bool ShaperHooks::decompose(uint32_t ab, uint32_t& a, uint32_t& b) const {
  // One canonical decomposition step ab -> a b (hb_ucd decompose): `b` is the last character of the full
  // decomposition and `a` the composition of the rest (Hangul LV/LVT included).
  std::u16string full;
  unicode::decompose(ab, false, full);
  uint32_t cps[32];
  size_t n = 0;
  for (size_t i = 0; i < full.size() && n < 32;) cps[n++] = decodeUtf16(full, i);
  if (n == 0 || (n == 1 && cps[0] == ab)) return false;
  if (n == 1) {
    a = cps[0];
    b = 0;
    return true;
  }
  b = cps[n - 1];
  a = cps[0];
  for (size_t i = 1; i + 1 < n; ++i) {
    uint32_t c = unicode::composePair(a, cps[i]);
    if (!c) return false;
    a = c;
  }
  return true;
}

bool ShaperHooks::compose(uint32_t a, uint32_t b, uint32_t& ab) const {
  ab = unicode::composePair(a, b);
  return ab != 0;
}

const ShaperHooks& defaultShaperHooks() {
  static const ShaperHooks hooks;
  return hooks;
}

// --- Script and language tags (hb-ot-tag.cc) ------------------------------------------------------------

namespace {
// ISO 15924 codes in unicode::Script order (the order of Scripts.txt that tools/gen/gen_unicode.py assigns).
constexpr char kIsoCodes[] =
    "ZzzzZyyyLatnGrekCyrlArmnHebrArabSyrcThaaDevaBengGuruGujrOryaTamlTeluKndaMlymSinhThaiLaooTibtMymrGeorHangEthi"
    "CherCansOgamRunrKhmrMongHiraKanaBopoHaniYiiiItalGothDsrtZinhTglgHanoBuhdTagbLimbTaleLinbUgarShawOsmaCprtBrai"
    "BugiCoptTaluGlagTfngSyloXpeoKharBaliXsuxPhnxPhagNkooSundLepcOlckVaiiSaurKaliRjngLyciCariLydiChamLanaTavtAvst"
    "EgypSamrLisuBamuJavaMteiArmiSarbPrtiPhliOrkhKthiBatkBrahMandCakmMercMeroPlrdShrdSoraTakrAghbBassDuplElbaGran"
    "HmngKhojLinaMahjManiMendModiMrooNarbNbatPalmPaucPermPhlpSiddSindTirhWaraAhomHluwHatrMultHungSgnwAdlmBhksMarc"
    "NewaOsgeTangGonmNshuSoyoZanbDogrGongMakaMedfRohgSogdSogoElymNandHmnpWchoChrsDiakKitsYeziCpmnOugrTnsaTotoVith"
    "KawiNagmGaraGukhKraiOnaoSunuTodrTutgSidtTayoTolsBerfJurcPcunSeal";
static_assert(sizeof(kIsoCodes) - 1 == 4 * static_cast<size_t>(unicode::Script::kCount), "script table out of date");
}  // namespace

uint32_t isoScriptTag(unicode::Script s) {
  size_t i = static_cast<size_t>(s);
  if (i >= static_cast<size_t>(unicode::Script::kCount)) i = 0;
  const char* c = kIsoCodes + 4 * i;
  return makeTag(c[0], c[1], c[2], c[3]);
}

std::vector<uint32_t> scriptTags(unicode::Script s) {
  using unicode::Script;
  std::vector<uint32_t> tags;
  // hb_ot_new_tag_from_script: the Indic v2/v3 tags and 'mym2'.
  uint32_t newTag = 0;
  switch (s) {
    case Script::Bengali: newTag = tagOf("bng2"); break;
    case Script::Devanagari: newTag = tagOf("dev2"); break;
    case Script::Gujarati: newTag = tagOf("gjr2"); break;
    case Script::Gurmukhi: newTag = tagOf("gur2"); break;
    case Script::Kannada: newTag = tagOf("knd2"); break;
    case Script::Malayalam: newTag = tagOf("mlm2"); break;
    case Script::Oriya: newTag = tagOf("ory2"); break;
    case Script::Tamil: newTag = tagOf("tml2"); break;
    case Script::Telugu: newTag = tagOf("tel2"); break;
    case Script::Myanmar: newTag = tagOf("mym2"); break;
    default: break;
  }
  if (newTag) {
    if (newTag != tagOf("mym2")) tags.push_back(newTag | '3');
    tags.push_back(newTag);
  }
  // hb_ot_old_tag_from_script: the ISO code with a lowercase first letter, with a few exceptions.
  uint32_t old;
  switch (s) {
    case Script::Hiragana: old = tagOf("kana"); break;
    case Script::Lao: old = tagOf("lao "); break;
    case Script::Yi: old = tagOf("yi  "); break;
    case Script::Nko: old = tagOf("nko "); break;
    case Script::Vai: old = tagOf("vai "); break;
    default: old = isoScriptTag(s) | 0x20000000u; break;
  }
  tags.push_back(old);
  return tags;
}

namespace {
// ISO 639 primary language subtag -> OpenType language system tags (a subset of hb-ot-tag-table.hh covering the
// languages with OpenType language systems in common fonts). Entries are "xx:TAG1,TAG2;".
constexpr const char* kLanguages =
    "aa:AFR;ab:ABK;af:AFK;ak:AKA,TWI;am:AMH;an:ARG;ar:ARA;as:ASM;av:AVR;ay:AYM;az:AZE;ba:BSH;be:BEL;bg:BGR;bi:BIS;"
    "bm:BMB;bn:BEN;bo:TIB;br:BRE;bs:BOS;ca:CAT;ce:CHE;ch:CHA;co:COS;cr:CRE;cs:CSY;cu:CSL;cv:CHU;cy:WEL;da:DAN;"
    "de:DEU;dv:DIV,DHV;dz:DZN;ee:EWE;el:ELL;en:ENG;eo:NTO;es:ESP;et:ETI;eu:EUQ;fa:FAR;ff:FUL;fi:FIN;fj:FJI;fo:FOS;"
    "fr:FRA;fy:FRI;ga:IRI;gd:GAE;gl:GAL;gn:GUA;gu:GUJ;gv:MNX;ha:HAU;he:IWR;hi:HIN;ho:HMO;hr:HRV;ht:HAI;hu:HUN;"
    "hy:HYE0,HYE;hz:HER;ia:INA;id:IND;ie:ILE;ig:IBO;ii:YIM;ik:IPK;io:IDO;is:ISL;it:ITA;iu:INU;ja:JAN;jv:JAV;ka:KAT;"
    "kg:KON0;ki:KIK;kj:KUA;kk:KAZ;kl:GRN;km:KHM;kn:KAN;ko:KOR;kr:KNR;ks:KSH;ku:KUR;kv:KOM;kw:COR;ky:KIR;la:LAT;"
    "lb:LTZ;lg:LUG;li:LIM;ln:LIN;lo:LAO;lt:LTH;lu:LUB;lv:LVI;mg:MLG;mh:MAH;mi:MRI;mk:MKD;ml:MAL,MLR;mn:MNG;mo:MOL;"
    "mr:MAR;ms:MLY;mt:MTS;my:BRM;na:NAU;nb:NOR;nd:NDB;ne:NEP;ng:NDG;nl:NLD;nn:NYN;no:NOR;nr:NDB;nv:NAV;ny:CHI;"
    "oc:OCI;oj:OJB;om:ORO;or:ORI;os:OSS;pa:PAN;pi:PAL;pl:PLK;ps:PAS;pt:PTG;qu:QUZ;rm:RMS;rn:RUN;ro:ROM;ru:RUS;"
    "rw:RUA;sa:SAN;sc:SRD;sd:SND;se:NSM;sg:SGO;sh:SRB,HRV,BOS;si:SNH;sk:SKY;sl:SLV;sm:SMO;sn:SNA0;so:SML;sq:SQI;"
    "sr:SRB;ss:SWZ;st:SOT;su:SUN;sv:SVE;sw:SWK;ta:TAM;te:TEL;tg:TAJ;th:THA;ti:TGY;tk:TKM;tl:TGL;tn:TNA;to:TGN;"
    "tr:TRK;ts:TSG;tt:TAT;tw:TWI;ty:THT;ug:UYG;uk:UKR;ur:URD;uz:UZB;ve:VEN;vi:VIT;vo:VOL;wa:WLN;wo:WLF;xh:XHS;"
    "yi:JII;yo:YBA;za:ZHA;zh:ZHS;zu:ZUL;";

uint32_t tagFrom(const char* s, size_t n) {
  char t[4] = {' ', ' ', ' ', ' '};
  for (size_t i = 0; i < n && i < 4; ++i) t[i] = s[i];
  return makeTag(t[0], t[1], t[2], t[3]);
}
}  // namespace

std::vector<uint32_t> languageTags(StringView bcp47) {
  std::vector<uint32_t> out;
  std::string lang;
  for (char16_t c : bcp47) lang.push_back(c < 0x80 ? static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c) : '?');
  for (char& c : lang)
    if (c == '_') c = '-';
  if (lang.empty()) return out;
  size_t dash = lang.find('-');
  std::string primary = lang.substr(0, dash);
  std::string rest = dash == std::string::npos ? std::string() : lang.substr(dash);
  // Chinese: script and region subtags select the traditional / Hong Kong tags (hb_ot_tags_from_complex_language).
  if (primary == "zh") {
    auto has = [&](const char* sub) { return (rest + "-").find(std::string("-") + sub + "-") != std::string::npos; };
    if (has("hk")) return {tagOf("ZHH "), tagOf("ZHTM")};
    if (has("mo")) return {tagOf("ZHTM"), tagOf("ZHH ")};
    if (has("hant") || has("tw")) return {tagOf("ZHT ")};
    return {tagOf("ZHS ")};
  }
  if (primary.size() == 2) {
    std::string key = primary + ":";
    const char* at = std::strstr(kLanguages, key.c_str());
    while (at && at != kLanguages && at[-1] != ';') at = std::strstr(at + 1, key.c_str());
    if (!at) return out;
    const char* p = at + 3;
    while (*p && *p != ';') {
      const char* end = p;
      while (*end && *end != ',' && *end != ';') ++end;
      out.push_back(tagFrom(p, static_cast<size_t>(end - p)));
      p = *end == ',' ? end + 1 : end;
    }
    return out;
  }
  if (primary.size() == 3) {
    bool alpha = std::all_of(primary.begin(), primary.end(), [](char c) { return c >= 'a' && c <= 'z'; });
    if (alpha) out.push_back(tagFrom(primary.c_str(), 3) & ~0x20202000u);  // uppercased, space-padded
  }
  return out;
}

}  // namespace web::fonts::ot

// Owner: shaping-complex. The Thai/Lao, Hangul and Hebrew shapers: HarfBuzz hb-ot-shaper-thai.cc,
// hb-ot-shaper-hangul.cc and hb-ot-shaper-hebrew.cc.
#include <algorithm>

#include "fonts/shaping/complex/complex_internal.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

// --- Thai and Lao ----------------------------------------------------------------------------------------
// Microsoft "Developing OpenType Fonts for Thai, Lao and Tai Viet scripts": SARA AM (U+0E33 / U+0EB3)
// decomposes into NIKHAHIT + SARA AA, the nikhahit moving before preceding above-base marks; fonts without a
// `thai` GSUB script get the Windows/Mac PUA glyph variants that shift marks down or left (WTT 2.0 style).

enum ConsonantType : uint8_t { kNC, kAC, kRC, kDC, kNotConsonant };
enum MarkType : uint8_t { kAV, kBV, kT, kNotMark };
enum PuaAction : uint8_t { kNop, kSD, kSL, kSDL, kRD };

ConsonantType consonantType(uint32_t u) {
  if (u == 0x0E1B || u == 0x0E1D || u == 0x0E1F) return kAC;
  if (u == 0x0E0D || u == 0x0E10) return kRC;
  if (u == 0x0E0E || u == 0x0E0F) return kDC;
  return u >= 0x0E01 && u <= 0x0E2E ? kNC : kNotConsonant;
}

MarkType markType(uint32_t u) {
  if (u == 0x0E31 || (u >= 0x0E34 && u <= 0x0E37) || u == 0x0E47 || (u >= 0x0E4D && u <= 0x0E4E)) return kAV;
  if (u >= 0x0E38 && u <= 0x0E3A) return kBV;
  if (u >= 0x0E48 && u <= 0x0E4C) return kT;
  return kNotMark;
}

// thai_pua_shape: {character, Windows PUA, Mac PUA} per action.
uint32_t puaShape(uint32_t u, PuaAction action, const FontScale& font) {
  struct Mapping {
    uint16_t u, win, mac;
  };
  static constexpr Mapping kSDMap[] = {{0x0E48, 0xF70A, 0xF88B}, {0x0E49, 0xF70B, 0xF88E}, {0x0E4A, 0xF70C, 0xF891},
                                       {0x0E4B, 0xF70D, 0xF894}, {0x0E4C, 0xF70E, 0xF897}, {0x0E38, 0xF718, 0xF89B},
                                       {0x0E39, 0xF719, 0xF89C}, {0x0E3A, 0xF71A, 0xF89D}, {0, 0, 0}};
  static constexpr Mapping kSDLMap[] = {{0x0E48, 0xF705, 0xF88C}, {0x0E49, 0xF706, 0xF88F}, {0x0E4A, 0xF707, 0xF892},
                                        {0x0E4B, 0xF708, 0xF895}, {0x0E4C, 0xF709, 0xF898}, {0, 0, 0}};
  static constexpr Mapping kSLMap[] = {{0x0E48, 0xF713, 0xF88A}, {0x0E49, 0xF714, 0xF88D}, {0x0E4A, 0xF715, 0xF890},
                                       {0x0E4B, 0xF716, 0xF893}, {0x0E4C, 0xF717, 0xF896}, {0x0E31, 0xF710, 0xF884},
                                       {0x0E34, 0xF701, 0xF885}, {0x0E35, 0xF702, 0xF886}, {0x0E36, 0xF703, 0xF887},
                                       {0x0E37, 0xF704, 0xF888}, {0x0E47, 0xF712, 0xF889}, {0x0E4D, 0xF711, 0xF899},
                                       {0, 0, 0}};
  static constexpr Mapping kRDMap[] = {{0x0E0D, 0xF70F, 0xF89A}, {0x0E10, 0xF700, 0xF89E}, {0, 0, 0}};
  const Mapping* m = action == kSD ? kSDMap : action == kSDL ? kSDLMap : action == kSL ? kSLMap : action == kRD ? kRDMap : nullptr;
  for (; m && m->u; ++m)
    if (m->u == u) {
      if (font.hasGlyph(m->win)) return m->win;
      if (font.hasGlyph(m->mac)) return m->mac;
      break;
    }
  return u;
}

// The above- and below-base state machines of do_thai_pua_shaping: {action, next state}.
struct Edge {
  PuaAction action;
  uint8_t next;
};
constexpr uint8_t kAboveStart[] = {0, 1, 0, 0, 3};  // T0..T3 per consonant type
constexpr Edge kAbove[4][3] = {{{kNop, 3}, {kNop, 0}, {kSD, 3}},
                               {{kSL, 2}, {kNop, 1}, {kSDL, 2}},
                               {{kNop, 3}, {kNop, 2}, {kSL, 3}},
                               {{kNop, 3}, {kNop, 3}, {kNop, 3}}};
constexpr uint8_t kBelowStart[] = {0, 0, 1, 2, 2};  // B0..B2
constexpr Edge kBelow[3][3] = {{{kNop, 0}, {kNop, 2}, {kNop, 0}},
                               {{kNop, 1}, {kRD, 2}, {kNop, 1}},
                               {{kNop, 2}, {kSD, 2}, {kNop, 2}}};

void thaiPuaShaping(Buffer& b, const FontScale& font) {
  uint8_t above = kAboveStart[kNotConsonant], below = kBelowStart[kNotConsonant];
  unsigned base = 0;
  for (unsigned i = 0; i < b.len(); ++i) {
    MarkType mt = markType(b.info[i].codepoint);
    if (mt == kNotMark) {
      ConsonantType ct = consonantType(b.info[i].codepoint);
      above = kAboveStart[ct];
      below = kBelowStart[ct];
      base = i;
      continue;
    }
    const Edge& ae = kAbove[above][mt];
    const Edge& be = kBelow[below][mt];
    above = ae.next;
    below = be.next;
    PuaAction action = ae.action != kNop ? ae.action : be.action;
    b.unsafeToBreak(base, i);
    if (action == kRD) b.info[base].codepoint = puaShape(b.info[base].codepoint, action, font);
    else b.info[i].codepoint = puaShape(b.info[i].codepoint, action, font);
  }
}

bool isSaraAm(uint32_t u) { return (u & ~0x80u) == 0x0E33; }
bool isAboveBaseMark(uint32_t u) {
  u &= ~0x80u;
  return (u >= 0x0E34 && u <= 0x0E37) || (u >= 0x0E47 && u <= 0x0E4E) || u == 0x0E31 || u == 0x0E3B;
}

class ThaiShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "thai"; }
  std::vector<uint32_t> features() const override { return {}; }
  void preprocessText(const Plan& plan, Buffer& b, const FontScale& font) const override {
    b.clearOutput();
    unsigned count = b.len();
    for (b.idx = 0; b.idx < count && b.successful;) {
      uint32_t u = b.cur().codepoint;
      if (!isSaraAm(u)) {
        if (!b.nextGlyph()) break;
        continue;
      }
      GlyphInfo* nikhahit = b.outputGlyph(u - 0x0E33 + 0x0E4D);
      if (!nikhahit) break;
      nikhahit->uflags |= kContinuation;
      if (!b.replaceGlyph(u - 1)) break;  // SARA AA
      unsigned end = static_cast<unsigned>(b.out.size());
      b.out[end - 2].generalCategory = static_cast<uint8_t>(unicode::GeneralCategory::Mn);
      unsigned start = end - 2;
      while (start > 0 && isAboveBaseMark(b.out[start - 1].codepoint)) --start;
      if (start + 2 < end) {
        b.mergeOutClusters(start, end);
        GlyphInfo t = b.out[end - 2];
        std::move_backward(b.out.begin() + start, b.out.begin() + end - 2, b.out.begin() + end - 1);
        b.out[start] = t;
      }
      if (start) b.mergeOutClusters(start - 1, end);  // merge_out_grapheme_clusters
    }
    b.sync();
    if (isoScriptTag(plan.script) == makeTag('T', 'h', 'a', 'i') && !plan.map.foundScript[0]) thaiPuaShaping(b, font);
  }
  bool fallbackPosition() const override { return false; }
};

// --- Hangul -----------------------------------------------------------------------------------------------
// Microsoft "Developing OpenType Fonts for Hangul": jamo sequences compose into precomposed syllables the font
// has (The Unicode Standard §3.12 "Conjoining Jamo Behavior"); otherwise the jamo get ljmo/vjmo/tjmo. Tone
// marks move before the syllable unless they have zero width; a lone tone mark gets a dotted circle.

constexpr uint32_t kLBase = 0x1100, kVBase = 0x1161, kTBase = 0x11A7, kSBase = 0xAC00;
constexpr uint32_t kLCount = 19, kVCount = 21, kTCount = 28, kNCount = kVCount * kTCount, kSCount = kLCount * kNCount;
enum JamoFeature : uint8_t { kNoJamo, kLjmo, kVjmo, kTjmo };

bool isCombiningL(uint32_t u) { return u >= kLBase && u < kLBase + kLCount; }
bool isCombiningV(uint32_t u) { return u >= kVBase && u < kVBase + kVCount; }
bool isCombiningT(uint32_t u) { return u > kTBase && u < kTBase + kTCount; }
bool isCombinedS(uint32_t u) { return u >= kSBase && u < kSBase + kSCount; }
bool isL(uint32_t u) { return (u >= 0x1100 && u <= 0x115F) || (u >= 0xA960 && u <= 0xA97C); }
bool isV(uint32_t u) { return (u >= 0x1160 && u <= 0x11A7) || (u >= 0xD7B0 && u <= 0xD7C6); }
bool isT(uint32_t u) { return (u >= 0x11A8 && u <= 0x11FF) || (u >= 0xD7CB && u <= 0xD7FB); }
bool isHangulTone(uint32_t u) { return u == 0x302E || u == 0x302F; }

bool isZeroWidthChar(const FontScale& font, uint32_t u) {
  uint32_t g = 0;
  return font.nominalGlyph(u, g) && font.hAdvance(g) == 0;
}

struct HangulData {
  uint32_t masks[4] = {};
};

class HangulShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "hangul"; }
  std::vector<uint32_t> features() const override {
    return {makeTag('l', 'j', 'm', 'o'), makeTag('v', 'j', 'm', 'o'), makeTag('t', 'j', 'm', 'o')};
  }
  void collectFeatures(MapBuilder& mb) const override {
    for (uint32_t t : features()) mb.addFeature(t);
  }
  // Uniscribe does not apply calt for Hangul, and some fonts would break.
  void overrideFeatures(MapBuilder& mb) const override { mb.disableFeature(makeTag('c', 'a', 'l', 't')); }
  std::shared_ptr<void> createData(const Plan& plan) const override {
    auto d = std::make_shared<HangulData>();
    std::vector<uint32_t> f = features();
    for (unsigned i = 0; i < 3; ++i) d->masks[i + 1] = plan.map.oneMask(f[i]);
    return d;
  }

  void preprocessText(const Plan&, Buffer& b, const FontScale& font) const override {
    for (GlyphInfo& g : b.info) g.shaperAux = kNoJamo;
    b.clearOutput();
    unsigned start = 0, end = 0;  // extent of the last syllable in the output
    unsigned count = b.len();
    for (b.idx = 0; b.idx < count && b.successful;) {
      uint32_t u = b.cur().codepoint;
      if (isHangulTone(u)) {
        // A tone mark after a syllable moves before it (it renders on the left), unless it has zero width.
        if (start < end && end == b.out.size()) {
          b.unsafeToBreakFromOutbuffer(start, b.idx);
          if (!b.nextGlyph()) break;
          if (!isZeroWidthChar(font, u)) {
            b.mergeOutClusters(start, end + 1);
            GlyphInfo tone = b.out[end];
            std::move_backward(b.out.begin() + start, b.out.begin() + end, b.out.begin() + end + 1);
            b.out[start] = tone;
          }
        } else if (font.hasGlyph(0x25CC)) {
          uint32_t chars[2] = {u, 0x25CC};
          if (isZeroWidthChar(font, u)) std::swap(chars[0], chars[1]);
          b.replaceGlyphs(1, 2, chars);
        } else {
          b.nextGlyph();
        }
        start = end = static_cast<unsigned>(b.out.size());
        continue;
      }
      start = static_cast<unsigned>(b.out.size());
      if (isL(u) && b.idx + 1 < count) {
        uint32_t l = u, v = b.cur(1).codepoint;
        if (isV(v)) {
          uint32_t t = 0, tindex = 0;
          if (b.idx + 2 < count) {
            t = b.cur(2).codepoint;
            if (isT(t)) tindex = t - kTBase;
            else t = 0;
          }
          b.unsafeToBreak(b.idx, b.idx + (t ? 3 : 2));
          if (isCombiningL(l) && isCombiningV(v) && (t == 0 || isCombiningT(t))) {
            uint32_t s = kSBase + (l - kLBase) * kNCount + (v - kVBase) * kTCount + tindex;
            if (font.hasGlyph(s)) {
              b.replaceGlyphs(t ? 3 : 2, 1, &s);
              end = start + 1;
              continue;
            }
          }
          // Old Hangul or a font without the syllable: the jamo features shape it.
          b.cur().shaperAux = kLjmo;
          b.nextGlyph();
          b.cur().shaperAux = kVjmo;
          b.nextGlyph();
          if (t) {
            b.cur().shaperAux = kTjmo;
            b.nextGlyph();
            end = start + 3;
          } else {
            end = start + 2;
          }
          if (!b.successful) break;
          b.mergeOutClusters(start, end);
          continue;
        }
      } else if (isCombinedS(u)) {
        uint32_t s = u;
        bool hasGlyph = font.hasGlyph(s);
        uint32_t lindex = (s - kSBase) / kNCount, nindex = (s - kSBase) % kNCount;
        uint32_t vindex = nindex / kTCount, tindex = nindex % kTCount;
        if (!tindex && b.idx + 1 < count && isCombiningT(b.cur(1).codepoint)) {
          uint32_t composed = s + b.cur(1).codepoint - kTBase;  // <LV> + T
          if (font.hasGlyph(composed)) {
            b.replaceGlyphs(2, 1, &composed);
            end = start + 1;
            continue;
          }
          b.unsafeToBreak(b.idx, b.idx + 2);
        }
        // Decompose when the font lacks the syllable, or for an <LV> followed by a non-combining T.
        if (!hasGlyph || (!tindex && b.idx + 1 < count && isT(b.cur(1).codepoint))) {
          uint32_t decomposed[3] = {kLBase + lindex, kVBase + vindex, kTBase + tindex};
          if (font.hasGlyph(decomposed[0]) && font.hasGlyph(decomposed[1]) && (!tindex || font.hasGlyph(decomposed[2]))) {
            unsigned len = tindex ? 3 : 2;
            b.replaceGlyphs(1, len, decomposed);
            if (hasGlyph && !tindex) {  // the following T joins the decomposed syllable
              b.nextGlyph();
              ++len;
            }
            if (!b.successful) break;
            end = start + len;
            unsigned i = start;
            b.out[i++].shaperAux = kLjmo;
            b.out[i++].shaperAux = kVjmo;
            if (i < end) b.out[i++].shaperAux = kTjmo;
            b.mergeOutClusters(start, end);
            continue;
          }
          if (!tindex && b.idx + 1 < count && isT(b.cur(1).codepoint)) b.unsafeToBreak(b.idx, b.idx + 2);
        }
        if (hasGlyph) end = start + 1;
      }
      b.nextGlyph();
    }
    b.sync();
  }
  void setupMasks(const Plan& plan, Buffer& b, const FontScale&) const override {
    const HangulData* d = shaperData<HangulData>(plan);
    if (!d) return;
    for (GlyphInfo& g : b.info) g.mask |= d->masks[g.shaperAux & 3];
  }
  NormalizationMode normalizationPreference() const override { return NormalizationMode::None; }
  ZeroWidthMarks zeroWidthMarks() const override { return ZeroWidthMarks::None; }
};

// --- Hebrew -----------------------------------------------------------------------------------------------
// Presentation forms for fonts without GPOS mark positioning (Mozilla bug 728866), and the SBL Hebrew mark
// order: patah/qamats + sheva/hiriq + meteg/below swaps the last two (HarfBuzz #347). GPOS applies only when
// the font's GPOS has the `hebr` script.

class HebrewShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "hebrew"; }
  std::vector<uint32_t> features() const override { return {}; }
  bool compose(uint32_t a, uint32_t b, uint32_t& ab) const override {
    static constexpr uint16_t kDagesh[0x05EA - 0x05D0 + 1] = {
        0xFB30, 0xFB31, 0xFB32, 0xFB33, 0xFB34, 0xFB35, 0xFB36, 0, 0xFB38, 0xFB39, 0xFB3A, 0xFB3B, 0xFB3C, 0,
        0xFB3E, 0, 0xFB40, 0xFB41, 0, 0xFB43, 0xFB44, 0, 0xFB46, 0xFB47, 0xFB48, 0xFB49, 0xFB4A};
    if (ShaperHooks::compose(a, b, ab)) return true;
    const Plan* plan = currentPlan();
    if (!plan || plan->hasGposMark) return false;
    ab = 0;
    switch (b) {
      case 0x05B4: if (a == 0x05D9) ab = 0xFB1D; break;  // HIRIQ: YOD
      case 0x05B7: ab = a == 0x05F2 ? 0xFB1F : a == 0x05D0 ? 0xFB2E : 0; break;  // PATAH
      case 0x05B8: if (a == 0x05D0) ab = 0xFB2F; break;  // QAMATS: ALEF
      case 0x05B9: if (a == 0x05D5) ab = 0xFB4B; break;  // HOLAM: VAV
      case 0x05BC:  // DAGESH
        if (a >= 0x05D0 && a <= 0x05EA) ab = kDagesh[a - 0x05D0];
        else if (a == 0xFB2A) ab = 0xFB2C;
        else if (a == 0xFB2B) ab = 0xFB2D;
        break;
      case 0x05BF: ab = a == 0x05D1 ? 0xFB4C : a == 0x05DB ? 0xFB4D : a == 0x05E4 ? 0xFB4E : 0; break;  // RAFE
      case 0x05C1: ab = a == 0x05E9 ? 0xFB2A : a == 0xFB49 ? 0xFB2C : 0; break;  // SHIN DOT
      case 0x05C2: ab = a == 0x05E9 ? 0xFB2B : a == 0xFB49 ? 0xFB2D : 0; break;  // SIN DOT
      default: break;
    }
    return ab != 0;
  }
  void reorderMarks(const Plan&, Buffer& b, unsigned start, unsigned end) const override {
    auto cc = [&](unsigned i) -> unsigned { return isUnicodeMark(b.info[i]) ? b.info[i].combiningClass : 0; };
    for (unsigned i = start + 2; i < end; ++i) {
      unsigned c0 = cc(i - 2), c1 = cc(i - 1), c2 = cc(i);
      // Modified classes: patah 20, qamats 21, sheva 22, hiriq 23, meteg 25; 220 is "below".
      if ((c0 == 20 || c0 == 21) && (c1 == 22 || c1 == 23) && (c2 == 25 || c2 == 220)) {
        b.mergeClusters(i - 1, i + 1);
        std::swap(b.info[i - 1], b.info[i]);
        break;
      }
    }
  }
  uint32_t gposTag() const override { return makeTag('h', 'e', 'b', 'r'); }
};

}  // namespace

const ScriptShaper& thaiShaper() {
  static const ThaiShaper shaper;
  return shaper;
}

const ScriptShaper& hangulShaper() {
  static const HangulShaper shaper;
  return shaper;
}

const ScriptShaper& hebrewShaper() {
  static const HebrewShaper shaper;
  return shaper;
}

}  // namespace web::fonts::complex

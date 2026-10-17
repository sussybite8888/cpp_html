// Unicode Normalization Forms (UAX #15, Unicode 18): NFD/NFKD (canonical and compatibility decomposition with the
// Canonical Ordering Algorithm, D108/UAX #15 section 1.2), NFC/NFKC (Canonical Composition Algorithm, D117), Hangul
// syllable (de)composition (Unicode core spec section 3.12), and the quick-check fast paths (UAX #15 section 9).
//
// The decomposition and composition data come from generated/unicode/ucd_tables.inc (UnicodeData.txt with the
// primary-composite pairs already filtered by Full_Composition_Exclusion). Quick-check classes are derived from
// that data lazily (see QuickCheckTables) instead of being read from DerivedNormalizationProps.txt.
#include "unicode/normalize.h"

#include <algorithm>
#include <vector>

#include "base/utf.h"
#include "unicode/properties.h"

namespace web::unicode {

namespace {

// Hangul syllable constants, Unicode core specification section 3.12.
constexpr uint32_t kSBase = 0xAC00, kLBase = 0x1100, kVBase = 0x1161, kTBase = 0x11A7;
constexpr uint32_t kLCount = 19, kVCount = 21, kTCount = 28;
constexpr uint32_t kNCount = kVCount * kTCount, kSCount = kLCount * kNCount;

bool isHangulSyllable(uint32_t cp) { return cp - kSBase < kSCount; }

const DecompositionEntry* findDecomposition(uint32_t cp) {
  const DecompositionEntry* end = kDecompositions + kDecompositionCount;
  const DecompositionEntry* it = std::lower_bound(
      kDecompositions, end, cp, [](const DecompositionEntry& e, uint32_t c) { return e.cp < c; });
  return (it != end && it->cp == cp) ? it : nullptr;
}

// Appends the full (recursive) decomposition of cp: canonical only, or canonical + compatibility.
void decomposeInto(uint32_t cp, bool compat, std::vector<uint32_t>& out, int depth = 0) {
  if (isHangulSyllable(cp)) {  // algorithmic decomposition, section 3.12
    uint32_t s = cp - kSBase;
    out.push_back(kLBase + s / kNCount);
    out.push_back(kVBase + (s % kNCount) / kTCount);
    if (uint32_t t = s % kTCount) out.push_back(kTBase + t);
    return;
  }
  const DecompositionEntry* e = cp >= 0xA0 ? findDecomposition(cp) : nullptr;
  if (!e || (e->compat && !compat) || depth > 8) {  // depth guard: the data never nests that deep
    out.push_back(cp);
    return;
  }
  for (uint16_t k = 0; k < e->length; ++k) decomposeInto(kDecompositionData[e->offset + k], compat, out, depth + 1);
}

// Canonical Ordering Algorithm: stably sort each run of non-starters by combining class.
void canonicalOrder(std::vector<uint32_t>& cps) {
  const size_t n = cps.size();
  for (size_t i = 0; i < n;) {
    if (combiningClass(cps[i]) == 0) { ++i; continue; }
    size_t j = i;
    while (j < n && combiningClass(cps[j]) != 0) ++j;
    if (j - i > 1)
      std::stable_sort(cps.begin() + static_cast<long>(i), cps.begin() + static_cast<long>(j),
                       [](uint32_t a, uint32_t b) { return combiningClass(a) < combiningClass(b); });
    i = j;
  }
}

// Canonical Composition Algorithm (D117): combine each character with the last starter unless blocked.
void composeInPlace(std::vector<uint32_t>& cps) {
  std::vector<uint32_t> out;
  out.reserve(cps.size());
  size_t starter = SIZE_MAX;
  for (uint32_t cp : cps) {
    uint8_t cc = combiningClass(cp);
    if (starter != SIZE_MAX) {
      // Blocked when a character between the starter and cp has a combining class >= cc (or is a starter).
      bool blocked = out.size() - 1 != starter && combiningClass(out.back()) >= cc;
      if (!blocked) {
        if (uint32_t composite = composePair(out[starter], cp)) {
          out[starter] = composite;
          continue;
        }
      }
    }
    if (cc == 0) starter = out.size();
    out.push_back(cp);
  }
  cps = std::move(out);
}

String fromCodePoints(const std::vector<uint32_t>& cps) {
  std::u16string u;
  u.reserve(cps.size());
  for (uint32_t cp : cps) appendUtf16(u, cp);
  return String(StringView(u));
}

bool isAscii(StringView v) {
  for (char16_t c : v)
    if (c >= 0x80) return false;
  return true;
}

// ---- quick check (UAX #15 section 9.1) ---------------------------------------------------------------------------

enum class QC { Yes, Maybe, No };

// Per form: the sorted code points whose single-character normalization changes them ("No"), and for the composing
// forms the code points that may combine with a preceding character ("Maybe"). Built once, on first use, from the
// decomposition and composition tables (about 6000 candidates).
struct QuickCheckTables {
  std::vector<uint32_t> no[4];
  std::vector<uint32_t> maybe;

  QuickCheckTables();
};

bool containsSorted(const std::vector<uint32_t>& v, uint32_t cp) { return std::binary_search(v.begin(), v.end(), cp); }

const QuickCheckTables& quickCheckTables() {
  static const QuickCheckTables tables;
  return tables;
}

String normalizeFull(const String& s, NormalizationForm form);

QuickCheckTables::QuickCheckTables() {
  for (size_t i = 0; i < kCompositionCount; ++i) maybe.push_back(kCompositions[i].second);
  for (uint32_t v = kVBase; v < kVBase + kVCount; ++v) maybe.push_back(v);
  for (uint32_t t = kTBase + 1; t < kTBase + kTCount; ++t) maybe.push_back(t);
  std::sort(maybe.begin(), maybe.end());
  maybe.erase(std::unique(maybe.begin(), maybe.end()), maybe.end());
  // A composite whose decomposition starts with a character that can combine with a preceding starter may itself
  // change in context (Kirat Rai 16D68 = 16D67 16D67, and 16D63 + 16D67 composes), so it is Maybe too.
  const std::vector<uint32_t> seconds = maybe;
  for (size_t k = 0; k < kDecompositionCount; ++k) {
    if (kDecompositions[k].compat) continue;
    std::vector<uint32_t> full;
    decomposeInto(kDecompositions[k].cp, false, full);
    if (containsSorted(seconds, full[0])) maybe.push_back(kDecompositions[k].cp);
  }
  std::sort(maybe.begin(), maybe.end());
  maybe.erase(std::unique(maybe.begin(), maybe.end()), maybe.end());

  const NormalizationForm forms[4] = {NormalizationForm::NFC, NormalizationForm::NFD, NormalizationForm::NFKC,
                                      NormalizationForm::NFKD};
  for (size_t k = 0; k < kDecompositionCount; ++k) {
    uint32_t cp = kDecompositions[k].cp;
    std::u16string one;
    appendUtf16(one, cp);
    for (int f = 0; f < 4; ++f) {
      String single{StringView(one)};
      if (normalizeFull(single, forms[f]).view() != StringView(one)) no[f].push_back(cp);
    }
  }
  // Hangul syllables decompose under NFD/NFKD only (the range is tested directly in qcClass).
  for (auto& v : no) std::sort(v.begin(), v.end());
}

QC qcClass(uint32_t cp, NormalizationForm form) {
  const bool compat = form == NormalizationForm::NFKC || form == NormalizationForm::NFKD;
  const bool composing = form == NormalizationForm::NFC || form == NormalizationForm::NFKC;
  if (cp < (compat ? 0xA0u : 0xC0u)) return QC::Yes;  // nothing below decomposes (and nothing there is Maybe)
  if (isHangulSyllable(cp)) return composing ? QC::Yes : QC::No;
  const QuickCheckTables& t = quickCheckTables();
  if (containsSorted(t.no[static_cast<int>(form)], cp)) return QC::No;
  if (composing && containsSorted(t.maybe, cp)) return QC::Maybe;
  return QC::Yes;
}

// Scans the string: false = definitely not normalized; `maybe` set when only a full check can decide.
bool quickCheck(StringView v, NormalizationForm form, bool& maybe) {
  maybe = false;
  uint8_t lastCc = 0;
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    uint8_t cc = combiningClass(cp);
    if (cc != 0 && lastCc > cc) return false;  // out of canonical order
    switch (qcClass(cp, form)) {
      case QC::No: return false;
      case QC::Maybe: maybe = true; break;
      case QC::Yes: break;
    }
    lastCc = cc;
  }
  return true;
}

String normalizeFull(const String& s, NormalizationForm form) {
  const bool compat = form == NormalizationForm::NFKC || form == NormalizationForm::NFKD;
  const bool compose = form == NormalizationForm::NFC || form == NormalizationForm::NFKC;
  StringView v = s.view();
  std::vector<uint32_t> cps;
  cps.reserve(v.size());
  for (size_t i = 0; i < v.size();) decomposeInto(decodeUtf16(v, i), compat, cps);
  canonicalOrder(cps);
  if (compose) composeInPlace(cps);
  return fromCodePoints(cps);
}

}  // namespace

String normalize(const String& s, NormalizationForm form) {
  StringView v = s.view();
  if (isAscii(v)) return s;
  bool maybe;
  if (quickCheck(v, form, maybe) && !maybe) return s;
  return normalizeFull(s, form);
}

bool isNormalized(const String& s, NormalizationForm form) {
  StringView v = s.view();
  if (isAscii(v)) return true;
  bool maybe;
  if (!quickCheck(v, form, maybe)) return false;
  if (!maybe) return true;
  return normalizeFull(s, form).view() == v;  // Maybe: resolved by the full algorithm (UAX #15 section 9.1)
}

void decompose(uint32_t cp, bool compat, std::u16string& out) {
  std::vector<uint32_t> cps;
  decomposeInto(cp, compat, cps);
  canonicalOrder(cps);
  for (uint32_t c : cps) appendUtf16(out, c);
}

uint32_t composePair(uint32_t first, uint32_t second) {
  // Hangul: L+V -> LV, LV+T -> LVT (section 3.12).
  if (first - kLBase < kLCount && second - kVBase < kVCount)
    return kSBase + ((first - kLBase) * kVCount + (second - kVBase)) * kTCount;
  if (isHangulSyllable(first) && (first - kSBase) % kTCount == 0 && second > kTBase && second - kTBase < kTCount)
    return first + (second - kTBase);
  const CompositionEntry* end = kCompositions + kCompositionCount;
  const CompositionEntry* it = std::lower_bound(kCompositions, end, std::make_pair(first, second),
                                                [](const CompositionEntry& e, const std::pair<uint32_t, uint32_t>& k) {
                                                  return e.first != k.first ? e.first < k.first : e.second < k.second;
                                                });
  return (it != end && it->first == first && it->second == second) ? it->composite : 0;
}

}  // namespace web::unicode

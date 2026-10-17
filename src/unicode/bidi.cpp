// Unicode Bidirectional Algorithm (UAX #9, Unicode 18): P1-P3, X1-X10, W1-W7, N0-N2, I1-I2, L1, L2.
//
// The structure follows the UAX #9 reference implementation. A paragraph is converted to an array of code
// points (a surrogate pair is one element), resolved, and the levels are expanded back to UTF-16 code units.
// Characters removed by X9 (embedding/override controls, PDF and BN) never take part in the run sequences;
// they receive the level of the preceding retained character (UAX #9 section 5.2, "Retaining BNs and Explicit
// Formatting Characters") so that line layout never sees a spurious level change at a control character.
#include "unicode/bidi.h"

#include <algorithm>

#include "base/utf.h"
#include "unicode/properties.h"

namespace web::unicode {

namespace {

using BC = BidiClass;

constexpr int kMaxDepth = 125;         // BD2 max_depth
constexpr size_t kMaxBracketStack = 63;  // BD16 stack size

bool isIsolateInitiator(BC c) { return c == BC::LRI || c == BC::RLI || c == BC::FSI; }
bool isIsolateControl(BC c) { return isIsolateInitiator(c) || c == BC::PDI; }
// X9: these classes are removed from the paragraph before X10.
bool isRemovedByX9(BC c) {
  return c == BC::LRE || c == BC::RLE || c == BC::LRO || c == BC::RLO || c == BC::PDF || c == BC::BN;
}
// N1/N2 "NI": neutral or isolate formatting character.
bool isNeutralOrIsolate(BC c) {
  return c == BC::B || c == BC::S || c == BC::WS || c == BC::ON || isIsolateControl(c);
}
BC directionClass(int level) { return (level & 1) ? BC::R : BC::L; }
// N0/N1: EN and AN count as R for context.
BC strongForNeutrals(BC c) {
  if (c == BC::L) return BC::L;
  if (c == BC::R || c == BC::EN || c == BC::AN) return BC::R;
  return BC::ON;
}
// BD16: U+2329/U+232A are canonically equivalent to U+3008/U+3009 and match each other.
uint32_t canonicalBracket(uint32_t cp) {
  if (cp == 0x2329) return 0x3008;
  if (cp == 0x232A) return 0x3009;
  return cp;
}

struct BracketPair {
  size_t open, close;  // indexes into the isolating run sequence
};

class ParagraphResolver {
 public:
  ParagraphResolver(std::vector<uint32_t> cps) : cps_(std::move(cps)), n_(cps_.size()) {
    orig_.resize(n_);
    for (size_t i = 0; i < n_; ++i) orig_[i] = bidiClass(cps_[i]);
    types_ = orig_;
    levels_.assign(n_, 0);
    computeIsolatePairs();
  }

  // P2/P3 over [begin, end): 0 = L, 1 = R/AL, -1 = no strong character.
  int firstStrongLevel(size_t begin, size_t end) const {
    for (size_t i = begin; i < end; ++i) {
      BC c = orig_[i];
      if (c == BC::L) return 0;
      if (c == BC::R || c == BC::AL) return 1;
      if (isIsolateInitiator(c)) {
        if (matchingPdi_[i] >= end) return -1;  // skipped to the end of the paragraph
        i = matchingPdi_[i];
      }
    }
    return -1;
  }

  // Runs X1-X10, W, N, I on the paragraph and returns the levels (one per element, before L1).
  std::vector<uint8_t> resolve(int paragraphLevel) {
    paraLevel_ = static_cast<uint8_t>(paragraphLevel);
    explicitLevels();
    resolved_ = levels_;  // I1/I2 results go here: sos/eos of later sequences use the explicit levels
    std::vector<std::vector<size_t>> sequences = isolatingRunSequences();
    for (const auto& seq : sequences) resolveSequence(seq);
    // Removed characters take the level of the preceding retained character.
    uint8_t prev = paraLevel_;
    for (size_t i = 0; i < n_; ++i) {
      if (isRemovedByX9(orig_[i])) resolved_[i] = prev;
      else prev = resolved_[i];
    }
    return resolved_;
  }

 private:
  // BD9: matching PDI for every isolate initiator (n_ when none) and the reverse map (SIZE_MAX when none).
  void computeIsolatePairs() {
    matchingPdi_.assign(n_, n_);
    matchingInitiator_.assign(n_, SIZE_MAX);
    std::vector<size_t> stack;
    for (size_t i = 0; i < n_; ++i) {
      if (isIsolateInitiator(orig_[i])) {
        stack.push_back(i);
      } else if (orig_[i] == BC::PDI && !stack.empty()) {
        matchingPdi_[stack.back()] = i;
        matchingInitiator_[i] = stack.back();
        stack.pop_back();
      } else if (orig_[i] == BC::B) {
        stack.clear();  // an isolate never spans a paragraph separator
      }
    }
  }

  struct StackEntry {
    uint8_t level;
    BC override;  // ON = neutral, L or R
    bool isolate;
  };

  // X1-X8.
  void explicitLevels() {
    std::vector<StackEntry> stack;
    stack.reserve(kMaxDepth + 2);
    stack.push_back({paraLevel_, BC::ON, false});
    int overflowIsolates = 0, overflowEmbeddings = 0, validIsolates = 0;
    for (size_t i = 0; i < n_; ++i) {
      BC c = orig_[i];
      const StackEntry top = stack.back();
      switch (c) {
        case BC::RLE: case BC::LRE: case BC::RLO: case BC::LRO: {  // X2-X5
          levels_[i] = top.level;
          bool rtl = c == BC::RLE || c == BC::RLO;
          int next = rtl ? ((top.level + 1) | 1) : ((top.level + 2) & ~1);
          if (next <= kMaxDepth && overflowIsolates == 0 && overflowEmbeddings == 0) {
            BC ov = c == BC::RLO ? BC::R : c == BC::LRO ? BC::L : BC::ON;
            stack.push_back({static_cast<uint8_t>(next), ov, false});
          } else if (overflowIsolates == 0) {
            ++overflowEmbeddings;
          }
          break;
        }
        case BC::RLI: case BC::LRI: case BC::FSI: {  // X5a-X5c
          levels_[i] = top.level;
          if (top.override != BC::ON) types_[i] = top.override;
          bool rtl = c == BC::RLI;
          if (c == BC::FSI) {
            size_t end = matchingPdi_[i];  // n_ when unmatched: the text up to the end of the paragraph
            rtl = firstStrongLevel(i + 1, end) == 1;
          }
          int next = rtl ? ((top.level + 1) | 1) : ((top.level + 2) & ~1);
          if (next <= kMaxDepth && overflowIsolates == 0 && overflowEmbeddings == 0) {
            ++validIsolates;
            stack.push_back({static_cast<uint8_t>(next), BC::ON, true});
          } else {
            ++overflowIsolates;
          }
          break;
        }
        case BC::PDI: {  // X6a
          if (overflowIsolates > 0) {
            --overflowIsolates;
          } else if (validIsolates > 0) {
            overflowEmbeddings = 0;
            while (!stack.back().isolate) stack.pop_back();
            stack.pop_back();
            --validIsolates;
          }
          const StackEntry& now = stack.back();
          levels_[i] = now.level;
          if (now.override != BC::ON) types_[i] = now.override;
          break;
        }
        case BC::PDF:  // X7
          levels_[i] = top.level;
          if (overflowIsolates > 0) {
          } else if (overflowEmbeddings > 0) {
            --overflowEmbeddings;
          } else if (!top.isolate && stack.size() >= 2) {
            stack.pop_back();
          }
          break;
        case BC::B:  // X8: a paragraph separator takes the paragraph level.
          levels_[i] = paraLevel_;
          break;
        case BC::BN:
          levels_[i] = top.level;
          break;
        default:  // X6
          levels_[i] = top.level;
          if (top.override != BC::ON) types_[i] = top.override;
          break;
      }
    }
  }

  // X10 / BD13: isolating run sequences over the retained characters (indexes into the paragraph).
  std::vector<std::vector<size_t>> isolatingRunSequences() const {
    // BD7 level runs over the characters left after X9.
    std::vector<std::vector<size_t>> runs;
    std::vector<size_t> runOf(n_, SIZE_MAX);
    int currentLevel = -1;
    for (size_t i = 0; i < n_; ++i) {
      if (isRemovedByX9(orig_[i])) continue;
      if (levels_[i] != currentLevel) {
        runs.emplace_back();
        currentLevel = levels_[i];
      }
      runs.back().push_back(i);
      runOf[i] = runs.size() - 1;
    }
    std::vector<std::vector<size_t>> sequences;
    for (const auto& run : runs) {
      size_t first = run.front();
      if (orig_[first] == BC::PDI && matchingInitiator_[first] != SIZE_MAX) continue;  // continues a sequence
      std::vector<size_t> seq;
      const std::vector<size_t>* cur = &run;
      for (;;) {
        seq.insert(seq.end(), cur->begin(), cur->end());
        size_t last = cur->back();
        if (isIsolateInitiator(orig_[last]) && matchingPdi_[last] < n_ && runOf[matchingPdi_[last]] != SIZE_MAX)
          cur = &runs[runOf[matchingPdi_[last]]];
        else
          break;
      }
      sequences.push_back(std::move(seq));
    }
    return sequences;
  }

  size_t previousRetained(size_t i) const {  // SIZE_MAX when none
    while (i > 0) {
      --i;
      if (!isRemovedByX9(orig_[i])) return i;
    }
    return SIZE_MAX;
  }
  size_t nextRetained(size_t i) const {  // n_ when none
    for (++i; i < n_; ++i)
      if (!isRemovedByX9(orig_[i])) return i;
    return n_;
  }

  void resolveSequence(const std::vector<size_t>& idx) {
    const size_t m = idx.size();
    const int level = levels_[idx[0]];
    // sos / eos (X10).
    size_t prev = previousRetained(idx[0]);
    int prevLevel = prev == SIZE_MAX ? paraLevel_ : levels_[prev];
    BC sos = directionClass(std::max(prevLevel, level));
    size_t lastIdx = idx[m - 1];
    int nextLevel;
    if (isIsolateInitiator(orig_[lastIdx])) {
      nextLevel = paraLevel_;  // an isolate initiator lacking a matching PDI
    } else {
      size_t next = nextRetained(lastIdx);
      nextLevel = next >= n_ ? paraLevel_ : levels_[next];
    }
    BC eos = directionClass(std::max(nextLevel, level));

    std::vector<BC> t(m);
    for (size_t k = 0; k < m; ++k) t[k] = types_[idx[k]];

    resolveWeak(t, sos);
    resolveBrackets(t, idx, sos, level);
    resolveNeutrals(t, sos, eos, level);

    // I1/I2.
    for (size_t k = 0; k < m; ++k) {
      uint8_t lv = static_cast<uint8_t>(level);
      if ((level & 1) == 0) {
        if (t[k] == BC::R) lv += 1;
        else if (t[k] == BC::AN || t[k] == BC::EN) lv += 2;
      } else if (t[k] == BC::L || t[k] == BC::EN || t[k] == BC::AN) {
        lv += 1;
      }
      resolved_[idx[k]] = lv;
    }
  }

  // W1-W7 on one isolating run sequence.
  static void resolveWeak(std::vector<BC>& t, BC sos) {
    const size_t m = t.size();
    // W1: NSM takes the type of the previous character (ON after an isolate initiator or PDI).
    BC prev = sos;
    for (size_t k = 0; k < m; ++k) {
      if (t[k] == BC::NSM) {
        t[k] = prev;
      } else {
        prev = isIsolateControl(t[k]) ? BC::ON : t[k];
      }
    }
    // W2: EN after AL becomes AN. W3: AL becomes R.
    BC lastStrong = sos;
    for (size_t k = 0; k < m; ++k) {
      if (t[k] == BC::L || t[k] == BC::R || t[k] == BC::AL) lastStrong = t[k];
      else if (t[k] == BC::EN && lastStrong == BC::AL) t[k] = BC::AN;
    }
    for (size_t k = 0; k < m; ++k)
      if (t[k] == BC::AL) t[k] = BC::R;
    // W4: a single ES between two EN becomes EN; a single CS between two numbers of the same type joins them.
    for (size_t k = 1; k + 1 < m; ++k) {
      if (t[k] == BC::ES && t[k - 1] == BC::EN && t[k + 1] == BC::EN) t[k] = BC::EN;
      else if (t[k] == BC::CS && t[k - 1] == BC::EN && t[k + 1] == BC::EN) t[k] = BC::EN;
      else if (t[k] == BC::CS && t[k - 1] == BC::AN && t[k + 1] == BC::AN) t[k] = BC::AN;
    }
    // W5: a sequence of ET adjacent to an EN becomes EN.
    for (size_t k = 0; k < m;) {
      if (t[k] != BC::ET) { ++k; continue; }
      size_t e = k;
      while (e < m && t[e] == BC::ET) ++e;
      if ((k > 0 && t[k - 1] == BC::EN) || (e < m && t[e] == BC::EN))
        for (size_t j = k; j < e; ++j) t[j] = BC::EN;
      k = e;
    }
    // W6: remaining separators and terminators become ON.
    for (size_t k = 0; k < m; ++k)
      if (t[k] == BC::ES || t[k] == BC::ET || t[k] == BC::CS) t[k] = BC::ON;
    // W7: EN after L becomes L.
    lastStrong = sos;
    for (size_t k = 0; k < m; ++k) {
      if (t[k] == BC::L || t[k] == BC::R) lastStrong = t[k];
      else if (t[k] == BC::EN && lastStrong == BC::L) t[k] = BC::L;
    }
  }

  // BD16: bracket pairs of the sequence, sorted by opening position.
  std::vector<BracketPair> findBracketPairs(const std::vector<BC>& t, const std::vector<size_t>& idx) const {
    std::vector<BracketPair> pairs;
    struct Opener { uint32_t closing; size_t pos; };
    std::vector<Opener> stack;
    for (size_t k = 0; k < t.size(); ++k) {
      if (t[k] != BC::ON) continue;  // BD14/BD15: the current class must be ON
      bool isOpen = false;
      uint32_t partner = bidiPairedBracket(cps_[idx[k]], isOpen);
      if (partner == 0) continue;
      if (isOpen) {
        if (stack.size() == kMaxBracketStack) break;  // stop processing BD16 for the rest of the sequence
        stack.push_back({canonicalBracket(partner), k});
      } else {
        uint32_t me = canonicalBracket(cps_[idx[k]]);
        for (size_t s = stack.size(); s-- > 0;) {
          if (stack[s].closing == me) {
            pairs.push_back({stack[s].pos, k});
            stack.resize(s);
            break;
          }
        }
      }
    }
    std::sort(pairs.begin(), pairs.end(), [](const BracketPair& a, const BracketPair& b) { return a.open < b.open; });
    return pairs;
  }

  // N0: resolve paired brackets.
  void resolveBrackets(std::vector<BC>& t, const std::vector<size_t>& idx, BC sos, int level) const {
    std::vector<BracketPair> pairs = findBracketPairs(t, idx);
    if (pairs.empty()) return;
    const BC embedding = directionClass(level);
    const BC opposite = embedding == BC::L ? BC::R : BC::L;
    for (const BracketPair& p : pairs) {
      bool foundEmbedding = false, foundOpposite = false;
      for (size_t k = p.open + 1; k < p.close; ++k) {
        BC s = strongForNeutrals(t[k]);
        if (s == embedding) { foundEmbedding = true; break; }
        if (s == opposite) foundOpposite = true;
      }
      BC dir;
      if (foundEmbedding) {
        dir = embedding;  // N0 b
      } else if (foundOpposite) {
        BC before = sos;  // N0 c: look at the context before the opening bracket
        for (size_t k = p.open; k-- > 0;) {
          BC s = strongForNeutrals(t[k]);
          if (s != BC::ON) { before = s; break; }
        }
        dir = before == opposite ? opposite : embedding;
      } else {
        continue;  // N0 d: no strong type inside
      }
      t[p.open] = t[p.close] = dir;
      // Characters that were NSM before W1 following a changed bracket take its type.
      for (size_t k = p.open + 1; k < p.close && orig_[idx[k]] == BC::NSM; ++k) t[k] = dir;
      for (size_t k = p.close + 1; k < t.size() && orig_[idx[k]] == BC::NSM; ++k) t[k] = dir;
    }
  }

  // N1, N2.
  static void resolveNeutrals(std::vector<BC>& t, BC sos, BC eos, int level) {
    const size_t m = t.size();
    const BC embedding = directionClass(level);
    for (size_t k = 0; k < m;) {
      if (!isNeutralOrIsolate(t[k])) { ++k; continue; }
      size_t e = k;
      while (e < m && isNeutralOrIsolate(t[e])) ++e;
      BC leading = k == 0 ? sos : strongForNeutrals(t[k - 1]);
      BC trailing = e == m ? eos : strongForNeutrals(t[e]);
      BC dir = leading == trailing ? leading : embedding;
      for (size_t j = k; j < e; ++j) t[j] = dir;
      k = e;
    }
  }

  std::vector<uint32_t> cps_;
  size_t n_;
  std::vector<BC> orig_, types_;
  std::vector<uint8_t> levels_, resolved_;
  std::vector<size_t> matchingPdi_, matchingInitiator_;
  uint8_t paraLevel_ = 0;
};

// Splits UTF-16 text into code points (a lone surrogate is its own element) and records the code unit offset
// of each element.
void toCodePoints(StringView text, std::vector<uint32_t>& cps, std::vector<size_t>& unitStart) {
  cps.reserve(text.size());
  unitStart.reserve(text.size() + 1);
  for (size_t i = 0; i < text.size();) {
    unitStart.push_back(i);
    cps.push_back(decodeUtf16(text, i));
  }
  unitStart.push_back(text.size());
}

}  // namespace

Direction detectBaseDirection(StringView text, bool* foundStrong) {
  // P2/P3 on the whole text; text between an isolate initiator and its matching PDI is skipped.
  std::vector<uint32_t> cps;
  std::vector<size_t> unitStart;
  toCodePoints(text, cps, unitStart);
  ParagraphResolver r(std::move(cps));
  int lvl = r.firstStrongLevel(0, unitStart.size() - 1);
  if (foundStrong) *foundStrong = lvl >= 0;
  return lvl == 1 ? Direction::Rtl : Direction::Ltr;
}

BidiParagraph resolveLevels(StringView paragraph, const Direction* forced) {
  BidiParagraph result;
  result.levels.assign(paragraph.size(), 0);
  std::vector<uint32_t> allCps;
  std::vector<size_t> allStart;
  toCodePoints(paragraph, allCps, allStart);
  const size_t total = allCps.size();
  bool first = true;
  // P1: split into paragraphs after each paragraph separator; each is resolved on its own.
  for (size_t begin = 0; begin < total || first;) {
    size_t end = begin;
    while (end < total && bidiClass(allCps[end]) != BidiClass::B) ++end;
    if (end < total) ++end;  // the separator belongs to the paragraph it ends
    std::vector<uint32_t> cps(allCps.begin() + static_cast<long>(begin), allCps.begin() + static_cast<long>(end));
    ParagraphResolver r(std::move(cps));
    int level;
    if (forced) {
      level = *forced == Direction::Rtl ? 1 : 0;
    } else {
      level = std::max(0, r.firstStrongLevel(0, end - begin));  // P2/P3: default to LTR
    }
    if (first) result.baseDirection = level == 1 ? Direction::Rtl : Direction::Ltr;
    first = false;
    std::vector<uint8_t> levels = r.resolve(level);
    for (size_t k = begin; k < end; ++k)
      for (size_t u = allStart[k]; u < allStart[k + 1]; ++u) result.levels[u] = levels[k - begin];
    begin = end;
  }
  return result;
}

void resetTrailingWhitespaceLevels(StringView text, std::vector<uint8_t>& levels, size_t start, size_t end,
                                   uint8_t paragraphLevel) {
  // L1: segment and paragraph separators, and any whitespace / isolate formatting characters (and, per
  // section 5.2, the retained X9 characters) before them or at the end of the line, take the paragraph level.
  end = std::min({end, levels.size(), text.size()});
  bool reset = true;  // the end of the line behaves like a separator
  size_t i = end;
  while (i > start) {
    size_t unitEnd = i;
    uint32_t cp = decodeUtf16Backward(text, i);
    if (i < start) i = start;
    BC c = bidiClass(cp);
    if (c == BC::B || c == BC::S) {
      reset = true;
    } else if (!(c == BC::WS || isIsolateControl(c) || isRemovedByX9(c))) {
      reset = false;
    }
    if (reset)
      for (size_t u = i; u < unitEnd; ++u) levels[u] = paragraphLevel;
  }
}

std::vector<VisualRun> reorderLine(const std::vector<uint8_t>& levels, size_t start, size_t end) {
  // L2: from the highest level to the lowest odd level, reverse every contiguous run at that level or higher.
  std::vector<VisualRun> runs;
  end = std::min(end, levels.size());
  if (start >= end) return runs;
  size_t runStart = start;
  for (size_t i = start + 1; i <= end; ++i) {
    if (i == end || levels[i] != levels[runStart]) {
      runs.push_back({runStart, i, levels[runStart]});
      runStart = i;
    }
  }
  uint8_t maxLevel = 0, minOdd = 255;
  for (const VisualRun& r : runs) {
    maxLevel = std::max(maxLevel, r.level);
    if (r.level & 1) minOdd = std::min(minOdd, r.level);
  }
  for (int lvl = maxLevel; lvl >= 1 && lvl >= static_cast<int>(minOdd); --lvl) {
    size_t i = 0;
    while (i < runs.size()) {
      if (runs[i].level < lvl) {
        ++i;
        continue;
      }
      size_t j = i;
      while (j < runs.size() && runs[j].level >= lvl) ++j;
      std::reverse(runs.begin() + static_cast<long>(i), runs.begin() + static_cast<long>(j));
      i = j;
    }
  }
  return runs;
}

}  // namespace web::unicode

// UAX #9 and UAX #15 conformance runner.
//
//   unicode_bidi_norm_runner <fetched-dir> <sample-dir> [--min-pass N] [--min-pass-file F] [--suite name]...
//                            [--verbose]
//
// Suites (each prints "unicode_bidi_norm-<suite>: <pass>/<total> (<pct>%) [<source>]"):
//   bidi_character  BidiCharacterTest.txt: code point input, paragraph direction 0/1/2, expected paragraph level,
//                   resolved levels and visual order (UAX #9 rules P2-L2 on one line).
//   bidi            BidiTest.txt: bidi class sequences (one representative character per class) for each paragraph
//                   direction in the bitset.
//   normalization   NormalizationTest.txt: the five-column invariants of its header for NFC/NFD/NFKC/NFKD, the
//                   isNormalized() consistency of every column, and (full file only) that every code point not
//                   listed in Part 1 is unchanged by all four forms.
// A file is read from <fetched-dir> (tools/fetch_test_data.py) when present, else from <sample-dir>.
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <map>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "base/string.h"
#include "base/utf.h"
#include "framework/threshold.h"
#include "unicode/bidi.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"

using namespace web;
using namespace web::unicode;

namespace {

struct Tally {
  int pass = 0, total = 0;
  std::string source;
  double pct() const { return total ? 100.0 * pass / total : 0; }
};

bool verbose = false;
int failuresShown = 0;
void fail(const char* suite, int lineNo, const std::string& what) {
  if (verbose && failuresShown++ < 40) std::printf("  FAIL %s line %d: %s\n", suite, lineNo, what.c_str());
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == sep) { out.push_back(cur); cur.clear(); }
    else cur.push_back(c);
  }
  out.push_back(cur);
  return out;
}

std::vector<std::string> words(const std::string& s) {
  std::istringstream in(s);
  std::vector<std::string> out;
  std::string w;
  while (in >> w) out.push_back(w);
  return out;
}

std::vector<uint32_t> parseCodePoints(const std::string& field) {
  std::vector<uint32_t> cps;
  for (const std::string& w : words(field)) cps.push_back(static_cast<uint32_t>(std::strtoul(w.c_str(), nullptr, 16)));
  return cps;
}

std::u16string toUtf16(const std::vector<uint32_t>& cps) {
  std::u16string u;
  for (uint32_t cp : cps) appendUtf16(u, cp);
  return u;
}

bool openData(const std::string& fetched, const std::string& sample, const char* name, std::ifstream& in,
              std::string& source, bool& full) {
  in.open(fetched + "/" + name);
  full = in.is_open();
  if (!full) in.open(sample + "/" + name);
  source = full ? "full" : "sample";
  return in.is_open();
}

// ---- bidi -------------------------------------------------------------------------------------------------------

// Resolved levels with L1 applied, per code point (-1 where the character is removed by X9 for `expectedX`).
struct BidiOutcome {
  int paragraphLevel;
  std::vector<int> levels;      // per code point
  std::vector<size_t> order;    // visual order of code point indexes
};

BidiOutcome runBidi(const std::vector<uint32_t>& cps, const Direction* forced) {
  std::u16string text = toUtf16(cps);
  BidiParagraph p = resolveLevels(text, forced);
  uint8_t paraLevel = p.baseDirection == Direction::Rtl ? 1 : 0;
  resetTrailingWhitespaceLevels(text, p.levels, 0, text.size(), paraLevel);
  BidiOutcome o;
  o.paragraphLevel = paraLevel;
  std::vector<size_t> unitToCp(text.size());
  size_t u = 0;
  for (size_t k = 0; k < cps.size(); ++k) {
    size_t n = cps[k] >= 0x10000 ? 2 : 1;
    o.levels.push_back(p.levels[u]);
    for (size_t j = 0; j < n; ++j) unitToCp[u + j] = k;
    u += n;
  }
  for (const VisualRun& r : reorderLine(p.levels, 0, text.size())) {
    if (r.level & 1) {
      for (size_t i = r.end; i-- > r.start;) o.order.push_back(unitToCp[i]);
    } else {
      for (size_t i = r.start; i < r.end; ++i) o.order.push_back(unitToCp[i]);
    }
  }
  // A code point visited twice (surrogate pair) is emitted once.
  std::vector<size_t> dedup;
  for (size_t k : o.order)
    if (dedup.empty() || dedup.back() != k) dedup.push_back(k);
  o.order = dedup;
  return o;
}

bool matchesExpected(const BidiOutcome& o, const std::vector<std::string>& expLevels,
                     const std::vector<std::string>& expOrder, std::string& why) {
  if (expLevels.size() != o.levels.size()) { why = "level count"; return false; }
  std::vector<bool> skipped(o.levels.size(), false);
  for (size_t k = 0; k < expLevels.size(); ++k) {
    if (expLevels[k] == "x") { skipped[k] = true; continue; }
    if (std::atoi(expLevels[k].c_str()) != o.levels[k]) { why = "level at " + std::to_string(k); return false; }
  }
  std::vector<size_t> order;
  for (size_t k : o.order)
    if (!skipped[k]) order.push_back(k);
  if (order.size() != expOrder.size()) { why = "order length"; return false; }
  for (size_t k = 0; k < order.size(); ++k)
    if (order[k] != static_cast<size_t>(std::atoi(expOrder[k].c_str()))) { why = "order at " + std::to_string(k); return false; }
  return true;
}

Tally runBidiCharacterTest(const std::string& fetched, const std::string& sample) {
  Tally t;
  std::ifstream in;
  bool full;
  if (!openData(fetched, sample, "BidiCharacterTest.txt", in, t.source, full)) { t.source = "missing"; return t; }
  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    ++lineNo;
    if (line.empty() || line[0] == '#') continue;
    std::vector<std::string> f = split(line, ';');
    if (f.size() < 5) continue;
    std::vector<uint32_t> cps = parseCodePoints(f[0]);
    int dir = std::atoi(f[1].c_str());
    int expectedPara = std::atoi(f[2].c_str());
    Direction ltr = Direction::Ltr, rtl = Direction::Rtl;
    BidiOutcome o = runBidi(cps, dir == 0 ? &ltr : dir == 1 ? &rtl : nullptr);
    ++t.total;
    std::string why;
    if (o.paragraphLevel != expectedPara) why = "paragraph level";
    else if (matchesExpected(o, words(f[3]), words(f[4]), why)) { ++t.pass; continue; }
    fail("bidi_character", lineNo, why + ": " + line.substr(0, 100));
  }
  return t;
}

uint32_t representative(const std::string& cls) {
  static const struct { const char* name; uint32_t cp; } kReps[] = {
      {"L", 0x61}, {"R", 0x5D0}, {"AL", 0x627}, {"EN", 0x30}, {"ES", 0x2B}, {"ET", 0x23}, {"AN", 0x660},
      {"CS", 0x2C}, {"NSM", 0x300}, {"BN", 0x200B}, {"B", 0x2029}, {"S", 0x9}, {"WS", 0x20}, {"ON", 0x21},
      {"LRE", 0x202A}, {"LRO", 0x202D}, {"RLE", 0x202B}, {"RLO", 0x202E}, {"PDF", 0x202C}, {"LRI", 0x2066},
      {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069}};
  for (const auto& r : kReps)
    if (cls == r.name) return r.cp;
  return 0x61;
}

Tally runBidiTest(const std::string& fetched, const std::string& sample) {
  Tally t;
  std::ifstream in;
  bool full;
  if (!openData(fetched, sample, "BidiTest.txt", in, t.source, full)) { t.source = "missing"; return t; }
  std::string line;
  int lineNo = 0;
  std::vector<std::string> levels, order;
  while (std::getline(in, line)) {
    ++lineNo;
    if (line.empty() || line[0] == '#') continue;
    if (line[0] == '@') {
      if (line.rfind("@Levels:", 0) == 0) levels = words(line.substr(8));
      else if (line.rfind("@Reorder:", 0) == 0) order = words(line.substr(9));
      continue;
    }
    size_t semi = line.find(';');
    if (semi == std::string::npos) continue;
    std::vector<uint32_t> cps;
    for (const std::string& w : words(line.substr(0, semi))) cps.push_back(representative(w));
    int bitset = std::atoi(line.c_str() + semi + 1);
    // bitset: 1 = auto-LTR, 2 = LTR, 4 = RTL
    for (int bit : {1, 2, 4}) {
      if (!(bitset & bit)) continue;
      Direction ltr = Direction::Ltr, rtl = Direction::Rtl;
      BidiOutcome o = runBidi(cps, bit == 1 ? nullptr : bit == 2 ? &ltr : &rtl);
      ++t.total;
      std::string why;
      if (matchesExpected(o, levels, order, why)) { ++t.pass; continue; }
      fail("bidi", lineNo, why + " (dir " + std::to_string(bit) + "): " + line.substr(0, 100));
    }
  }
  return t;
}

// ---- normalization -----------------------------------------------------------------------------------------------

String fromCodePoints(const std::vector<uint32_t>& cps) { return String(StringView(toUtf16(cps))); }

Tally runNormalizationTest(const std::string& fetched, const std::string& sample) {
  Tally t;
  std::ifstream in;
  bool full;
  if (!openData(fetched, sample, "NormalizationTest.txt", in, t.source, full)) { t.source = "missing"; return t; }
  const NormalizationForm forms[4] = {NormalizationForm::NFC, NormalizationForm::NFD, NormalizationForm::NFKC,
                                      NormalizationForm::NFKD};
  std::set<uint32_t> listed;  // single code points of Part 1
  bool part1 = false;
  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    ++lineNo;
    if (line.empty() || line[0] == '#') continue;
    if (line[0] == '@') { part1 = line.rfind("@Part1", 0) == 0; continue; }
    std::vector<std::string> f = split(line.substr(0, line.find('#')), ';');
    if (f.size() < 5) continue;
    String c[5];
    std::vector<uint32_t> first;
    for (int k = 0; k < 5; ++k) {
      std::vector<uint32_t> cps = parseCodePoints(f[k]);
      if (k == 0) first = cps;
      c[k] = fromCodePoints(cps);
    }
    if (part1 && first.size() == 1) listed.insert(first[0]);
    auto n = [&](int col, int form) { return normalize(c[col], forms[form]); };
    // Invariants from the header of NormalizationTest.txt (NFC=0, NFD=1, NFKC=2, NFKD=3).
    bool ok = true;
    for (int col : {0, 1, 2}) ok = ok && n(col, 0) == c[1] && n(col, 1) == c[2];
    for (int col : {3, 4}) ok = ok && n(col, 0) == c[3] && n(col, 1) == c[4];
    for (int col = 0; col < 5; ++col) ok = ok && n(col, 2) == c[3] && n(col, 3) == c[4];
    // isNormalized agrees with normalize for every column and form.
    for (int col = 0; col < 5; ++col)
      for (int form = 0; form < 4; ++form) ok = ok && isNormalized(c[col], forms[form]) == (n(col, form) == c[col]);
    ++t.total;
    if (ok) ++t.pass;
    else fail("normalization", lineNo, line.substr(0, 100));
  }
  if (full) {  // "Part 2": every code point not listed in Part 1 is unchanged by all four forms.
    ++t.total;
    bool ok = true;
    for (uint32_t cp = 0; cp <= 0x10FFFF && ok; ++cp) {
      if (isSurrogate(cp) || listed.count(cp)) continue;
      String s = fromCodePoints({cp});
      for (int form = 0; form < 4 && ok; ++form) {
        if (cp >= 0xAC00 && cp <= 0xD7A3 && form % 2 == 1) continue;  // Hangul syllables are listed explicitly
        ok = normalize(s, forms[form]) == s && isNormalized(s, forms[form]);
        if (!ok) fail("normalization", 0, "unlisted code point changed: " + std::to_string(cp));
      }
    }
    if (ok) ++t.pass;
  }
  return t;
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> positional, suites;
  double minPass = -1;
  std::string minPassFile;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--min-pass" && i + 1 < argc) minPass = std::atof(argv[++i]);
    else if (a == "--min-pass-file" && i + 1 < argc) minPassFile = argv[++i];
    else if (a == "--suite" && i + 1 < argc) suites.push_back(argv[++i]);
    else if (a == "--verbose") verbose = true;
    else positional.push_back(a);
  }
  if (positional.size() != 2) {
    std::fprintf(stderr, "usage: unicode_bidi_norm_runner <fetched-dir> <sample-dir> [--min-pass N] [--min-pass-file F] "
                         "[--suite bidi_character|bidi|normalization]... [--verbose]\n");
    return 2;
  }
  std::map<std::string, double> thresholds;
  if (!minPassFile.empty() && !testing::readThresholdFile(minPassFile, thresholds)) {
    std::fprintf(stderr, "cannot read %s\n", minPassFile.c_str());
    return 2;
  }
  auto selected = [&](const char* s) { return suites.empty() || std::find(suites.begin(), suites.end(), s) != suites.end(); };
  int exitCode = 0;
  auto report = [&](const char* name, const Tally& t) {
    std::printf("unicode_bidi_norm-%s: %d/%d (%.2f%%) [%s]\n", name, t.pass, t.total, t.pct(), t.source.c_str());
    double need = minPass;
    if (!minPassFile.empty()) {
      auto it = thresholds.find(name);
      if (it == thresholds.end()) { std::fprintf(stderr, "no threshold for %s in %s\n", name, minPassFile.c_str()); exitCode = 2; return; }
      need = std::max(need, it->second);
    }
    if (t.total == 0 || !testing::meetsThreshold(t.pct(), need)) {
      std::printf("  below threshold %.2f%%\n", need);
      if (exitCode == 0) exitCode = 1;
    }
  };
  if (selected("bidi_character")) report("bidi_character", runBidiCharacterTest(positional[0], positional[1]));
  if (selected("bidi")) report("bidi", runBidiTest(positional[0], positional[1]));
  if (selected("normalization")) report("normalization", runNormalizationTest(positional[0], positional[1]));
  return exitCode;
}

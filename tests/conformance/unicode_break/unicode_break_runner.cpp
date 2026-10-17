// UAX #14 and UAX #29 conformance runner.
//
//   unicode_break_runner <fetched-dir> <sample-dir> [--min-pass N] [--min-pass-file F] [--suite name]... [--verbose]
//
// Suites (each prints "unicode_break-<suite>: <pass>/<total> (<pct>%) [<source>]"):
//   line_break  LineBreakTest.txt: LineBreaker with default options (CSS auto/normal equals UAX #14 for text with
//               no language and no word-break option, so no cases are excluded). A boundary counts as an
//               opportunity when at() is not None.
//   grapheme    GraphemeBreakTest.txt: graphemeBoundaries(), and the random-access functions
//               isGraphemeBoundary / nextGraphemeBoundary / previousGraphemeBoundary at every code unit.
//   word        WordBreakTest.txt: wordBoundaries().
//   sentence    SentenceBreakTest.txt: sentenceBoundaries().
// A file is read from <fetched-dir> (tools/fetch_test_data.py) when present, else from <sample-dir>.
// Each line of a test file is "÷ 0041 × 0042 ÷ # comment": ÷ break, × no break, hex code points between.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "base/string.h"
#include "base/utf.h"
#include "framework/threshold.h"
#include "unicode/line_break.h"
#include "unicode/segmentation.h"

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

struct Case {
  int lineNo = 0;
  std::u16string text;
  std::vector<size_t> boundaries;  // code unit offsets of every ÷, including 0 and text.size()
};

bool parseLine(const std::string& raw, Case& out) {
  std::string line = raw.substr(0, raw.find('#'));
  out.text.clear();
  out.boundaries.clear();
  size_t i = 0;
  bool any = false;
  while (i < line.size()) {
    unsigned char c = static_cast<unsigned char>(line[i]);
    if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
    if (c == 0xC3 && i + 1 < line.size()) {
      unsigned char d = static_cast<unsigned char>(line[i + 1]);
      if (d == 0xB7) { out.boundaries.push_back(out.text.size()); any = true; i += 2; continue; }  // ÷
      if (d == 0x97) { any = true; i += 2; continue; }                                            // ×
    }
    size_t j = i;
    uint32_t cp = 0;
    while (j < line.size() && std::isxdigit(static_cast<unsigned char>(line[j]))) {
      cp = cp * 16 + static_cast<uint32_t>(std::stoi(std::string(1, line[j]), nullptr, 16));
      ++j;
    }
    if (j == i) return false;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.text.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.text.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.text.push_back(static_cast<char16_t>(cp));
    }
    i = j;
  }
  return any && !out.boundaries.empty();
}

std::string show(const std::vector<size_t>& v) {
  std::string s;
  for (size_t x : v) s += std::to_string(x) + " ";
  return s;
}

// Reads <name> from the fetched directory, else the sample directory, and runs `check` on every case.
template <typename Check>
Tally runFile(const std::string& fetchedDir, const std::string& sampleDir, const char* name, const char* suite, Check check) {
  Tally t;
  std::ifstream in(fetchedDir + "/" + name);
  t.source = "fetched";
  if (!in) {
    in.open(sampleDir + "/" + name);
    t.source = "sample";
  }
  if (!in) {
    t.source = "missing";
    return t;
  }
  std::string line;
  Case c;
  int lineNo = 0;
  while (std::getline(in, line)) {
    ++lineNo;
    if (line.empty() || line[0] == '#') continue;
    if (!parseLine(line, c)) continue;
    c.lineNo = lineNo;
    ++t.total;
    std::string why;
    if (check(c, why)) {
      ++t.pass;
    } else if (verbose && failuresShown++ < 40) {
      std::printf("  FAIL %s line %d: %s\n    %s\n", suite, lineNo, why.c_str(), line.c_str());
    }
  }
  return t;
}

bool checkLine(const Case& c, std::string& why) {
  LineBreaker lb{StringView(c.text), LineBreakOptions{}};
  std::vector<size_t> got;  // LB2: no opportunity at the start of text
  for (size_t i = 1; i < c.text.size(); ++i)
    if (lb.at(i) != BreakOpportunity::None) got.push_back(i);
  got.push_back(c.text.size());
  if (got == c.boundaries) return true;
  why = "expected " + show(c.boundaries) + "got " + show(got);
  return false;
}

template <typename Fn>
bool checkBoundaries(const Case& c, Fn fn, std::string& why) {
  std::vector<size_t> got = fn(StringView(c.text));
  if (got == c.boundaries) return true;
  why = "expected " + show(c.boundaries) + "got " + show(got);
  return false;
}

bool checkGrapheme(const Case& c, std::string& why) {
  if (!checkBoundaries(c, graphemeBoundaries, why)) return false;
  StringView v(c.text);
  const std::vector<size_t>& exp = c.boundaries;
  for (size_t i = 0; i <= c.text.size(); ++i) {
    bool isB = std::binary_search(exp.begin(), exp.end(), i);
    if (isGraphemeBoundary(v, i) != isB) { why = "isGraphemeBoundary(" + std::to_string(i) + ")"; return false; }
    if (i < c.text.size()) {
      size_t next = *std::upper_bound(exp.begin(), exp.end(), i);
      if (nextGraphemeBoundary(v, i) != next) { why = "nextGraphemeBoundary(" + std::to_string(i) + ")"; return false; }
    }
    if (i > 0) {
      size_t prev = *(std::lower_bound(exp.begin(), exp.end(), i) - 1);
      if (previousGraphemeBoundary(v, i) != prev) { why = "previousGraphemeBoundary(" + std::to_string(i) + ")"; return false; }
    }
  }
  return true;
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
    std::fprintf(stderr, "usage: unicode_break_runner <fetched-dir> <sample-dir> [--min-pass N] [--min-pass-file F] "
                         "[--suite line_break|grapheme|word|sentence]... [--verbose]\n");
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
    std::printf("unicode_break-%s: %d/%d (%.2f%%) [%s]\n", name, t.pass, t.total, t.pct(), t.source.c_str());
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
  const std::string &fetched = positional[0], &sample = positional[1];
  if (selected("line_break")) report("line_break", runFile(fetched, sample, "LineBreakTest.txt", "line_break", checkLine));
  if (selected("grapheme")) report("grapheme", runFile(fetched, sample, "GraphemeBreakTest.txt", "grapheme", checkGrapheme));
  if (selected("word"))
    report("word", runFile(fetched, sample, "WordBreakTest.txt", "word", [](const Case& c, std::string& why) {
      return checkBoundaries(c, wordBoundaries, why);
    }));
  if (selected("sentence"))
    report("sentence", runFile(fetched, sample, "SentenceBreakTest.txt", "sentence", [](const Case& c, std::string& why) {
      return checkBoundaries(c, sentenceBoundaries, why);
    }));
  return exitCode;
}

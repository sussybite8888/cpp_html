// Threshold files for conformance runners and page corpora (header-only).
//
// tests/conformance/<suite>/threshold.txt holds one line per sub-suite key:
//
//     # comment
//     tokenizer >= 71.5          (percent passing, 0-100, as printed by the runner)
//
// Runners accept `--min-pass-file <file>` and look up their own key (for example
// html5lib_runner uses "tokenizer" and "tree"; url_runner "urltestdata", "setters",
// "toascii", "idna"). `--min-pass N` (percent) may be given as well; the larger
// bound applies. Owning packages raise a threshold to their achieved floor, rounded
// down, so later packages cannot regress it. A missing file or key is a usage
// error (exit 2), never a silent pass.
//
// Page corpora use the same line syntax in tests/pages/<area>/threshold.txt, but
// with fractions (layout_pages >= 0.80); tools/run_pages.py reads those.
#pragma once

#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <string>

namespace web::testing {

// Parses "key >= value" lines ('#' starts a comment, blank lines ignored). Returns
// false when the file cannot be opened. `[glob]` section lines are skipped here
// (they apply to page corpora only).
inline bool readThresholdFile(const std::string& path, std::map<std::string, double>& out) {
  std::ifstream in(path);
  if (!in) return false;
  std::string line;
  while (std::getline(in, line)) {
    size_t hash = line.find('#');
    if (hash != std::string::npos) line.erase(hash);
    size_t b = line.find_first_not_of(" \t\r");
    if (b == std::string::npos) continue;
    line = line.substr(b);
    if (line[0] == '[') continue;
    size_t op = line.find(">=");
    if (op == std::string::npos) continue;
    std::string key = line.substr(0, op);
    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
    out[key] = std::atof(line.c_str() + op + 2);
  }
  return true;
}

// The threshold for `key`, or nullopt when the file or key is missing.
inline std::optional<double> readThreshold(const std::string& path, const std::string& key) {
  std::map<std::string, double> values;
  if (!readThresholdFile(path, values)) return std::nullopt;
  auto it = values.find(key);
  if (it == values.end()) return std::nullopt;
  return it->second;
}

// True when `pct` (0-100) meets `minPass` (negative = no requirement).
inline bool meetsThreshold(double pct, double minPass) { return minPass < 0 || pct + 1e-9 >= minPass; }

}  // namespace web::testing

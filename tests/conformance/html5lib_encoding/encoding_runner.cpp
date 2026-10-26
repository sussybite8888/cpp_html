// html5lib-tests encoding runner.
//
//   html5lib_encoding_runner <dir> [--min-pass N] [--min-pass-file F] [--verbose]
//
// Each .dat test ("#data" bytes, "#encoding" label) is parsed by
// HTMLDocumentParser from bytes without a transport encoding (scripting
// disabled) and passes when the document's final encoding is the expected
// one, as html5lib's own harness checks the parser's document encoding.
// Tests up to 1024 bytes also report the prescan alone (informational). The
// scripted/ subdirectory needs script execution (document.write) and is not
// run. Prints "html5lib-encoding: <pass>/<total> (<pct>%)"; exits 1 below the
// "encoding" floor of --min-pass-file, 2 on usage errors.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "base/file.h"
#include "dom/document.h"
#include "framework/threshold.h"
#include "html/parser/html_parser.h"

using namespace web;
using namespace web::html;

namespace {

struct EncodingTest {
  std::string data, label;
};

// "#data\n" bytes "\n#encoding\n" label "\n" (bytes may be in any encoding).
std::vector<EncodingTest> parseTests(const std::string& text) {
  std::vector<EncodingTest> tests;
  size_t pos = 0;
  while ((pos = text.find("#data\n", pos)) != std::string::npos) {
    size_t start = pos + 6;
    size_t enc = text.find("\n#encoding\n", start - 1);
    if (enc == std::string::npos) break;
    EncodingTest t;
    t.data = enc >= start ? text.substr(start, enc - start) : std::string();
    size_t labelStart = enc + 11;
    size_t labelEnd = text.find('\n', labelStart);
    t.label = text.substr(labelStart, labelEnd == std::string::npos ? std::string::npos : labelEnd - labelStart);
    tests.push_back(std::move(t));
    pos = labelEnd == std::string::npos ? text.size() : labelEnd;
  }
  return tests;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: html5lib_encoding_runner <dir> [--min-pass N] [--min-pass-file F] [--verbose]\n");
    return 2;
  }
  std::string dir = argv[1];
  double minPass = -1;
  bool verbose = false;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) {
      minPass = std::atof(argv[++i]);
    } else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) {
      auto floor = testing::readThreshold(argv[++i], "encoding");
      if (!floor) {
        std::fprintf(stderr, "%s: no \"encoding >= N\" line\n", argv[i]);
        return 2;
      }
      if (*floor > minPass) minPass = *floor;
    } else if (!std::strcmp(argv[i], "--verbose")) {
      verbose = true;
    } else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  int pass = 0, total = 0, prescanPass = 0, prescanTotal = 0;
  for (const std::string& file : listDirectory(dir)) {
    if (pathExtension(file) != "dat") continue;
    auto bytes = readFile(file);
    if (!bytes) continue;
    std::string text(bytes->begin(), bytes->end());
    for (const EncodingTest& test : parseTests(text)) {
      auto expected = encoding::encodingForLabel(std::string_view(test.label));
      if (!expected) {
        std::fprintf(stderr, "%s: unknown expected label %s\n", file.c_str(), test.label.c_str());
        continue;
      }
      ++total;
      dom::Document::Init init;
      init.url = url::URL::parse(std::string_view("about:blank"));
      init.inertScripting = true;
      RefPtr<dom::Document> doc = dom::Document::create(init);
      HTMLDocumentParser::Options options;
      options.scriptingEnabled = false;
      encoding::EncodingId actual;
      {
        HTMLDocumentParser parser(*doc, options);
        parser.appendBytes(ByteSpan(reinterpret_cast<const uint8_t*>(test.data.data()), test.data.size()));
        parser.finish();
        actual = parser.encoding();
      }
      bool ok = actual == *expected;
      if (ok) ++pass;
      else if (verbose)
        std::printf("FAIL %s: expected %s, got %s\n--- data\n%s\n", file.c_str(), encoding::encodingName(*expected),
                    encoding::encodingName(actual), test.data.substr(0, 300).c_str());
      if (test.data.size() <= 1024) {
        ++prescanTotal;
        SniffedEncoding s = sniffEncoding(ByteSpan(reinterpret_cast<const uint8_t*>(test.data.data()), test.data.size()), std::nullopt, true);
        if (s.encoding == *expected) ++prescanPass;
      }
    }
  }
  double pct = total ? 100.0 * pass / total : 0;
  std::printf("html5lib-encoding: %d/%d (%.2f%%)\n", pass, total, pct);
  std::printf("  prescan alone (tests up to 1024 bytes): %d/%d\n", prescanPass, prescanTotal);
  return testing::meetsThreshold(pct, minPass) ? 0 : 1;
}

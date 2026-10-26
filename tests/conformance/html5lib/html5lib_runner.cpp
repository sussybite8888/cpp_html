// html5lib-tests conformance runner.
//
//   html5lib_runner tokenizer <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr] [--errors]
//   html5lib_runner tree <dir>      [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]
//                                   [--chrome-overrides F] [--fuzz]
//
// Tokenizer tests (JSON, tokenizer/README.md): every test runs once per
// initial state with its lastStartTag; tokens are compared in UTF-16 with
// adjacent character tokens coalesced (doubleEscaped strings are unescaped a
// second time, lone surrogates included). xmlViolation.test is skipped: it
// tests the "coercing an HTML DOM into an infoset" mode, not HTML parsing.
// --errors also reports how many tests produce exactly the expected parse
// error codes (informational).
//
// Tree-construction tests (.dat, tree-construction/README.md): a test without
// #script-on/#script-off runs twice (scripting flag on and off). Documents
// are parsed with parseDocument(), fragments with parseFragment() and the
// #document-fragment context (HTML, "svg x" or "math x"). The output is
// compared with dumpTreeForTests(). The scripted/ subdirectory needs script
// execution and is not run. --chrome-overrides names the probe capture
// (tests/probes/html-parser/parser.chrome.json, keys "tree:...") with
// Chrome's tree for the tests whose html5lib expectation predates the
// current standard or differs from Chrome (customizable <select>,
// processing instructions, foreign-content breakout in fragments,
// <menuitem>): those compare against Chrome (listed in threshold.txt). Both
// rates are printed; the threshold applies to the first.
// --fuzz adds a robustness sweep over the test inputs: every truncation,
// mutations, and chunked streaming (characters and UTF-8 bytes) that must
// produce the same tree as a single append.
//
// Prints "<suite>: <pass>/<total> (<pct>%)" and exits 1 if below --min-pass or
// below the entry for the mode ("tokenizer" / "tree") in --min-pass-file
// (tests/conformance/html5lib/threshold.txt; format in framework/threshold.h).
// Exit 2: usage error (including a threshold file without the mode's key).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/string_utils.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/threshold.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"

using namespace web;
using namespace web::html;

namespace {

struct Options {
  std::string mode, dir, filter, overrides;
  double minPass = -1;
  std::string minPassFile;
  bool verbose = false, errors = false, fuzz = false;
};

// --- tokenizer tests ---------------------------------------------------------------------------

// Second round of unescaping for doubleEscaped tests: \uHHHH -> one UTF-16 unit.
std::u16string unescapeTwice(const std::string& utf8) {
  std::u16string s = utf8ToUtf16(utf8), out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 5 < s.size() && s[i + 1] == 'u') {
      uint32_t v = 0;
      bool ok = true;
      for (size_t k = 2; k < 6 && ok; ++k) {
        if (!isASCIIHexDigit(s[i + k]))
          ok = false;
        else
          v = v * 16 + static_cast<uint32_t>(hexDigitValue(s[i + k]));
      }
      if (ok) {
        out.push_back(static_cast<char16_t>(v));
        i += 5;
        continue;
      }
    }
    out.push_back(s[i]);
  }
  return out;
}

struct Tok {
  std::string type;
  std::u16string a, b, c;  // name/data, public id / data, system id
  bool aNull = false, bNull = false, cNull = false;
  bool flag = false;  // DOCTYPE correctness / self-closing
  std::map<std::u16string, std::u16string> attrs;
  bool operator==(const Tok& o) const {
    return type == o.type && a == o.a && b == o.b && c == o.c && aNull == o.aNull && bNull == o.bNull && cNull == o.cNull &&
           flag == o.flag && attrs == o.attrs;
  }
};

std::string show(const std::vector<Tok>& toks) {
  std::string s = "[";
  for (const Tok& t : toks) {
    s += "[" + t.type;
    for (const std::u16string* v : {&t.a, &t.b, &t.c}) {
      if (v->empty()) continue;
      s += ",\"";
      for (char16_t ch : *v) {
        if (ch < 0x20 || ch >= 0x7F) {
          char buf[12];
          std::snprintf(buf, sizeof buf, "\\u%04X", static_cast<unsigned>(ch));
          s += buf;
        } else {
          s.push_back(static_cast<char>(ch));
        }
      }
      s += "\"";
    }
    for (const auto& [k, v] : t.attrs) s += "," + utf16ToUtf8(k) + "=" + utf16ToUtf8(v);
    if (t.flag) s += ",true";
    s += "]";
  }
  return s + "]";
}

std::vector<Tok> expectedTokens(const JsonValue& output, bool doubleEscaped) {
  auto str = [&](const JsonValue& v) { return doubleEscaped ? unescapeTwice(v.asString()) : utf8ToUtf16(v.asString()); };
  std::vector<Tok> out;
  for (const JsonValue& t : output.asArray()) {
    if (!t.isArray() || t.size() == 0) continue;
    Tok k;
    k.type = t[0].asString();
    if (k.type == "DOCTYPE") {
      k.aNull = t[1].isNull();
      if (!k.aNull) k.a = str(t[1]);
      k.bNull = t[2].isNull();
      if (!k.bNull) k.b = str(t[2]);
      k.cNull = t[3].isNull();
      if (!k.cNull) k.c = str(t[3]);
      k.flag = t[4].asBool(false);
    } else if (k.type == "StartTag") {
      k.a = str(t[1]);
      for (const auto& [name, value] : t[2].asObject()) k.attrs[doubleEscaped ? unescapeTwice(name) : utf8ToUtf16(name)] = str(value);
      k.flag = t.size() > 3 && t[3].asBool(false);
    } else if (k.type == "EndTag" || k.type == "Comment" || k.type == "Character") {
      k.a = str(t[1]);
    } else if (k.type == "ProcessingInstruction") {
      k.a = str(t[1]);
      k.b = str(t[2]);
    }
    if (k.type == "Character" && !out.empty() && out.back().type == "Character") {
      out.back().a += k.a;
      continue;
    }
    out.push_back(std::move(k));
  }
  return out;
}

TokenizerState stateFromName(const std::string& name) {
  if (name == "RCDATA state") return TokenizerState::RCDATA;
  if (name == "RAWTEXT state") return TokenizerState::RAWTEXT;
  if (name == "Script data state") return TokenizerState::ScriptData;
  if (name == "PLAINTEXT state") return TokenizerState::PLAINTEXT;
  if (name == "CDATA section state") return TokenizerState::CDATASection;
  return TokenizerState::Data;
}

int runTokenizer(const Options& opts) {
  int pass = 0, total = 0, errorTests = 0, errorPass = 0;
  for (const std::string& file : listDirectory(opts.dir)) {
    if (pathExtension(file) != "test") continue;
    auto text = readTextFile(file);
    if (!text) continue;
    std::string err;
    auto json = JsonValue::parse(*text, &err);
    if (!json) {
      std::fprintf(stderr, "%s: %s\n", file.c_str(), err.c_str());
      continue;
    }
    if (!json->get("tests").isArray()) continue;  // xmlViolationTests
    for (const JsonValue& test : json->get("tests").asArray()) {
      std::string description = test.get("description").asString();
      if (!opts.filter.empty() && description.find(opts.filter) == std::string::npos) continue;
      bool doubleEscaped = test.get("doubleEscaped").asBool(false);
      std::u16string input = doubleEscaped ? unescapeTwice(test.get("input").asString()) : utf8ToUtf16(test.get("input").asString());
      std::vector<std::string> states;
      if (test.get("initialStates").isArray())
        for (const JsonValue& s : test.get("initialStates").asArray()) states.push_back(s.asString());
      if (states.empty()) states.push_back("Data state");
      std::vector<Tok> expected = expectedTokens(test.get("output"), doubleEscaped);
      for (const std::string& stateName : states) {
        ++total;
        InputStream stream;
        stream.append(input);
        stream.markEndOfFile();
        Tokenizer tokenizer(stream);
        tokenizer.setReportErrors(opts.errors);
        tokenizer.setState(stateFromName(stateName));
        if (test.has("lastStartTag")) tokenizer.setLastStartTagName(String::fromUtf8(test.get("lastStartTag").asString()));
        std::vector<Tok> actual;
        for (int guard = 0; guard < 1000000; ++guard) {
          Token t = tokenizer.next();
          if (t.type == Token::Type::EndOfFile || t.type == Token::Type::NeedMoreInput) break;
          Tok k;
          switch (t.type) {
            case Token::Type::DOCTYPE:
              k.type = "DOCTYPE";
              k.aNull = t.name.isNull();
              k.a = t.name.toU16();
              k.bNull = t.publicIdMissing;
              k.b = t.publicId.toU16();
              k.cNull = t.systemIdMissing;
              k.c = t.systemId.toU16();
              k.flag = !t.forceQuirks;
              break;
            case Token::Type::StartTag:
              k.type = "StartTag";
              k.a = t.name.toU16();
              for (const TokenAttribute& a : t.attributes) k.attrs.emplace(a.name.toU16(), a.value.toU16());
              k.flag = t.selfClosing;
              break;
            case Token::Type::EndTag:
              k.type = "EndTag";
              k.a = t.name.toU16();
              break;
            case Token::Type::Comment:
              k.type = "Comment";
              k.a = t.name.toU16();
              break;
            case Token::Type::ProcessingInstruction:
              k.type = "ProcessingInstruction";
              k.a = t.name.toU16();
              k.b = t.data.toU16();
              break;
            case Token::Type::Character:
              k.type = "Character";
              k.a = t.characters.toU16();
              if (!actual.empty() && actual.back().type == "Character") {
                actual.back().a += k.a;
                continue;
              }
              break;
            default:
              continue;
          }
          actual.push_back(std::move(k));
        }
        bool ok = actual == expected;
        if (ok) ++pass;
        else if (opts.verbose)
          std::printf("FAIL [%s] %s\n  expected %s\n  actual   %s\n", stateName.c_str(), description.c_str(), show(expected).c_str(),
                      show(actual).c_str());
        if (opts.errors && test.has("errors")) {
          ++errorTests;
          std::vector<std::string> want, got;
          for (const JsonValue& e : test.get("errors").asArray()) want.push_back(e.get("code").asString());
          for (const ParseError& e : tokenizer.errors()) got.push_back(e.code);
          std::sort(want.begin(), want.end());
          std::sort(got.begin(), got.end());
          if (want == got) ++errorPass;
          else if (opts.verbose) {
            std::string w, g;
            for (auto& s : want) w += s + " ";
            for (auto& s : got) g += s + " ";
            std::printf("ERRORS [%s] %s\n  expected %s\n  actual   %s\n", stateName.c_str(), description.c_str(), w.c_str(), g.c_str());
          }
        }
      }
    }
  }
  double pct = total ? 100.0 * pass / total : 0;
  std::printf("html5lib-tokenizer: %d/%d (%.2f%%)\n", pass, total, pct);
  if (opts.errors) std::printf("  parse error codes exactly as expected: %d/%d tests\n", errorPass, errorTests);
  return testing::meetsThreshold(pct, opts.minPass) ? 0 : 1;
}

// --- tree-construction tests ------------------------------------------------------------------

struct TreeTest {
  std::string file;
  int index = 0;
  std::string data, document, fragment;
  bool hasFragment = false;
  int scripting = -1;  // -1 both, 0 off, 1 on
};

// Parses a .dat file exactly as tree-construction/README.md describes.
std::vector<TreeTest> parseDatFile(const std::string& file, const std::string& text) {
  std::vector<TreeTest> tests;
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t nl = text.find('\n', start);
    lines.push_back(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  enum class Section { None, Data, Errors, Fragment, Document } section = Section::None;
  std::vector<std::string> data, document;
  TreeTest* cur = nullptr;
  auto finish = [&] {
    if (!cur) return;
    std::string d;
    for (size_t i = 0; i < data.size(); ++i) d += (i ? "\n" : "") + data[i];
    cur->data = d;
    while (!document.empty() && document.back().empty()) document.pop_back();
    std::string doc;
    for (const std::string& l : document) doc += l + "\n";
    cur->document = doc;
    data.clear();
    document.clear();
  };
  for (const std::string& line : lines) {
    if (line == "#data") {
      finish();
      tests.emplace_back();
      cur = &tests.back();
      cur->file = file;
      cur->index = static_cast<int>(tests.size()) - 1;
      section = Section::Data;
      continue;
    }
    if (!cur) continue;
    if (line == "#errors" || line == "#new-errors") {
      section = Section::Errors;
    } else if (line == "#document-fragment") {
      section = Section::Fragment;
    } else if (line == "#script-on") {
      cur->scripting = 1;
    } else if (line == "#script-off") {
      cur->scripting = 0;
    } else if (line == "#document") {
      section = Section::Document;
    } else if (section == Section::Data) {
      data.push_back(line);
    } else if (section == Section::Fragment) {
      cur->fragment = line;
      cur->hasFragment = true;
      section = Section::None;
    } else if (section == Section::Document) {
      document.push_back(line);
    }
  }
  finish();
  return tests;
}

RefPtr<dom::Element> makeContext(dom::Document& doc, const std::string& spec) {
  AtomicString ns = ns_names::kHTML;
  std::string name = spec;
  if (spec.rfind("svg ", 0) == 0) {
    ns = ns_names::kSVG;
    name = spec.substr(4);
  } else if (spec.rfind("math ", 0) == 0) {
    ns = ns_names::kMathML;
    name = spec.substr(5);
  }
  return doc.createElement(dom::QualifiedName(AtomicString::null(), AtomicString::fromUtf8(name), ns), false);
}

String parseAndDump(const std::string& data, const std::string* fragment, bool scripting) {
  String input = String::fromUtf8(data);
  url::URL about = url::URL::parse(std::string_view("about:blank"));
  if (fragment) {
    RefPtr<dom::Document> doc = dom::Document::createHTML(about);
    RefPtr<dom::Element> context = makeContext(*doc, *fragment);
    FragmentParseOptions options;
    options.scriptingFlag = scripting;
    RefPtr<dom::DocumentFragment> result = parseFragment(*context, input.view(), options);
    return dumpTreeForTests(*result);
  }
  dom::Document::Init init;
  init.url = about;
  init.inertScripting = true;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  DocumentParseOptions options;
  options.scriptingFlag = scripting;
  parseDocument(*doc, input.view(), options);
  return dumpTreeForTests(*doc);
}

struct Override {
  std::string data, dump;
};

// The probe capture (tests/probes/html-parser/parser.chrome.json): keys
// "tree:<file>#<index>#data" (the test input) and "tree:<file>#<index>#on|off"
// (Chrome's tree with the scripting flag on/off).
std::map<std::string, Override> loadOverrides(const std::string& path) {
  std::map<std::string, Override> out;
  if (path.empty()) return out;
  auto text = readTextFile(path);
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  if (!json || !json->isObject()) {
    std::fprintf(stderr, "cannot read the Chrome captures in %s\n", path.c_str());
    return out;
  }
  std::map<std::string, std::string> data;
  for (const auto& [key, value] : json->asObject()) {
    if (key.rfind("tree:", 0) != 0) continue;
    size_t hash = key.rfind('#');
    std::string id = key.substr(5, hash - 5), kind = key.substr(hash + 1);
    if (kind == "data")
      data[id] = value.asString();
    else
      out[id + "#" + kind].dump = value.asString() + "\n";
  }
  for (auto& [key, o] : out) o.data = data[key.substr(0, key.rfind('#'))];
  return out;
}

int runFuzz(const std::vector<TreeTest>& tests);

int runTree(const Options& opts) {
  registerHTMLElements();
  std::map<std::string, Override> overrides = loadOverrides(opts.overrides);
  int pass = 0, total = 0, rawPass = 0, overridden = 0;
  std::vector<TreeTest> all;
  for (const std::string& path : listDirectory(opts.dir)) {
    if (pathExtension(path) != "dat") continue;
    auto text = readTextFile(path);
    if (!text) continue;
    std::string file = path.substr(path.find_last_of('/') + 1);
    std::vector<TreeTest> tests = parseDatFile(file, *text);
    for (const TreeTest& test : tests) {
      all.push_back(test);
      if (!opts.filter.empty() && test.data.find(opts.filter) == std::string::npos && file.find(opts.filter) == std::string::npos) continue;
      for (int scripting : {1, 0}) {
        if (test.scripting != -1 && test.scripting != scripting) continue;
        ++total;
        String actual = parseAndDump(test.data, test.hasFragment ? &test.fragment : nullptr, scripting == 1);
        String expected = String::fromUtf8(test.document);
        bool rawOk = actual == expected;
        if (rawOk) ++rawPass;
        auto it = overrides.find(file + "#" + std::to_string(test.index) + "#" + (scripting ? "on" : "off"));
        bool ok = rawOk;
        if (it != overrides.end() && it->second.data == test.data) {
          ++overridden;
          expected = String::fromUtf8(it->second.dump);
          ok = actual == expected;
        }
        if (ok) ++pass;
        else if (opts.verbose)
          std::printf("FAIL %s #%d (scripting %s)%s%s\n--- input\n%s\n--- expected\n%s--- actual\n%s\n", file.c_str(), test.index,
                      scripting ? "on" : "off", test.hasFragment ? " fragment " : "", test.hasFragment ? test.fragment.c_str() : "",
                      test.data.c_str(), expected.toUtf8().c_str(), actual.toUtf8().c_str());
      }
    }
  }
  double pct = total ? 100.0 * pass / total : 0;
  std::printf("html5lib-tree-construction: %d/%d (%.2f%%)\n", pass, total, pct);
  std::printf("  against html5lib expectations only: %d/%d (%.2f%%); %d runs compared with Chrome captures\n", rawPass, total,
              total ? 100.0 * rawPass / total : 0, overridden);
  int rc = testing::meetsThreshold(pct, opts.minPass) ? 0 : 1;
  if (opts.fuzz && runFuzz(all) != 0) rc = 1;
  return rc;
}

// --- robustness sweep ----------------------------------------------------------------------------

uint32_t nextRandom(uint32_t& state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

String parseStreamed(const std::u16string& input, const std::vector<size_t>& cuts, bool bytes) {
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("about:blank"));
  init.inertScripting = true;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  HTMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  options.scriptingFlag = false;
  if (bytes) options.transportEncoding = encoding::EncodingId::Utf8;
  HTMLDocumentParser parser(*doc, options);
  std::string utf8 = bytes ? utf16ToUtf8(input) : std::string();
  size_t size = bytes ? utf8.size() : input.size();
  size_t at = 0;
  for (size_t cut : cuts) {
    cut = std::min(cut, size);
    if (cut <= at) continue;
    if (bytes)
      parser.appendBytes(ByteSpan(reinterpret_cast<const uint8_t*>(utf8.data()) + at, cut - at));
    else
      parser.append(StringView(input).substr(at, cut - at));
    at = cut;
  }
  if (at < size) {
    if (bytes)
      parser.appendBytes(ByteSpan(reinterpret_cast<const uint8_t*>(utf8.data()) + at, size - at));
    else
      parser.append(StringView(input).substr(at));
  }
  parser.finish();
  return dumpTreeForTests(*doc);
}

int runFuzz(const std::vector<TreeTest>& tests) {
  size_t parses = 0, mismatches = 0;
  uint32_t seed = 0x2545F491;
  static const char16_t kNoise[] = {u'<', u'>', u'&', u'/', u'!', u'-', u'?', u'"', u'\'', u'=', u'\0', u'\r', u'\n', u' ',
                                    u'[', u']', 0xD800, 0xDC00, 0xFFFF, u'a', u'#', u';', u'x'};
  const char* kContexts[] = {"body", "table", "tr", "select", "template", "svg path", "math mi", "math annotation-xml", "title", "script"};
  for (const TreeTest& test : tests) {
    std::u16string input = utf8ToUtf16(test.data);
    std::string fragment = test.hasFragment ? test.fragment : kContexts[nextRandom(seed) % 10];
    // 1. Every truncation, as a document and as a fragment.
    for (size_t len = 0; len <= input.size(); ++len) {
      std::string prefix = utf16ToUtf8(StringView(input).substr(0, len));
      parseAndDump(prefix, nullptr, len % 2 == 0);
      parseAndDump(prefix, &fragment, len % 2 == 1);
      parses += 2;
    }
    // 2. Mutations: noise characters inserted or substituted.
    for (int round = 0; round < 4 && !input.empty(); ++round) {
      std::u16string mutated = input;
      for (int k = 0; k < 3; ++k) {
        size_t pos = nextRandom(seed) % (mutated.size() + 1);
        char16_t c = kNoise[nextRandom(seed) % (sizeof kNoise / sizeof kNoise[0])];
        if (nextRandom(seed) & 1 || pos == mutated.size())
          mutated.insert(mutated.begin() + static_cast<long>(pos), c);
        else
          mutated[pos] = c;
      }
      std::string m = utf16ToUtf8(mutated);
      parseAndDump(m, nullptr, round & 1);
      parseAndDump(m, &fragment, round & 1);
      parses += 2;
    }
    // 3. Chunked streaming must equal one append (resumable tokenizer).
    String whole = parseStreamed(input, {}, false);
    std::vector<size_t> positions;
    if (input.size() <= 48) {
      for (size_t i = 1; i < input.size(); ++i) positions.push_back(i);
    } else {
      for (int i = 0; i < 12; ++i) positions.push_back(1 + nextRandom(seed) % (input.size() - 1));
    }
    for (size_t cut : positions) {
      ++parses;
      if (parseStreamed(input, {cut}, false) != whole) {
        if (++mismatches <= 10)
          std::printf("STREAMING MISMATCH %s #%d split at %zu\n%s\n", test.file.c_str(), test.index, cut, test.data.c_str());
      }
    }
    // One character per chunk.
    std::vector<size_t> every;
    for (size_t i = 1; i < input.size(); ++i) every.push_back(i);
    ++parses;
    if (parseStreamed(input, every, false) != whole && ++mismatches <= 10)
      std::printf("STREAMING MISMATCH %s #%d one character per chunk\n%s\n", test.file.c_str(), test.index, test.data.c_str());
    // UTF-8 bytes split inside multi-byte sequences.
    String wholeBytes = parseStreamed(input, {}, true);
    std::string utf8 = utf16ToUtf8(input);
    for (int i = 0; i < 4 && utf8.size() > 1; ++i) {
      size_t cut = 1 + nextRandom(seed) % (utf8.size() - 1);
      ++parses;
      if (parseStreamed(input, {cut}, true) != wholeBytes && ++mismatches <= 10)
        std::printf("BYTE STREAMING MISMATCH %s #%d split at byte %zu\n%s\n", test.file.c_str(), test.index, cut, test.data.c_str());
    }
  }
  // Hostile shapes (kept small; DOM depth and stack growth stay bounded).
  std::vector<std::string> hostile = {std::string(20000, '<') + "div>", [] {
                                        std::string s;
                                        for (int i = 0; i < 3000; ++i) s += "<div>";
                                        return s;
                                      }(),
                                      [] {
                                        std::string s;
                                        for (int i = 0; i < 2000; ++i) s += "<b><i><a><p>";
                                        return s + "x</a></b>";
                                      }(),
                                      [] {
                                        std::string s = "<table>";
                                        for (int i = 0; i < 2000; ++i) s += "<tr><td><table>";
                                        return s;
                                      }(),
                                      [] {
                                        std::string s;
                                        for (int i = 0; i < 2000; ++i) s += "<svg><foreignObject><math><mi>";
                                        return s + "</svg>";
                                      }(),
                                      [] {
                                        std::string s;
                                        for (int i = 0; i < 3000; ++i) s += "<template>";
                                        return s;
                                      }(),
                                      [] {
                                        std::string s = "<x";
                                        for (int i = 0; i < 5000; ++i) s += " a" + std::to_string(i) + "=1 a0=2";
                                        return s + ">";
                                      }(),
                                      [] {  // the adoption agency next to the top of a deep stack
                                        std::string s;
                                        for (int i = 0; i < 3000; ++i) s += "<div>";
                                        for (int i = 0; i < 3000; ++i) s += "<b><div></b>";
                                        return s;
                                      }(),
                                      [] {  // reconstruction of distinct formatting elements (bounded)
                                        std::string s;
                                        for (int i = 0; i < 2000; ++i) s += "<div><b a=" + std::to_string(i) + ">x</div>";
                                        return s;
                                      }(),
                                      std::string(40000, '&') + "amp;"};
  for (const std::string& h : hostile) {
    std::string ctx = "body";
    parseAndDump(h, nullptr, false);
    parseAndDump(h, &ctx, true);
    parses += 2;
  }
  std::printf("html5lib-fuzz: %zu parses of truncated, mutated and streamed inputs, %zu streaming mismatches, no crash\n", parses,
              mismatches);
  return mismatches ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage: html5lib_runner tokenizer|tree <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr] [--errors]"
                 " [--chrome-overrides F] [--fuzz]\n");
    return 2;
  }
  Options opts;
  opts.mode = argv[1];
  opts.dir = argv[2];
  for (int i = 3; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) opts.minPass = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) opts.minPassFile = argv[++i];
    else if (!std::strcmp(argv[i], "--verbose")) opts.verbose = true;
    else if (!std::strcmp(argv[i], "--errors")) opts.errors = true;
    else if (!std::strcmp(argv[i], "--fuzz")) opts.fuzz = true;
    else if (!std::strcmp(argv[i], "--filter") && i + 1 < argc) opts.filter = argv[++i];
    else if (!std::strcmp(argv[i], "--chrome-overrides") && i + 1 < argc) opts.overrides = argv[++i];
    else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  if (opts.mode != "tokenizer" && opts.mode != "tree") {
    std::fprintf(stderr, "unknown mode %s\n", opts.mode.c_str());
    return 2;
  }
  if (!opts.minPassFile.empty()) {
    // The threshold file sets the floor; an explicit --min-pass can only raise it.
    auto floor = testing::readThreshold(opts.minPassFile, opts.mode);
    if (!floor) {
      std::fprintf(stderr, "%s: no \"%s >= N\" line\n", opts.minPassFile.c_str(), opts.mode.c_str());
      return 2;
    }
    if (*floor > opts.minPass) opts.minPass = *floor;
  }
  return opts.mode == "tokenizer" ? runTokenizer(opts) : runTree(opts);
}

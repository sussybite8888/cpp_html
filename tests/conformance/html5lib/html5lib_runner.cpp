// html5lib-tests conformance runner.
//
//   html5lib_runner tokenizer <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]
//   html5lib_runner tree <dir>      [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]
//
// Tokenizer tests (JSON): runs the tokenizer from each initialState with the
// given lastStartTag, coalesces adjacent Character tokens, and compares the
// token list (with doubleEscaped decoding). Tree-construction tests (.dat):
// parses #data (optionally as a fragment with #document-fragment context,
// honouring #script-on/#script-off) and compares dumpTreeForTests output.
// Prints "<suite>: <pass>/<total> (<pct>%)" and exits 1 if below --min-pass or
// below the entry for the mode ("tokenizer" / "tree") in --min-pass-file
// (tests/conformance/html5lib/threshold.txt; format in framework/threshold.h).
// Exit 2: usage error (including a threshold file without the mode's key).
#include <cstdio>
#include <cstring>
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
  std::string mode, dir, filter;
  double minPass = -1;
  std::string minPassFile;
  bool verbose = false;
};

String decodeDoubleEscaped(const std::string& s) {
  // JSON strings in doubleEscaped tests contain literal "\uXXXX" sequences.
  std::string unescaped = "\"" + s + "\"";
  auto v = JsonValue::parse(unescaped);
  return v ? String::fromUtf8(v->asString()) : String::fromUtf8(s);
}

TokenizerState stateFromName(const std::string& name) {
  if (name == "RCDATA state") return TokenizerState::RCDATA;
  if (name == "RAWTEXT state") return TokenizerState::RAWTEXT;
  if (name == "Script data state") return TokenizerState::ScriptData;
  if (name == "PLAINTEXT state") return TokenizerState::PLAINTEXT;
  if (name == "CDATA section state") return TokenizerState::CDATASection;
  return TokenizerState::Data;
}

JsonValue tokenToJson(const Token& t) {
  JsonValue arr = JsonValue::array();
  switch (t.type) {
    case Token::Type::DOCTYPE:
      arr.push("DOCTYPE");
      arr.push(t.name.isNull() ? JsonValue() : JsonValue(t.name.toUtf8()));
      arr.push(t.publicIdMissing ? JsonValue() : JsonValue(t.publicId.toUtf8()));
      arr.push(t.systemIdMissing ? JsonValue() : JsonValue(t.systemId.toUtf8()));
      arr.push(!t.forceQuirks);
      break;
    case Token::Type::StartTag: {
      arr.push("StartTag");
      arr.push(t.name.toUtf8());
      JsonValue attrs = JsonValue::object();
      for (const TokenAttribute& a : t.attributes) attrs.set(a.name.toUtf8(), a.value.toUtf8());
      arr.push(attrs);
      if (t.selfClosing) arr.push(true);
      break;
    }
    case Token::Type::EndTag:
      arr.push("EndTag");
      arr.push(t.name.toUtf8());
      break;
    case Token::Type::Comment:
      arr.push("Comment");
      arr.push(t.name.toUtf8());
      break;
    case Token::Type::Character:
      arr.push("Character");
      arr.push(t.characters.toUtf8());
      break;
    default: break;
  }
  return arr;
}

int runTokenizer(const Options& opts) {
  int pass = 0, total = 0;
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
    const JsonValue& tests = json->get("tests").isArray() ? json->get("tests") : json->get("xmlViolationTests");
    for (const JsonValue& test : tests.asArray()) {
      std::string description = test.get("description").asString();
      if (!opts.filter.empty() && description.find(opts.filter) == std::string::npos) continue;
      bool doubleEscaped = test.get("doubleEscaped").asBool(false);
      String input = doubleEscaped ? decodeDoubleEscaped(test.get("input").asString()) : String::fromUtf8(test.get("input").asString());
      std::vector<std::string> states;
      if (test.get("initialStates").isArray())
        for (const JsonValue& s : test.get("initialStates").asArray()) states.push_back(s.asString());
      if (states.empty()) states.push_back("Data state");
      for (const std::string& stateName : states) {
        ++total;
        InputStream stream;
        stream.append(input.view());
        stream.markEndOfFile();
        Tokenizer tokenizer(stream);
        tokenizer.setState(stateFromName(stateName));
        if (test.has("lastStartTag")) tokenizer.setLastStartTagName(String::fromUtf8(test.get("lastStartTag").asString()));
        JsonValue actual = JsonValue::array();
        String pendingChars;
        bool havePending = false;
        auto flushChars = [&]() {
          if (!havePending) return;
          JsonValue c = JsonValue::array();
          c.push("Character");
          c.push(pendingChars.toUtf8());
          actual.push(c);
          pendingChars = String();
          havePending = false;
        };
        for (int guard = 0; guard < 100000; ++guard) {
          Token token = tokenizer.next();
          if (token.type == Token::Type::EndOfFile || token.type == Token::Type::NeedMoreInput) break;
          if (token.type == Token::Type::Character) {
            pendingChars = havePending ? pendingChars + token.characters : token.characters;
            havePending = true;
            continue;
          }
          flushChars();
          actual.push(tokenToJson(token));
        }
        flushChars();
        // Expected: normalise doubleEscaped strings and merge adjacent Character tokens.
        JsonValue expected = JsonValue::array();
        for (const JsonValue& tok : test.get("output").asArray()) {
          JsonValue copy = tok;
          if (doubleEscaped && copy.isArray()) {
            JsonValue fixed = JsonValue::array();
            for (size_t i = 0; i < copy.size(); ++i) {
              const JsonValue& item = copy[i];
              if (item.isString() && i > 0) fixed.push(decodeDoubleEscaped(item.asString()).toUtf8());
              else fixed.push(item);
            }
            copy = fixed;
          }
          if (copy.isArray() && copy.size() >= 2 && copy[0].asString() == "Character" && expected.size() > 0) {
            JsonValue& last = expected.asArray().back();
            if (last.isArray() && last[0].asString() == "Character") {
              JsonValue merged = JsonValue::array();
              merged.push("Character");
              merged.push(last[1].asString() + copy[1].asString());
              last = merged;
              continue;
            }
          }
          expected.push(copy);
        }
        bool ok = actual == expected;
        if (ok) ++pass;
        else if (opts.verbose)
          std::printf("FAIL [%s] %s\n  expected %s\n  actual   %s\n", stateName.c_str(), description.c_str(), expected.serialize().c_str(),
                      actual.serialize().c_str());
      }
    }
  }
  double pct = total ? 100.0 * pass / total : 0;
  std::printf("html5lib-tokenizer: %d/%d (%.2f%%)\n", pass, total, pct);
  return testing::meetsThreshold(pct, opts.minPass) ? 0 : 1;
}

struct TreeTest {
  std::string data, document, fragment;
  int errorCount = 0;
  bool scriptOn = false, scriptOff = false;
};

std::vector<TreeTest> parseDatFile(const std::string& text) {
  std::vector<TreeTest> tests;
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t nl = text.find('\n', start);
    lines.push_back(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  TreeTest* cur = nullptr;
  std::string section;
  for (const std::string& line : lines) {
    if (line == "#data") {
      tests.emplace_back();
      cur = &tests.back();
      section = "data";
      continue;
    }
    if (!cur) continue;
    if (line == "#errors" || line == "#new-errors") {
      section = "errors";
      continue;
    }
    if (line == "#document") {
      section = "document";
      continue;
    }
    if (line == "#document-fragment") {
      section = "fragment";
      continue;
    }
    if (line == "#script-on") {
      cur->scriptOn = true;
      continue;
    }
    if (line == "#script-off") {
      cur->scriptOff = true;
      continue;
    }
    if (section == "data") {
      if (!cur->data.empty() || line.empty()) cur->data += (cur->data.empty() && line.empty() ? "" : "\n");
      if (cur->data.empty())
        cur->data = line;
      else if (!line.empty() || true)
        cur->data = cur->data.empty() ? line : cur->data + (cur->data.back() == '\n' ? "" : "") + line;
    } else if (section == "errors") {
      if (!line.empty()) ++cur->errorCount;
    } else if (section == "document") {
      if (line.empty() && !cur->document.empty()) section = "";
      else if (!line.empty()) cur->document += line + "\n";
    } else if (section == "fragment") {
      cur->fragment = line;
      section = "";
    }
  }
  return tests;
}

int runTree(const Options& opts) {
  registerHTMLElements();
  int pass = 0, total = 0;
  for (const std::string& file : listDirectory(opts.dir)) {
    if (pathExtension(file) != "dat") continue;
    auto text = readTextFile(file);
    if (!text) continue;
    // Re-parse data sections faithfully: lines between #data and #errors joined with \n.
    std::vector<TreeTest> tests;
    {
      std::string t = *text;
      size_t pos = 0;
      while ((pos = t.find("#data\n", pos)) != std::string::npos) {
        size_t dataStart = pos + 6;
        size_t errors = t.find("\n#errors", dataStart - 1);
        if (errors == std::string::npos) break;
        TreeTest tt;
        tt.data = dataStart <= errors ? t.substr(dataStart, errors - dataStart) : "";
        size_t docPos = t.find("#document", errors);
        size_t nextTest = t.find("\n#data\n", errors);
        if (docPos == std::string::npos || (nextTest != std::string::npos && docPos > nextTest)) {
          pos = errors + 1;
          continue;
        }
        size_t fragPos = t.find("#document-fragment\n", errors);
        if (fragPos != std::string::npos && fragPos < docPos) {
          size_t fe = t.find('\n', fragPos + 19);
          tt.fragment = t.substr(fragPos + 19, fe - fragPos - 19);
        }
        tt.scriptOn = t.find("#script-on\n", errors) != std::string::npos && t.find("#script-on\n", errors) < docPos;
        tt.scriptOff = t.find("#script-off\n", errors) != std::string::npos && t.find("#script-off\n", errors) < docPos;
        size_t bodyStart = t.find('\n', docPos) + 1;
        size_t end = nextTest == std::string::npos ? t.size() : nextTest + 1;
        std::string doc = t.substr(bodyStart, end > bodyStart ? end - bodyStart : 0);
        while (!doc.empty() && (doc.back() == '\n')) doc.pop_back();
        tt.document = doc + "\n";
        tests.push_back(tt);
        pos = end;
      }
    }
    for (const TreeTest& test : tests) {
      if (!opts.filter.empty() && test.data.find(opts.filter) == std::string::npos) continue;
      if (test.scriptOn) continue;  // we run with scripting disabled
      ++total;
      String expected = String::fromUtf8(test.document);
      String actual;
      url::URL about = url::URL::parse(std::string_view("about:blank"));
      if (!test.fragment.empty()) {
        RefPtr<dom::Document> doc = dom::Document::createHTML(about);
        std::string frag = test.fragment;
        AtomicString ns = ns_names::kHTML;
        if (frag.rfind("svg ", 0) == 0) {
          ns = ns_names::kSVG;
          frag = frag.substr(4);
        } else if (frag.rfind("math ", 0) == 0) {
          ns = ns_names::kMathML;
          frag = frag.substr(5);
        }
        RefPtr<dom::Element> context = doc->createElement(dom::QualifiedName(AtomicString::null(), AtomicString::fromUtf8(frag), ns), false);
        RefPtr<dom::DocumentFragment> result = parseFragment(*context, String::fromUtf8(test.data).view());
        actual = dumpTreeForTests(*result);
      } else {
        RefPtr<dom::Document> doc = parseHTMLString(String::fromUtf8(test.data).view(), about);
        actual = dumpTreeForTests(*doc);
      }
      bool ok = actual == expected;
      if (ok) ++pass;
      else if (opts.verbose) std::printf("FAIL %s\n--- input\n%s\n--- expected\n%s--- actual\n%s\n", file.c_str(), test.data.c_str(), test.document.c_str(), actual.toUtf8().c_str());
    }
  }
  double pct = total ? 100.0 * pass / total : 0;
  std::printf("html5lib-tree-construction: %d/%d (%.2f%%)\n", pass, total, pct);
  return testing::meetsThreshold(pct, opts.minPass) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: html5lib_runner tokenizer|tree <dir> [--min-pass N] [--min-pass-file F] [--verbose] [--filter substr]\n");
    return 2;
  }
  Options opts;
  opts.mode = argv[1];
  opts.dir = argv[2];
  for (int i = 3; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) opts.minPass = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) opts.minPassFile = argv[++i];
    else if (!std::strcmp(argv[i], "--verbose")) opts.verbose = true;
    else if (!std::strcmp(argv[i], "--filter") && i + 1 < argc) opts.filter = argv[++i];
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

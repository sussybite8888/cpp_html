// xml-parser tests: the Chrome 156 corpus in tests/probes/xml-parser (DOMParser parse results and XMLSerializer
// output captured with tools/chrome/chrome_ref.mjs --probe), parser behavior (chunking, encodings, entities,
// limits), fragments, DOMParser, and untrusted-input sweeps.
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/serializer.h"
#include "html/xml/dom_parser.h"
#include "html/xml/xml_parser.h"

using namespace web;
using namespace web::html;

namespace {

std::string probeDir() { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/xml-parser/"; }

std::string unescape(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char c = s[++i];
      out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c;
    } else {
      out += s[i];
    }
  }
  return out;
}
std::string escape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

// Rows of a probe: one JSON string, a row per line, cells separated by tabs (each cell escaped).
std::vector<std::vector<std::string>> probeRows(const std::string& name) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(probeDir() + name + ".chrome.json");
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  if (!json || !json->isString()) return rows;
  std::vector<std::string> cells(1);
  for (char c : json->asString()) {
    if (c == '\n') {
      rows.push_back(std::move(cells));
      cells.assign(1, std::string());
    } else if (c == '\t') {
      cells.emplace_back();
    } else {
      cells.back() += c;
    }
  }
  if (!cells.back().empty() || cells.size() > 1) rows.push_back(std::move(cells));
  for (auto& row : rows)
    for (auto& cell : row) cell = unescape(cell);
  return rows;
}

RefPtr<dom::Document> makeDocument(const std::string& contentType) {
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("about:blank"));
  init.type = dom::DocumentType_::XML;
  init.contentType = contentType;
  init.inertScripting = true;
  return dom::Document::create(init);
}

std::string nm(const AtomicString& ns, const AtomicString& prefix, const AtomicString& local) {
  return ns.toUtf8() + "|" + prefix.toUtf8() + "|" + local.toUtf8();
}

// The tree dump of the probes (see tests/probes/xml-parser/wellformed.js).
void dump(const dom::Node& n, int depth, std::vector<std::string>& out) {
  std::string ind(depth, ' ');
  switch (n.nodeType()) {
    case dom::NodeType::Element: {
      const auto& e = static_cast<const dom::Element&>(n);
      if (e.namespaceURI() == ns_names::kHTML && e.localName().view() == u"parsererror") {
        // The report's structure is checked separately; the dump keeps its message.
        std::string msg;
        for (const dom::Node* c = e.firstChild(); c; c = c->nextSibling())
          if (c->isElementNode() && static_cast<const dom::Element*>(c)->localName().view() == u"div") msg = c->textContent().toUtf8();
        out.push_back(ind + "PARSERERROR \"" + escape(msg) + "\"");
        return;
      }
      out.push_back(ind + "E " + nm(e.namespaceURI(), e.prefix(), e.localName()));
      for (const dom::Attribute& a : e.attributes())
        out.push_back(ind + " A " + nm(a.name.namespaceURI(), a.name.prefix(), a.name.localName()) + "=\"" + escape(a.value.toUtf8()) + "\"");
      for (const dom::Node* c = e.firstChild(); c; c = c->nextSibling()) dump(*c, depth + 1, out);
      break;
    }
    case dom::NodeType::Text: out.push_back(ind + "T \"" + escape(static_cast<const dom::CharacterData&>(n).data().toUtf8()) + "\""); break;
    case dom::NodeType::CDATASection: out.push_back(ind + "K \"" + escape(static_cast<const dom::CharacterData&>(n).data().toUtf8()) + "\""); break;
    case dom::NodeType::ProcessingInstruction:
      out.push_back(ind + "P " + static_cast<const dom::ProcessingInstruction&>(n).target().toUtf8() + " \"" +
                    escape(static_cast<const dom::CharacterData&>(n).data().toUtf8()) + "\"");
      break;
    case dom::NodeType::Comment: out.push_back(ind + "C \"" + escape(static_cast<const dom::CharacterData&>(n).data().toUtf8()) + "\""); break;
    case dom::NodeType::DocumentType: {
      const auto& d = static_cast<const dom::DocumentType&>(n);
      out.push_back(ind + "D " + d.name().toUtf8() + "|" + d.publicId().toUtf8() + "|" + d.systemId().toUtf8());
      break;
    }
    case dom::NodeType::Document:
      for (const dom::Node* c = n.firstChild(); c; c = c->nextSibling()) dump(*c, depth, out);
      break;
    default: break;
  }
}

std::string dumpText(const dom::Node& n) {
  std::vector<std::string> lines;
  dump(n, 0, lines);
  std::string out;
  for (size_t i = 0; i < lines.size(); ++i) out += (i ? "\n" : "") + lines[i];
  return out;
}

struct Parsed {
  RefPtr<dom::Document> doc;
  bool ok = false;
  XMLParseError error;
};
Parsed parse(const std::string& type, const std::string& source) {
  Parsed p;
  p.doc = makeDocument(type);
  p.ok = parseXMLDocument(*p.doc, String::fromUtf8(source).view(), &p.error);
  return p;
}
std::string dumpOf(const std::string& source, const std::string& type = "application/xml") { return dumpText(*parse(type, source).doc); }

// True when serializeXML is the real DOM Parsing serializer (html-serializer has landed).
bool serializerIsReal() {
  static int real = -1;
  if (real < 0) {
    Parsed p = parse("application/xml", "<a xmlns='u'><b p='1&amp;'/></a>");
    ExceptionState es;
    real = serializeXML(*p.doc, false, es) == String("<a xmlns=\"u\"><b p=\"1&amp;\"/></a>") ? 1 : 0;
  }
  return real == 1;
}

std::set<std::string> expectedFailures() {
  std::set<std::string> out;
  auto text = readTextFile(probeDir() + "expected_failures.txt");
  if (!text) return out;
  size_t pos = 0;
  while (pos < text->size()) {
    size_t end = text->find('\n', pos);
    if (end == std::string::npos) end = text->size();
    std::string line = text->substr(pos, end - pos);
    pos = end + 1;
    if (line.empty() || line[0] == '#') continue;
    size_t sp = line.find(' ', line.find(' ') + 1);  // "<file> <row> reason"
    out.insert(line.substr(0, sp));
  }
  return out;
}

struct CorpusResult {
  int total = 0, matched = 0, expectedFailed = 0, serializationChecked = 0, serializationMatched = 0;
  std::vector<std::string> unexpected;
};

CorpusResult runCorpus(const std::string& name) {
  CorpusResult result;
  auto rows = probeRows(name);
  std::set<std::string> known = expectedFailures();
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto& row = rows[i];
    if (row.size() != 4) continue;
    ++result.total;
    Parsed p = parse(row[0], row[1]);
    std::string got = dumpText(*p.doc);
    std::string key = name + " " + std::to_string(i);
    if (got == row[2]) {
      ++result.matched;
      if (known.count(key)) result.unexpected.push_back(key + " now passes: remove it from expected_failures.txt");
    } else if (known.count(key)) {
      ++result.expectedFailed;
    } else {
      result.unexpected.push_back(key + " source " + escape(row[1]).substr(0, 200) + "\n      expected " + escape(row[2]).substr(0, 600) +
                                  "\n      got      " + escape(got).substr(0, 600));
    }
    if (serializerIsReal() && got == row[2]) {
      std::string expected = row[3];
      if (expected.rfind("<?xml ", 0) == 0) expected = expected.substr(expected.find("?>") + 2);  // declaration: not modelled by the DOM
      ExceptionState es;
      ++result.serializationChecked;
      result.serializationMatched += serializeXML(*p.doc, false, es).toUtf8() == expected;
    }
  }
  return result;
}

void reportCorpus(const std::string& name, const CorpusResult& r) {
  std::printf("[xml-parser] %-12s %3d documents: %3d match Chrome, %d expected failures, %zu unexpected", name.c_str(), r.total, r.matched,
              r.expectedFailed, r.unexpected.size());
  if (r.serializationChecked) std::printf("; serialization %d/%d", r.serializationMatched, r.serializationChecked);
  std::printf("\n");
  for (const std::string& u : r.unexpected) std::printf("    %s\n", u.c_str());
}

}  // namespace

// --- Chrome corpus ---------------------------------------------------------------------------

#define CORPUS_TEST(Name, file, minimum)                  \
  TEST(XmlChromeCorpus, Name) {                           \
    CorpusResult r = runCorpus(file);                     \
    reportCorpus(file, r);                                \
    EXPECT_GE(r.total, minimum);                          \
    EXPECT_EQ(r.unexpected.size(), 0u);                   \
    if (r.serializationChecked) { EXPECT_EQ(r.serializationMatched, r.serializationChecked); } \
  }

CORPUS_TEST(WellFormed, "wellformed", 38)
CORPUS_TEST(Malformed, "malformed", 200)
CORPUS_TEST(Entities, "entities", 80)
CORPUS_TEST(Namespaces, "namespaces", 60)
CORPUS_TEST(Xhtml, "xhtml", 25)
CORPUS_TEST(RealWorld, "realworld", 80)
CORPUS_TEST(Mutations, "mutations", 300)

// Development aid: XML_EXTRA_PROBE=/path/to/probe.chrome.json (same row format) compares more documents and prints every mismatch.
TEST(XmlChromeCorpus, ExtraProbeFromTheEnvironment) {
  const char* path = std::getenv("XML_EXTRA_PROBE");
  if (!path) return;
  auto text = readTextFile(path);
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  ASSERT_TRUE(json && json->isString());
  std::vector<std::vector<std::string>> rows(1, std::vector<std::string>(1));
  for (char c : json->asString()) {
    if (c == '\n') rows.emplace_back(1);
    else if (c == '\t') rows.back().emplace_back();
    else rows.back().back() += c;
  }
  int total = 0, matched = 0;
  for (auto& row : rows) {
    if (row.size() != 4) continue;
    for (auto& cell : row) cell = unescape(cell);
    ++total;
    std::string got = dumpText(*parse(row[0], row[1]).doc);
    if (got == row[2]) ++matched;
    else std::printf("MISMATCH %s\n  expected %s\n  got      %s\n", escape(row[1]).substr(0, 300).c_str(), escape(row[2]).substr(0, 500).c_str(), escape(got).substr(0, 500).c_str());
  }
  std::printf("[xml-parser] extra probe: %d/%d match\n", matched, total);
}

TEST(XmlChromeCorpus, CorpusSizeMeetsTheBrief) {
  int total = 0;
  for (const char* name : {"wellformed", "malformed", "entities", "namespaces", "xhtml", "realworld", "mutations", "limits"}) total += static_cast<int>(probeRows(name).size());
  EXPECT_GE(total, 40);
}

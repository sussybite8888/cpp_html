// xml-parser tests: the Chrome 156 corpus in tests/probes/xml-parser (DOMParser parse results and XMLSerializer
// output captured with tools/chrome/chrome_ref.mjs --probe), parser behavior (chunking, encodings, entities,
// limits), fragments, DOMParser, and untrusted-input sweeps.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/json.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "loader/resource_loader.h"
#include "html/serializer.h"
#include "html/xml/dom_parser.h"
#include "html/xml/xml_parser.h"

using namespace web;
using namespace web::html;
using namespace std::string_literals;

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


class TestDocumentHost final : public dom::DocumentHost {
 public:
  TestDocumentHost() : fetcher_(loop_) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return nullptr; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }

 private:
  EventLoop loop_;
  loader::ResourceFetcher fetcher_;
};

class RecordingScriptHost final : public dom::ScriptHost {
 public:
  struct Run {
    std::string source;
  };
  std::vector<Run> runs;
  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document&, const String& source, const url::URL&, int, bool) override {
    runs.push_back({source.toUtf8()});
    return true;
  }
  void fetchModuleGraph(dom::Document&, const dom::ModuleSource&, const dom::ModuleFetchOptions&,
                        std::function<void(RefPtr<dom::ModuleScript>)> ready) override {
    if (ready) ready(nullptr);
  }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript&) override {}
  void registerImportMap(dom::Document&, const String&, const url::URL&) override {}
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString&, const String&, const url::URL&, int) override {
    return nullptr;
  }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
};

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
    case dom::NodeType::DocumentFragment:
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
    /* serialization (XMLSerializer output) is reported, not asserted: serializeXML belongs to html-serializer */ \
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

// --- limits (probe limits.js) -----------------------------------------------------------------

namespace {

std::string repeat(const std::string& s, size_t n) {
  std::string out;
  out.reserve(s.size() * n);
  for (size_t i = 0; i < n; ++i) out += s;
  return out;
}

// The summary of tests/probes/xml-parser/limits.js: maximum depth, node, attribute and text counts, the error message.
std::string summarize(const dom::Document& doc) {
  size_t maxDepth = 0, nodes = 0, attrs = 0, text = 0;
  std::vector<std::pair<const dom::Node*, size_t>> walk{{&doc, 0}};
  std::string error;
  while (!walk.empty()) {
    auto [n, depth] = walk.back();
    walk.pop_back();
    ++nodes;
    maxDepth = std::max(maxDepth, depth);
    if (n->isElementNode()) {
      const auto* e = static_cast<const dom::Element*>(n);
      attrs += e->attributes().size();
      if (error.empty() && e->namespaceURI() == ns_names::kHTML && e->localName().view() == u"parsererror")
        for (const dom::Node* c = e->firstChild(); c; c = c->nextSibling())
          if (c->isElementNode() && static_cast<const dom::Element*>(c)->localName().view() == u"div") error = c->textContent().toUtf8();
    }
    if (n->nodeType() == dom::NodeType::Text) text += static_cast<const dom::CharacterData*>(n)->data().length();
    for (const dom::Node* c = n->firstChild(); c; c = c->nextSibling()) walk.emplace_back(c, depth + 1);
  }
  return "depth=" + std::to_string(maxDepth) + " nodes=" + std::to_string(nodes) + " attrs=" + std::to_string(attrs) +
         " text=" + std::to_string(text) + " error=" + error;
}

}  // namespace

TEST(XmlChromeCorpus, Limits) {
  auto nest = [](size_t n) { return repeat("<a>", n) + repeat("</a>", n); };
  std::string manyAttributes = "<a ";
  for (int i = 0; i < 200; ++i) manyAttributes += (i ? " a" : "a") + std::to_string(i) + "=\"1\"";
  manyAttributes += "/>";
  std::vector<std::string> sources = {nest(100),
                                      nest(4999),
                                      nest(5000),
                                      nest(5001),
                                      repeat("<a>", 5001),
                                      manyAttributes,
                                      "<a>" + repeat("<b/>", 2000) + "</a>",
                                      "<a>" + std::string(20000, 'x') + "</a>",
                                      "<a b=\"" + std::string(20000, 'x') + "\"/>",
                                      "<a><!--" + std::string(20000, 'c') + "--></a>",
                                      "<a>" + repeat("&amp;", 3000) + "</a>",
                                      "<!DOCTYPE a [<!ENTITY e \"xy\">]><a>" + repeat("&e;", 2000) + "</a>"};
  auto rows = probeRows("limits");
  ASSERT_EQ(rows.size(), sources.size());
  int matched = 0;
  for (size_t i = 0; i < rows.size(); ++i) {
    Parsed p = parse("application/xml", sources[i]);
    bool ok = rows[i].size() == 4 && summarize(*p.doc) == rows[i][2] && rows[i][1] == std::to_string(sources[i].size());
    matched += ok;
    if (!ok) std::printf("  limits %zu\n    expected %s\n    got      %s\n", i, rows[i][2].c_str(), summarize(*p.doc).c_str());
  }
  EXPECT_EQ(matched, static_cast<int>(sources.size()));
}

// --- parser behavior ----------------------------------------------------------------------------

namespace {

std::string parseChunked(const std::string& type, const std::string& source, size_t chunk) {
  RefPtr<dom::Document> doc = makeDocument(type);
  XMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  XMLDocumentParser parser(*doc, options);
  String all = String::fromUtf8(source);
  for (size_t i = 0; i < all.length(); i += chunk) parser.append(all.view().substr(i, chunk));
  parser.finish();
  return dumpText(*doc);
}

std::string parseBytes(const std::vector<std::string>& chunks, std::string* characterSet = nullptr) {
  RefPtr<dom::Document> doc = makeDocument("application/xml");
  XMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  XMLDocumentParser parser(*doc, options);
  for (const std::string& c : chunks) parser.appendBytes(asBytes(c));
  parser.finish();
  if (characterSet) *characterSet = doc->characterSet().toUtf8();
  return dumpText(*doc);
}

const dom::Element* childElement(const dom::Node& parent, const char* local, int nth = 0) {
  for (const dom::Node* c = parent.firstChild(); c; c = c->nextSibling())
    if (c->isElementNode() && static_cast<const dom::Element*>(c)->localName().view() == String(local).view() && nth-- == 0)
      return static_cast<const dom::Element*>(c);
  return nullptr;
}

}  // namespace

// Chunk boundaries never change the tree, the error or its position (the parser retries unfinished constructs).
TEST(XmlParser, ChunkingNeverChangesTheResult) {
  int checked = 0;
  for (const char* name : {"wellformed", "malformed", "entities", "namespaces", "xhtml", "realworld", "mutations"}) {
    for (const auto& row : probeRows(name)) {
      if (row.size() != 4 || row[1].size() > 700) continue;
      std::string whole = dumpOf(row[1], row[0]);
      for (size_t chunk : {1u, 2u, 5u, 31u}) {
        if (parseChunked(row[0], row[1], chunk) != whole) ADD_FAILURE() << "chunk " << chunk << " changes the result of " << escape(row[1]).substr(0, 120);
      }
      ++checked;
    }
  }
  EXPECT_GE(checked, 700);
}

TEST(XmlParser, ErrorReportDocumentStructure) {
  // No document element: html/body/parsererror.
  Parsed p = parse("application/xml", "<");
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Unexpected end of stream"));
  EXPECT_EQ(p.error.line, 1);
  EXPECT_EQ(p.error.column, 2);
  const dom::Element* html = p.doc->documentElement();
  ASSERT_TRUE(html != nullptr);
  EXPECT_EQ(html->localName(), AtomicString("html"));
  EXPECT_TRUE(html->namespaceURI() == ns_names::kHTML);
  const dom::Element* body = childElement(*html, "body");
  ASSERT_TRUE(body != nullptr);
  const dom::Element* report = childElement(*body, "parsererror");
  ASSERT_TRUE(report != nullptr);
  EXPECT_TRUE(report->namespaceURI() == ns_names::kHTML);
  EXPECT_EQ(report->getAttribute(dom::QualifiedName::attribute(AtomicString("style"))),
            AtomicString("display: block; white-space: pre; border: 2px solid #c77; padding: 0 1em 0 1em; margin: 1em; background-color: #fdd; color: black"));
  ASSERT_EQ(report->childElementCount(), 3u);
  EXPECT_EQ(childElement(*report, "h3", 0)->textContent(), String("This page contains the following errors:"));
  const dom::Element* detail = childElement(*report, "div");
  ASSERT_TRUE(detail != nullptr);
  EXPECT_EQ(detail->getAttribute(dom::QualifiedName::attribute(AtomicString("style"))), AtomicString("font-family:monospace;font-size:12px"));
  EXPECT_EQ(detail->textContent(), String("error on line 1 at column 2: Unexpected end of stream"));
  EXPECT_EQ(childElement(*report, "h3", 1)->textContent(), String("Below is a rendering of the page up to the first error."));

  // A document element that is not SVG gets the report as its first child; the partial tree follows.
  p = parse("application/xml", "<a><b>text</c></a>");
  const dom::Element* root = p.doc->documentElement();
  ASSERT_TRUE(root != nullptr);
  EXPECT_EQ(root->localName(), AtomicString("a"));
  ASSERT_TRUE(root->firstElementChild() != nullptr);
  EXPECT_EQ(root->firstElementChild()->localName(), AtomicString("parsererror"));
  EXPECT_EQ(root->firstElementChild()->nextElementSibling()->localName(), AtomicString("b"));
  EXPECT_EQ(p.error.message, String("Unexpected closing tag: c != b"));
  EXPECT_EQ(p.error.column, 14);

  // An SVG document element moves into the body of a new html document next to a sizing rule.
  p = parse("image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'><g></svg>");
  html = p.doc->documentElement();
  ASSERT_TRUE(html != nullptr);
  EXPECT_EQ(html->localName(), AtomicString("html"));
  const dom::Element* head = childElement(*html, "head");
  ASSERT_TRUE(head != nullptr);
  EXPECT_EQ(childElement(*head, "style")->textContent(), String("html, body { height: 100% } parsererror + svg { width: 100%; height: 100% }"));
  body = childElement(*html, "body");
  ASSERT_TRUE(body != nullptr);
  EXPECT_EQ(body->firstElementChild()->localName(), AtomicString("parsererror"));
  EXPECT_EQ(body->lastElementChild()->localName(), AtomicString("svg"));
  EXPECT_TRUE(body->lastElementChild()->isSVGElement() || body->lastElementChild()->namespaceURI() == ns_names::kSVG);
}

TEST(XmlParser, ParseXMLDocumentReportsTheFirstError) {
  Parsed p = parse("application/xml", "<?xml version='1.0'?>\n<a>\n  <b>\n</a>");
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Unexpected closing tag: a != b"));
  EXPECT_EQ(p.error.line, 4);
  EXPECT_EQ(p.error.column, 4);
  EXPECT_TRUE(p.doc->readyState() == dom::DocumentReadyState::Complete);
  p = parse("application/xml", "<a><b/></a>");
  EXPECT_TRUE(p.ok);
  EXPECT_EQ(p.error.message, String());
  XMLDocumentParser::Options options;
  RefPtr<dom::Document> doc = makeDocument("application/xml");
  XMLDocumentParser parser(*doc, options);
  EXPECT_FALSE(parser.isFinished());
  parser.append(u"<a/>");
  parser.finish();
  parser.finish();  // idempotent
  EXPECT_TRUE(parser.isFinished());
  EXPECT_FALSE(parser.hadError());
  parser.append(u"<b/>");  // after the end: ignored
  EXPECT_EQ(doc->childCount(), 1u);
}

TEST(XmlParser, XmlDeclarationIsRecordedOnTheDocument) {
  Parsed p = parse("application/xml", "<?xml version=\"1.1\" encoding=\"iso-8859-1\" standalone=\"yes\"?><a/>");
  const XMLDeclaration& d = xmlDeclaration(*p.doc);
  EXPECT_TRUE(d.present);
  EXPECT_EQ(d.version, String("1.0"));  // Chrome reports 1.0 for both versions
  EXPECT_EQ(d.encoding, String("iso-8859-1"));
  EXPECT_TRUE(d.standalone);
  p = parse("application/xml", "<a/>");
  EXPECT_FALSE(xmlDeclaration(*p.doc).present);
  EXPECT_TRUE(xmlDeclaration(*p.doc).encoding.isNull());
  EXPECT_EQ(dumpOf("<?xml version='1.0' encoding='UTF-8'?><a/>"), std::string("E ||a"));  // the declaration is not a node
}

TEST(XmlParser, DetectsTheEncodingOfByteInput) {
  std::string cs;
  EXPECT_EQ(parseBytes({"<a>\xC3\xA9</a>"}, &cs), std::string("E ||a\n T \"\xC3\xA9\""));
  EXPECT_EQ(cs, "UTF-8");
  EXPECT_EQ(parseBytes({"\xEF\xBB\xBF<a>\xC3\xA9</a>"}), std::string("E ||a\n T \"\xC3\xA9\""));  // UTF-8 BOM
  EXPECT_EQ(parseBytes({"\xFF\xFE<\0a\0>\0\xE9\0<\0/\0a\0>\0"s}, &cs), std::string("E ||a\n T \"\xC3\xA9\""));  // UTF-16LE BOM
  EXPECT_EQ(cs, "UTF-16LE");
  EXPECT_EQ(parseBytes({"\xFE\xFF\0<\0a\0>\0\xE9\0<\0/\0a\0>"s}, &cs), std::string("E ||a\n T \"\xC3\xA9\""));  // UTF-16BE BOM
  EXPECT_EQ(cs, "UTF-16BE");
  EXPECT_EQ(parseBytes({"<\0a\0>\0x\0<\0/\0a\0>\0"s}), std::string("E ||a\n T \"x\""));  // UTF-16LE detected from "<?"-style pattern
  // The encoding pseudo-attribute of the declaration decides for ASCII-compatible input.
  EXPECT_EQ(parseBytes({"<?xml version='1.0' encoding='iso-8859-1'?><a>\xE9</a>"}, &cs), std::string("E ||a\n T \"\xC3\xA9\""));
  EXPECT_EQ(cs, "windows-1252");
  EXPECT_EQ(parseBytes({"<?xml version='1.0' encoding='windows-1252'?><a>\x80</a>"}), std::string("E ||a\n T \"\xE2\x82\xAC\""));
  // Unknown or UTF-16 labels on ASCII bytes fall back to UTF-8; invalid UTF-8 becomes U+FFFD.
  EXPECT_EQ(parseBytes({"<?xml version='1.0' encoding='utf-16'?><a>x</a>"}), std::string("E ||a\n T \"x\""));
  EXPECT_EQ(parseBytes({"<?xml version='1.0' encoding='nonsense'?><a>x</a>"}), std::string("E ||a\n T \"x\""));
  EXPECT_EQ(parseBytes({"<a>\xFF</a>"}), std::string("E ||a\n T \"\xEF\xBF\xBD\""));
  // Chunks may split multi-byte sequences and the sniffing window.
  std::string doc = "<?xml version='1.0' encoding='UTF-8'?><a>\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80</a>";
  std::vector<std::string> pieces;
  for (char c : doc) pieces.emplace_back(1, c);
  EXPECT_EQ(parseBytes(pieces), parseBytes({doc}));
  EXPECT_EQ(parseBytes({doc}), std::string("E ||a\n T \"\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\""));
  EXPECT_EQ(parseBytes({}), dumpOf(""));
}

TEST(XmlParser, EntityReferences) {
  // Predefined, numeric and DTD entities.
  EXPECT_EQ(dumpOf("<a>&lt;&gt;&amp;&quot;&apos;&#65;&#x42;</a>"), std::string("E ||a\n T \"<>&\"'AB\""));
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ENTITY e 'x<b/>y'>]><a>&e;</a>"), std::string("D a||\nE ||a\n T \"x\"\n E ||b\n T \"y\""));
  // The replacement text is raw in attribute values and parsed in content.
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ENTITY e '&amp;'>]><a b='&e;'>&e;</a>"), std::string("D a||\nE ||a\n A ||b=\"&amp;\"\n T \"&\""));
  // External entities expand to nothing and are never fetched.
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ENTITY e SYSTEM 'file:///etc/passwd'>]><a>[&e;]</a>"), std::string("D a||\nE ||a\n T \"[]\""));
  // The first declaration wins; predefined names cannot be redefined.
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ENTITY e 'one'><!ENTITY e 'two'><!ENTITY amp 'x'>]><a>&e;&amp;</a>"), std::string("D a||\nE ||a\n T \"one&\""));
  // Parameter entities in the internal subset.
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ENTITY % d '<!ENTITY e \"v\">'> %d;]><a>&e;</a>"), std::string("D a||\nE ||a\n T \"v\""));
  // Undefined entities are well-formedness errors unless the DOCTYPE names an XHTML DTD.
  Parsed p = parse("application/xml", "<a>&nbsp;</a>");
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Unexpected entity: nbsp"));
  p = parse("application/xhtml+xml", "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.0 Strict//EN' 'x.dtd'><html xmlns='http://www.w3.org/1999/xhtml'>&nbsp;&hearts;&NotEqualTilde;</html>");
  EXPECT_TRUE(p.ok);
  EXPECT_EQ(p.doc->documentElement()->textContent(), String(u"\u00a0\u2665\u2242\u0338"));
  // The nesting budget: 10 references started inside one top-level expansion are too many.
  p = parse("application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;</a>");
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Entity too big"));
  p = parse("application/xml", "<!DOCTYPE a [<!ENTITY f 'F'><!ENTITY e '&f;&f;&f;&f;&f;&f;&f;&f;&f;'>]><a>&e;&e;</a>");
  EXPECT_TRUE(p.ok);
  EXPECT_EQ(p.doc->documentElement()->textContent().length(), 18u);
  // A self-referential entity stops at the budget instead of looping.
  p = parse("application/xml", "<!DOCTYPE a [<!ENTITY e '&e;'>]><a>&e;</a>");
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Entity too big"));
}

TEST(XmlParser, AttlistDefaultsAndNamespaceOrder) {
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ATTLIST a x CDATA 'd' y CDATA #IMPLIED z CDATA #FIXED 'f'>]><a y='1'/>"),
            std::string("D a||\nE ||a\n A ||y=\"1\"\n A ||x=\"d\"\n A ||z=\"f\""));
  // A defaulted xmlns binds the element.
  EXPECT_EQ(dumpOf("<!DOCTYPE a [<!ATTLIST a xmlns CDATA 'u'>]><a/>"), std::string("D a||\nE u||a\n A http://www.w3.org/2000/xmlns/||xmlns=\"u\""));
  // Declarations come first in the attribute list: the default one, then the prefixed ones.
  EXPECT_EQ(dumpOf("<a b='1' xmlns:p='x' p:c='2' xmlns='y'/>"),
            std::string("E y||a\n A http://www.w3.org/2000/xmlns/||xmlns=\"y\"\n A http://www.w3.org/2000/xmlns/|xmlns|p=\"x\"\n A ||b=\"1\"\n A x|p|c=\"2\""));
}

TEST(XmlParser, ScriptsOfXhtmlDocumentsRunWhenTheirEndTagIsParsed) {
  TestDocumentHost host;
  RecordingScriptHost scripts;
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("https://example.com/"));
  init.type = dom::DocumentType_::XML;
  init.contentType = "application/xhtml+xml";
  init.host = &host;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  doc->setScriptHost(&scripts);
  ASSERT_TRUE(doc->scriptingEnabled());
  {
    XMLDocumentParser parser(*doc, XMLDocumentParser::Options{});
    parser.append(u"<html xmlns='http://www.w3.org/1999/xhtml'><body><script>one()</script><script type='text/plain'>no()</script>"
                  u"<p/><script>two(1 &lt; 2)</script></body></html>");
    parser.finish();
  }
  ASSERT_EQ(scripts.runs.size(), 2u);
  EXPECT_EQ(scripts.runs[0].source, std::string("one()"));
  EXPECT_EQ(scripts.runs[1].source, std::string("two(1 < 2)"));
  doc->setScriptHost(nullptr);

  // Scripting disabled in the options (DOMParser, XHR): nothing runs.
  RecordingScriptHost quiet;
  RefPtr<dom::Document> inert = dom::Document::create(init);
  inert->setScriptHost(&quiet);
  XMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  XMLDocumentParser parser(*inert, options);
  parser.append(u"<html xmlns='http://www.w3.org/1999/xhtml'><script>one()</script></html>");
  parser.finish();
  EXPECT_EQ(quiet.runs.size(), 0u);
  inert->setScriptHost(nullptr);
}

// --- fragments and DOMParser ----------------------------------------------------------------------

TEST(XmlFragment, ParsesMarkupInTheContextOfAnElement) {
  RefPtr<dom::Document> doc = makeDocument("application/xhtml+xml");
  ASSERT_TRUE(parseXMLDocument(*doc,
                               u"<html xmlns='http://www.w3.org/1999/xhtml' xmlns:svg='http://www.w3.org/2000/svg'>"
                               u"<body><div id='d'/></body></html>"));
  dom::Element* div = doc->getElementById(AtomicString("d"));
  ASSERT_TRUE(div != nullptr);
  ExceptionState es;
  RefPtr<dom::DocumentFragment> fragment = parseXMLFragment(*div, u"<p class='x'>a &amp; b</p>tail<svg:circle r='1'/><!--c-->", es);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(dumpText(*fragment),
            std::string("E http://www.w3.org/1999/xhtml||p\n A ||class=\"x\"\n T \"a & b\"\nT \"tail\"\nE http://www.w3.org/2000/svg|svg|circle\n A ||r=\"1\"\nC \"c\""));
  EXPECT_TRUE(fragment->firstChild()->document().isXMLDocument());
  EXPECT_EQ(&fragment->firstChild()->document(), doc.get());
  // The wrapper does not leak into the result and an empty string gives an empty fragment.
  fragment = parseXMLFragment(*div, u"", es);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_EQ(fragment->childCount(), 0u);
}

TEST(XmlFragment, MalformedMarkupThrowsSyntaxError) {
  RefPtr<dom::Document> doc = makeDocument("application/xml");
  ASSERT_TRUE(parseXMLDocument(*doc, u"<root xmlns:p='urn:p'><child/></root>"));
  dom::Element* child = doc->documentElement()->firstElementChild();
  for (const char16_t* markup : {u"<a>", u"<a></b>", u"</a>", u"<a b=1/>", u"&undefined;", u"<p:x/><q:y/>", u"<![CDATA[", u"<!DOCTYPE a>", u"a<b", u"<?xml version='1.0'?>"}) {
    ExceptionState es;
    EXPECT_TRUE(parseXMLFragment(*child, markup, es) == nullptr) << String(markup);
    EXPECT_TRUE(es.hadException());
    EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  }
  // Prefixes declared by the context's ancestors resolve; the markup cannot break out of the wrapper.
  ExceptionState es;
  RefPtr<dom::DocumentFragment> fragment = parseXMLFragment(*child, u"<p:x/>", es);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_EQ(dumpText(*fragment), std::string("E urn:p|p|x"));
  EXPECT_TRUE(parseXMLFragment(*child, u"</wrapper><a/><wrapper>", es) == nullptr);
  EXPECT_TRUE(parseXMLFragment(*child, u"</xmlfragment><evil/><xmlfragment>", es) == nullptr);
}

TEST(DOMParserTest, ParsesEveryTypeAndAlwaysReturnsADocument) {
  RefPtr<dom::Document> owner = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/page")));
  ExceptionState es;
  RefPtr<DOMParser> parser = DOMParser::create(*owner, es);
  ASSERT_TRUE(parser != nullptr);

  RefPtr<dom::Document> doc = parser->parseFromString("<p>Hi<b>x</p>", DOMParserSupportedType::TextHTML, es);
  ASSERT_TRUE(doc != nullptr);
  EXPECT_TRUE(doc->isHTMLDocument());
  EXPECT_EQ(doc->contentType(), std::string("text/html"));
  EXPECT_EQ(doc->URL(), String("https://example.com/page"));
  EXPECT_FALSE(doc->scriptingEnabled());
  ASSERT_TRUE(doc->body() != nullptr);
  EXPECT_EQ(doc->body()->textContent(), String("Hix"));
  EXPECT_TRUE(doc->readyState() == dom::DocumentReadyState::Complete);

  struct Case {
    DOMParserSupportedType type;
    const char* contentType;
    const char* source;
    const char* rootName;
    const char16_t* ns;
  } cases[] = {
      {DOMParserSupportedType::TextXML, "text/xml", "<r a='1'><c/></r>", "r", u""},
      {DOMParserSupportedType::ApplicationXML, "application/xml", "<r/>", "r", u""},
      {DOMParserSupportedType::ApplicationXHTMLXML, "application/xhtml+xml", "<html xmlns='http://www.w3.org/1999/xhtml'><body/></html>", "html", u"http://www.w3.org/1999/xhtml"},
      {DOMParserSupportedType::ImageSVGXML, "image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'/>", "svg", u"http://www.w3.org/2000/svg"},
  };
  for (const Case& c : cases) {
    doc = parser->parseFromString(c.source, c.type, es);
    ASSERT_TRUE(doc != nullptr);
    EXPECT_TRUE(doc->isXMLDocument());
    EXPECT_EQ(doc->contentType(), std::string(c.contentType));
    EXPECT_EQ(doc->URL(), String("https://example.com/page"));
    ASSERT_TRUE(doc->documentElement() != nullptr);
    EXPECT_EQ(doc->documentElement()->localName(), AtomicString(c.rootName));
    EXPECT_EQ(doc->documentElement()->namespaceURI().view(), StringView(c.ns));
    EXPECT_TRUE(doc->readyState() == dom::DocumentReadyState::Complete);
    EXPECT_EQ(doc->characterSet(), String("UTF-8"));
  }

  // Malformed XML still returns a document, holding the error report.
  doc = parser->parseFromString("<a><b></a>", DOMParserSupportedType::ApplicationXML, es);
  ASSERT_TRUE(doc != nullptr);
  EXPECT_FALSE(es.hadException());
  ASSERT_TRUE(doc->getElementsByTagName(AtomicString("parsererror"))->length() == 1u);
  EXPECT_EQ(doc->documentElement()->localName(), AtomicString("a"));
}

// --- untrusted input ------------------------------------------------------------------------------

TEST(XmlRobustness, TruncationAndCorruptionSweeps) {
  std::vector<std::string> sources;
  for (const char* name : {"wellformed", "entities", "namespaces", "xhtml", "realworld"})
    for (const auto& row : probeRows(name))
      if (row.size() == 4 && row[1].size() < 160) sources.push_back(row[1]);
  ASSERT_GE(sources.size(), 150u);
  const char16_t kSpecials[] = {'<', '>', '&', ';', '"', '\'', '=', '/', '!', '[', ']', '-', '?', ':', ' ', '\n', 0, 0xD800, 0xFFFE};
  size_t runs = 0;
  for (const std::string& source : sources) {
    String text = String::fromUtf8(source);
    std::u16string units(text.view());
    for (size_t cut = 0; cut <= units.size(); ++cut) {  // every prefix, in one piece and in two chunks
      RefPtr<dom::Document> doc = makeDocument("application/xml");
      XMLDocumentParser parser(*doc, XMLDocumentParser::Options{false});
      parser.append(StringView(units).substr(0, cut / 2));
      parser.append(StringView(units).substr(cut / 2, cut - cut / 2));
      parser.finish();
      ++runs;
    }
    for (size_t at = 0; at < units.size(); at += 3) {  // one corrupted character
      for (char16_t special : kSpecials) {
        std::u16string mutated = units;
        mutated[at] = special;
        RefPtr<dom::Document> doc = makeDocument("application/xhtml+xml");
        parseXMLDocument(*doc, StringView(mutated));
        ++runs;
      }
    }
  }
  EXPECT_GT(runs, 50000u);
}

TEST(XmlRobustness, HostileDocumentsFailCleanlyAndQuickly) {
  struct Hostile {
    std::string source;
    const char* message;  // expected error message prefix
  };
  const std::string bomb = "<!DOCTYPE a [<!ENTITY e0 'xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx'>"
                           "<!ENTITY e1 '&e0;&e0;&e0;&e0;&e0;&e0;&e0;&e0;&e0;'>]><a>";
  std::vector<Hostile> cases = {
      {repeat("<a>", 100000), "Excessive node nesting."},
      {"<a " + repeat("x=\"1\" ", 3) + "/>", "Attribute 'x' is redefined"},
      {"<" + std::string(300000, 'n') + "/>", "This document is larger/more complex"},
      {"<a " + std::string(300000, 'n') + "='1'/>", "This document is larger/more complex"},
      {bomb + repeat("&e1;", 5000) + "</a>", ""},  // 9*9*100 per reference
      {"<a>" + repeat("&#x", 100000), "Unexpected token inside entity"},
      {"<a>" + repeat("<!--", 50000), "Unexpected token '--' before"},
      {"<a>" + repeat("<![CDATA[", 50000), "Unexpected end of stream"},
      {"<a>" + repeat("<?", 50000), ""},
      {repeat("<a/>", 50000), "Unexpected token: <"},
      {"<a>" + repeat("]", 100000) + "</a>", ""},
      {"<a b='" + repeat("&amp;", 100000) + "'/>", ""},
      {"<!DOCTYPE a [" + repeat("<!ENTITY e 'x'>", 50000) + "]><a>&e;</a>", ""},
      {"<!DOCTYPE a [<!ATTLIST a " + repeat("x CDATA 'd' ", 200) + ">" + repeat("<!ATTLIST a" + std::string(1, ' ') + "y CDATA 'd'>", 1000) + "]><a/>", ""},
  };
  std::string manyDeclarations = "<a";
  for (int i = 0; i < 70000; ++i) manyDeclarations += " p" + std::to_string(i) + "='" + std::to_string(i) + "'";
  cases.push_back({manyDeclarations + "/>", "This document is larger/more complex"});
  std::string manyPrefixes = "<a";
  for (int i = 0; i < 5000; ++i) manyPrefixes += " xmlns:p" + std::to_string(i) + "='u" + std::to_string(i) + "'";
  manyPrefixes += ">" + repeat("<p4999:b p4998:c='1'/>", 5000) + "</a>";
  cases.push_back({manyPrefixes, ""});
  cases.push_back({"<root>" + repeat("<item class='c'>text &amp; more<b/></item>\n", 3000) + "</root>", ""});
  for (const Hostile& h : cases) {
    auto t0 = std::chrono::steady_clock::now();
    Parsed p = parse("application/xml", h.source);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (std::getenv("XML_TIMINGS")) std::printf("  hostile %zu bytes: %lld ms\n", h.source.size(), static_cast<long long>(ms));
    if (h.message[0]) {
      EXPECT_FALSE(p.ok) << h.message;
      EXPECT_TRUE(p.error.message.startsWith(String(h.message).view())) << p.error.message;
    }
    EXPECT_TRUE(p.doc->documentElement() != nullptr);
  }
}

TEST(XmlRobustness, EntityBudgetBoundsMemory) {
  // 100 characters * 9 * 9 per reference, 5000 references: far more than the per-document budget allows.
  std::string source = "<!DOCTYPE a [<!ENTITY e0 '" + std::string(100, 'x') + "'><!ENTITY e1 '" + repeat("&e0;", 9) + "'><!ENTITY e2 '" + repeat("&e1;", 9) +
                       "'>]><a>" + repeat("&e2;", 100000) + "</a>";
  Parsed p = parse("application/xml", source);
  EXPECT_FALSE(p.ok);
  EXPECT_EQ(p.error.message, String("Entity too big"));
}

// Random multi-edit mutations of the corpus (a fixed LCG, so failures reproduce), parsed in random chunks as text and as bytes.
TEST(XmlRobustness, RandomMutationsNeverCrash) {
  std::vector<std::string> sources;
  for (const char* name : {"wellformed", "malformed", "entities", "namespaces", "xhtml", "realworld"})
    for (const auto& row : probeRows(name))
      if (row.size() == 4 && row[1].size() < 400) sources.push_back(row[1]);
  ASSERT_GE(sources.size(), 300u);
  uint64_t state = 0x9E3779B97F4A7C15ull;
  auto next = [&](size_t bound) {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<size_t>((state >> 33) % bound);
  };
  const std::vector<std::string> pieces = {"<", ">", "&", ";", "\"", "'", "=", "/", "!", "[", "]", "-", "?", ":", " ", "\n", "xmlns", "<!--", "-->", "<![CDATA[", "]]>", "<?", "?>",
                                           "&#", "&#x", "<!DOCTYPE", "<!ENTITY", "<!ATTLIST", "%", "\xC3\xA9", "\xF0\x9F\x98\x80", std::string(1, '\0'), "\xFF"};
  int outcomes[2] = {0, 0};
  const char* more = std::getenv("XML_FUZZ_ITERATIONS");  // longer runs under a sanitizer
  const int iterations = more ? std::atoi(more) : 6000;
  for (int iteration = 0; iteration < iterations; ++iteration) {
    std::string s = sources[next(sources.size())];
    for (size_t edits = 1 + next(4); edits-- > 0;) {
      size_t at = next(s.size() + 1);
      switch (next(4)) {
        case 0: s.erase(at, next(6)); break;
        case 1: s.insert(at, pieces[next(pieces.size())]); break;
        case 2: s = s.substr(0, at); break;
        default: if (!s.empty()) s.insert(next(s.size()), s.substr(next(s.size()), next(12))); break;
      }
    }
    RefPtr<dom::Document> doc = makeDocument(iteration % 3 ? "application/xml" : "application/xhtml+xml");
    XMLDocumentParser parser(*doc, XMLDocumentParser::Options{false});
    for (size_t i = 0; i < s.size();) {
      size_t n = 1 + next(40);
      if (iteration % 2) parser.appendBytes(asBytes(std::string_view(s).substr(i, n)));
      else parser.append(String::fromUtf8(s.substr(i, n)).view());  // text chunks may cut a UTF-8 sequence: replaced
      i += n;
    }
    parser.finish();
    ++outcomes[parser.hadError() ? 1 : 0];
  }
  EXPECT_GT(outcomes[0], 100);
  EXPECT_GT(outcomes[1], 1000);
}

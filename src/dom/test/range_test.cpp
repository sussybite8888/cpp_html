// Range, StaticRange and Selection tests: hand-ports of web-platform-tests files from dom/ranges/ and selection/
// (https://github.com/web-platform-tests/wpt, commit 3d98b9b722ca38685e04dea4e5208d45ce7fd55f). Each TEST names the
// upstream file it ports. The fixture is dom/common.js setupRangeTests() (testDiv, paras, detached/foreign/XML trees)
// rebuilt in C++ by Env; the testRanges/testPoints/testNodes tables below are copied verbatim from dom/common.js and
// selection/common.js and evaluated by Env::eval. The reference oracles (getPosition, isContained, myExtractContents,
// myInsertNode, ...) are ports of the spec-literal implementations in dom/common.js: the engine is compared against
// them, as the upstream tests do. WPT cases that need a browser (iframes, event-loop timers, pointer actions, idlharness,
// layout) are not ported. Every ported assertion is counted in gAsserts and the totals are printed by the last test.
#include <cstdint>
#include <array>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

long gAsserts = 0, gCases = 0;
#define CK_EQ(a, b) if (++gAsserts, false) {} else EXPECT_EQ(a, b)
#define CK_TRUE(c) if (++gAsserts, false) {} else EXPECT_TRUE(c)
#define CK_FALSE(c) if (++gAsserts, false) {} else EXPECT_FALSE(c)

constexpr int kNone = -1;
constexpr int kIndexSize = static_cast<int>(DOMExceptionCode::IndexSizeError);
constexpr int kHierarchy = static_cast<int>(DOMExceptionCode::HierarchyRequestError);
constexpr int kWrongDoc = static_cast<int>(DOMExceptionCode::WrongDocumentError);
constexpr int kNotFound = static_cast<int>(DOMExceptionCode::NotFoundError);
constexpr int kNotSupported = static_cast<int>(DOMExceptionCode::NotSupportedError);
constexpr int kInvalidState = static_cast<int>(DOMExceptionCode::InvalidStateError);
constexpr int kInvalidNodeType = static_cast<int>(DOMExceptionCode::InvalidNodeTypeError);

// Runs f(es) and returns the thrown DOMException code, or kNone.
template <typename F>
int codeOf(F&& f) {
  ExceptionState es;
  f(es);
  return es.hadException() ? static_cast<int>(es.code()) : kNone;
}

// --- tables copied from dom/common.js and selection/common.js -----------------------------------------------
const std::vector<std::string> kRangesShort = {
    "[paras[0].firstChild, 0, paras[0].firstChild, 0]", "[paras[0].firstChild, 0, paras[0].firstChild, 1]", "[paras[0].firstChild, 2, paras[0].firstChild, 8]",
    "[paras[0].firstChild, 2, paras[0].firstChild, 9]", "[paras[1].firstChild, 0, paras[1].firstChild, 0]", "[paras[1].firstChild, 2, paras[1].firstChild, 9]",
    "[paras[5].firstChild, 2, paras[5].lastChild, 4]", "[paras[5].firstChild, 1, paras[5].firstChild, 3]", "[detachedPara1.firstChild, 0, detachedPara1.firstChild, 0]",
    "[detachedPara1.firstChild, 2, detachedPara1.firstChild, 8]", "[foreignPara1.firstChild, 0, foreignPara1.firstChild, 0]", "[foreignPara1.firstChild, 2, foreignPara1.firstChild, 8]",
    "[document.documentElement, 0, document.documentElement, 1]", "[document.documentElement, 0, document.documentElement, 2]", "[document.documentElement, 1, document.documentElement, 2]",
    "[document.head, 1, document.head, 1]", "[document.body, 4, document.body, 5]", "[foreignDoc.documentElement, 0, foreignDoc.documentElement, 1]", "[paras[0], 0, paras[0], 1]",
    "[detachedPara1, 0, detachedPara1, 1]", "[paras[0].firstChild, 0, paras[1].firstChild, 0]", "[paras[0].firstChild, 0, paras[1].firstChild, 8]", "[paras[0].firstChild, 3, paras[3], 1]",
    "[paras[0], 0, paras[0].firstChild, 7]", "[testDiv, 2, paras[4], 1]", "[document, 0, document, 1]", "[document, 0, document, 2]", "[comment, 2, comment, 3]", "[testDiv, 0, comment, 5]",
    "[foreignDoc, 1, foreignComment, 2]", "[foreignDoc.body, 0, foreignTextNode, 36]", "[xmlDoc, 1, xmlComment, 0]", "[detachedTextNode, 0, detachedTextNode, 8]",
    "[detachedForeignTextNode, 0, detachedForeignTextNode, 8]", "[detachedXmlTextNode, 0, detachedXmlTextNode, 8]", "[detachedComment, 3, detachedComment, 4]",
    "[detachedForeignComment, 0, detachedForeignComment, 1]", "[detachedXmlComment, 2, detachedXmlComment, 6]", "[docfrag, 0, docfrag, 0]", "[processingInstruction, 0, processingInstruction, 4]",
};
const std::vector<std::string> kRangesExtra = {
    "[paras[1].firstChild, 0, paras[1].firstChild, 1]", "[paras[1].firstChild, 2, paras[1].firstChild, 8]", "[detachedPara1.firstChild, 0, detachedPara1.firstChild, 1]",
    "[foreignPara1.firstChild, 0, foreignPara1.firstChild, 1]", "[foreignDoc.head, 1, foreignDoc.head, 1]", "[foreignDoc.body, 0, foreignDoc.body, 0]", "[paras[0], 0, paras[0], 0]",
    "[detachedPara1, 0, detachedPara1, 0]", "[testDiv, 1, paras[2].firstChild, 5]", "[document.documentElement, 1, document.body, 0]", "[foreignDoc.documentElement, 1, foreignDoc.body, 0]",
    "[document, 1, document, 2]", "[paras[2].firstChild, 4, comment, 2]", "[paras[3], 1, comment, 8]", "[foreignDoc, 0, foreignDoc, 0]", "[xmlDoc, 0, xmlDoc, 0]",
    "[detachedForeignTextNode, 7, detachedForeignTextNode, 7]", "[detachedXmlTextNode, 7, detachedXmlTextNode, 7]", "[detachedComment, 5, detachedComment, 5]",
    "[detachedForeignComment, 4, detachedForeignComment, 4]", "[foreignDocfrag, 0, foreignDocfrag, 0]", "[xmlDocfrag, 0, xmlDocfrag, 0]",
};
const std::vector<std::string> kPoints = {
    "[paras[0].firstChild, -1]", "[paras[0].firstChild, 0]", "[paras[0].firstChild, 1]", "[paras[0].firstChild, 2]", "[paras[0].firstChild, 8]", "[paras[0].firstChild, 9]",
    "[paras[0].firstChild, 10]", "[paras[0].firstChild, 65535]", "[paras[1].firstChild, -1]", "[paras[1].firstChild, 0]", "[paras[1].firstChild, 1]", "[paras[1].firstChild, 2]",
    "[paras[1].firstChild, 8]", "[paras[1].firstChild, 9]", "[paras[1].firstChild, 10]", "[paras[1].firstChild, 65535]", "[paras[5].firstChild, 2]", "[paras[5].firstChild, 20]",
    "[detachedPara1.firstChild, 0]", "[detachedPara1.firstChild, 1]", "[detachedPara1.firstChild, 8]", "[detachedPara1.firstChild, 9]", "[foreignPara1.firstChild, 0]", "[foreignPara1.firstChild, 1]",
    "[foreignPara1.firstChild, 8]", "[foreignPara1.firstChild, 9]", "[document.documentElement, -1]", "[document.documentElement, 0]", "[document.documentElement, 1]", "[document.documentElement, 2]",
    "[document.documentElement, 7]", "[document.head, 1]", "[document.body, 3]", "[foreignDoc.documentElement, 0]", "[foreignDoc.documentElement, 1]", "[foreignDoc.head, 0]", "[foreignDoc.body, 1]",
    "[paras[0], 0]", "[paras[0], 1]", "[paras[0], 2]", "[paras[1], 0]", "[paras[1], 1]", "[paras[1], 2]", "[detachedPara1, 0]", "[detachedPara1, 1]", "[testDiv, 0]", "[testDiv, 3]", "[document, -1]",
    "[document, 0]", "[document, 1]", "[document, 2]", "[document, 3]", "[comment, -1]", "[comment, 0]", "[comment, 4]", "[comment, 96]", "[foreignDoc, 0]", "[foreignDoc, 1]", "[foreignComment, 2]",
    "[foreignTextNode, 0]", "[foreignTextNode, 36]", "[xmlDoc, -1]", "[xmlDoc, 0]", "[xmlDoc, 1]", "[xmlDoc, 5]", "[xmlComment, 0]", "[xmlComment, 4]", "[processingInstruction, 0]",
    "[processingInstruction, 5]", "[processingInstruction, 9]", "[detachedTextNode, 0]", "[detachedTextNode, 8]", "[detachedForeignTextNode, 0]", "[detachedForeignTextNode, 8]",
    "[detachedXmlTextNode, 0]", "[detachedXmlTextNode, 8]", "[detachedProcessingInstruction, 12]", "[detachedComment, 3]", "[detachedComment, 5]", "[detachedForeignComment, 0]",
    "[detachedForeignComment, 4]", "[detachedXmlComment, 2]", "[docfrag, 0]", "[foreignDocfrag, 0]", "[xmlDocfrag, 0]", "[doctype, 0]", "[doctype, -17]", "[doctype, 1]", "[foreignDoctype, 0]",
    "[xmlDoctype, 0]",
};
const std::vector<std::string> kNodesShort = {
    "paras[0]", "paras[0].firstChild", "paras[1].firstChild", "paras[5].firstChild", "foreignPara1", "foreignPara1.firstChild", "detachedPara1", "detachedPara1.firstChild", "document", "detachedDiv",
    "foreignDoc", "foreignPara2", "xmlDoc", "xmlElement", "detachedTextNode", "foreignTextNode", "processingInstruction", "detachedProcessingInstruction", "comment", "detachedComment", "docfrag",
    "doctype", "foreignDoctype",
};
const std::vector<std::string> kNodesExtra = {
    "paras[1]", "detachedPara2", "detachedPara2.firstChild", "testDiv", "detachedXmlElement", "detachedForeignTextNode", "xmlTextNode", "detachedXmlTextNode", "xmlComment", "foreignComment",
    "detachedForeignComment", "detachedXmlComment", "foreignDocfrag", "xmlDocfrag", "xmlDoctype",
};
const std::vector<std::string> kSelRanges = {
    "[paras[0].firstChild, 0, paras[0].firstChild, 0]", "[paras[0].firstChild, 0, paras[0].firstChild, 1]", "[paras[0].firstChild, 2, paras[0].firstChild, 8]",
    "[paras[0].firstChild, 2, paras[0].firstChild, 9]", "[paras[1].firstChild, 0, paras[1].firstChild, 0]", "[paras[1].firstChild, 0, paras[1].firstChild, 1]",
    "[paras[1].firstChild, 2, paras[1].firstChild, 8]", "[paras[1].firstChild, 2, paras[1].firstChild, 9]", "[detachedPara1.firstChild, 0, detachedPara1.firstChild, 0]",
    "[detachedPara1.firstChild, 0, detachedPara1.firstChild, 1]", "[detachedPara1.firstChild, 2, detachedPara1.firstChild, 8]", "[foreignPara1.firstChild, 0, foreignPara1.firstChild, 0]",
    "[foreignPara1.firstChild, 0, foreignPara1.firstChild, 1]", "[foreignPara1.firstChild, 2, foreignPara1.firstChild, 8]", "[document.documentElement, 0, document.documentElement, 1]",
    "[document.documentElement, 0, document.documentElement, 2]", "[document.documentElement, 1, document.documentElement, 2]", "[document.head, 1, document.head, 1]",
    "[document.body, 0, document.body, 1]", "[foreignDoc.documentElement, 0, foreignDoc.documentElement, 1]", "[foreignDoc.head, 1, foreignDoc.head, 1]", "[foreignDoc.body, 0, foreignDoc.body, 0]",
    "[paras[0], 0, paras[0], 0]", "[paras[0], 0, paras[0], 1]", "[detachedPara1, 0, detachedPara1, 0]", "[detachedPara1, 0, detachedPara1, 1]", "[paras[0].firstChild, 0, paras[1].firstChild, 0]",
    "[paras[0].firstChild, 0, paras[1].firstChild, 8]", "[paras[0].firstChild, 3, paras[3], 1]", "[paras[0], 0, paras[0].firstChild, 7]", "[testDiv, 2, paras[4], 1]",
    "[testDiv, 1, paras[2].firstChild, 5]", "[document.documentElement, 1, document.body, 0]", "[foreignDoc.documentElement, 1, foreignDoc.body, 0]", "[document, 0, document, 1]",
    "[document, 0, document, 2]", "[document, 1, document, 2]", "[testDiv, 0, comment, 5]", "[paras[2].firstChild, 4, comment, 2]", "[paras[3], 1, comment, 8]", "[foreignDoc, 0, foreignDoc, 0]",
    "[foreignDoc, 1, foreignComment, 2]", "[foreignDoc.body, 0, foreignTextNode, 36]", "[xmlDoc, 0, xmlDoc, 0]", "[xmlDoc, 1, xmlComment, 0]", "[detachedTextNode, 0, detachedTextNode, 8]",
    "[detachedForeignTextNode, 7, detachedForeignTextNode, 7]", "[detachedForeignTextNode, 0, detachedForeignTextNode, 8]", "[detachedXmlTextNode, 7, detachedXmlTextNode, 7]",
    "[detachedXmlTextNode, 0, detachedXmlTextNode, 8]", "[detachedComment, 3, detachedComment, 4]", "[detachedComment, 5, detachedComment, 5]",
    "[detachedForeignComment, 0, detachedForeignComment, 1]", "[detachedForeignComment, 4, detachedForeignComment, 4]", "[detachedXmlComment, 2, detachedXmlComment, 6]", "[docfrag, 0, docfrag, 0]",
    "[foreignDocfrag, 0, foreignDocfrag, 0]", "[xmlDocfrag, 0, xmlDocfrag, 0]",
};
const std::vector<std::string> kSelPoints = {
    "[paras[0].firstChild, -1]", "[paras[0].firstChild, 0]", "[paras[0].firstChild, 1]", "[paras[0].firstChild, 2]", "[paras[0].firstChild, 8]", "[paras[0].firstChild, 9]",
    "[paras[0].firstChild, 10]", "[paras[0].firstChild, 65535]", "[paras[1].firstChild, -1]", "[paras[1].firstChild, 0]", "[paras[1].firstChild, 1]", "[paras[1].firstChild, 2]",
    "[paras[1].firstChild, 8]", "[paras[1].firstChild, 9]", "[paras[1].firstChild, 10]", "[paras[1].firstChild, 65535]", "[detachedPara1.firstChild, 0]", "[detachedPara1.firstChild, 1]",
    "[detachedPara1.firstChild, 8]", "[detachedPara1.firstChild, 9]", "[foreignPara1.firstChild, 0]", "[foreignPara1.firstChild, 1]", "[foreignPara1.firstChild, 8]", "[foreignPara1.firstChild, 9]",
    "[document.documentElement, -1]", "[document.documentElement, 0]", "[document.documentElement, 1]", "[document.documentElement, 2]", "[document.documentElement, 7]", "[document.head, 1]",
    "[document.body, 3]", "[foreignDoc.documentElement, 0]", "[foreignDoc.documentElement, 1]", "[foreignDoc.head, 0]", "[foreignDoc.body, 1]", "[paras[0], 0]", "[paras[0], 1]", "[paras[0], 2]",
    "[paras[1], 0]", "[paras[1], 1]", "[paras[1], 2]", "[detachedPara1, 0]", "[detachedPara1, 1]", "[testDiv, 0]", "[testDiv, 3]", "[document, -1]", "[document, 0]", "[document, 1]", "[document, 2]",
    "[document, 3]", "[comment, -1]", "[comment, 0]", "[comment, 4]", "[comment, 96]", "[foreignDoc, 0]", "[foreignDoc, 1]", "[foreignComment, 2]", "[foreignTextNode, 0]", "[foreignTextNode, 36]",
    "[xmlDoc, -1]", "[xmlDoc, 0]", "[xmlDoc, 1]", "[xmlDoc, 5]", "[xmlComment, 0]", "[xmlComment, 4]", "[processingInstruction, 0]", "[processingInstruction, 5]", "[processingInstruction, 9]",
    "[detachedTextNode, 0]", "[detachedTextNode, 8]", "[detachedForeignTextNode, 0]", "[detachedForeignTextNode, 8]", "[detachedXmlTextNode, 0]", "[detachedXmlTextNode, 8]",
    "[detachedProcessingInstruction, 12]", "[detachedComment, 3]", "[detachedComment, 5]", "[detachedForeignComment, 0]", "[detachedForeignComment, 4]", "[detachedXmlComment, 2]", "[docfrag, 0]",
    "[foreignDocfrag, 0]", "[xmlDocfrag, 0]", "[doctype, 0]", "[doctype, -17]", "[doctype, 1]", "[foreignDoctype, 0]", "[xmlDoctype, 0]",
};

// --- fixture: dom/common.js setupRangeTests() ----------------------------------------------------------------------
struct Val {
  enum Kind { Null, NodeV, Num, Str } kind = Null;
  Node* node = nullptr;
  long long num = 0;
  String str;
};
struct Endpoints {
  Node* a = nullptr;
  long long ao = 0;
  Node* b = nullptr;
  long long bo = 0;
};
unsigned asUnsigned(long long v) { return static_cast<unsigned>(v); }  // WebIDL unsigned long wraparound

Document* ownerDoc(Node* n) { return n->isDocumentNode() ? static_cast<Document*>(n) : &n->document(); }
Node* furthestAncestor(Node* n) {
  while (n->parentNode()) n = n->parentNode();
  return n;
}

class Env {
 public:
  RefPtr<Document> base, doc, foreignDoc, xmlDoc;
  RefPtr<Selection> selection;
  Element* testDiv = nullptr;
  std::vector<Element*> paras;
  std::map<std::string, Node*> names;

  Env() {
    ExceptionState es;
    base = Document::createHTML();
    doc = base->implementation().createHTMLDocument("");
    selection = adoptRef(new Selection(*doc));
    testDiv = elem(*doc, "div");
    testDiv->setAttribute("id", "test", es);
    doc->body()->insertBefore(testDiv, doc->body()->firstChild(), es);
    for (int i = 0; i < 4; ++i) doc->body()->appendChild(elem(*doc, "div"), es);  // body.childNodes.length >= 5
    const char16_t* texts[] = {u"Äb̈c̈d̈ëf̈g̈ḧ\n", u"Ijklmnop\n", u"Qrstuvwx", u"Yzabcdef", u"Ghijklmn"};
    const char* ids[] = {"a", "b", "c", "d", "e"};
    for (int i = 0; i < 5; ++i) {
      Element* p = elem(*doc, "p");
      p->setAttribute("id", ids[i], es);
      if (i == 1 || i == 3 || i == 4) p->setAttribute("style", "display:none", es);
      p->setTextContent(String(texts[i]), es);
      testDiv->appendChild(p, es);
      paras.push_back(p);
    }
    RefPtr<Document> xmlDocument = doc->implementation().createDocument(AtomicString::null(), String(), nullptr, es);
    Element* p5 = elem(*doc, "p");
    p5->appendChild(xmlDocument->createCDATASection("1234", es), es);
    p5->appendChild(xmlDocument->createCDATASection("5678", es), es);
    p5->appendChild(doc->createTextNode("9012"), es);
    testDiv->appendChild(p5, es);
    paras.push_back(p5);
    Element* dp1 = elem(*doc, "p");
    dp1->appendChild(doc->createTextNode("Opqrstuv"), es);
    Element* dp2 = elem(*doc, "p");
    dp2->appendChild(doc->createTextNode("Wxyzabcd"), es);
    Element* detachedDiv = elem(*doc, "div");
    detachedDiv->appendChild(dp1, es);
    detachedDiv->appendChild(dp2, es);
    foreignDoc = doc->implementation().createHTMLDocument("");
    Element* fp1 = elem(*foreignDoc, "p");
    fp1->appendChild(foreignDoc->createTextNode("Efghijkl"), es);
    Element* fp2 = elem(*foreignDoc, "p");
    fp2->appendChild(foreignDoc->createTextNode("Mnopqrst"), es);
    foreignDoc->body()->appendChild(fp1, es);
    foreignDoc->body()->appendChild(fp2, es);
    RefPtr<DocumentType> xmlDoctype = doc->implementation().createDocumentType("qorflesnorf", "abcde", "x\"'y", es);
    xmlDoc = doc->implementation().createDocument(AtomicString::null(), String(), xmlDoctype.get(), es);
    Element* detachedXmlElement = elem(*xmlDoc, "everyone-hates-hyphenated-element-names");
    Text* detachedTextNode = keep(doc->createTextNode("Uvwxyzab"));
    Text* detachedForeignTextNode = keep(foreignDoc->createTextNode("Cdefghij"));
    Text* detachedXmlTextNode = keep(xmlDoc->createTextNode("Klmnopqr"));
    ProcessingInstruction* detachedPI = keep(xmlDoc->createProcessingInstruction("whippoorwill", "chirp chirp chirp", es));
    Comment* detachedComment = keep(doc->createComment("Stuvwxyz"));
    Comment* detachedForeignComment = keep(foreignDoc->createComment(String(u"אריה יהודה")));
    Comment* detachedXmlComment = keep(xmlDoc->createComment(String(u"בן חיים אליעזר")));
    DocumentFragment* docfrag = keep(doc->createDocumentFragment());
    DocumentFragment* foreignDocfrag = keep(foreignDoc->createDocumentFragment());
    DocumentFragment* xmlDocfrag = keep(xmlDoc->createDocumentFragment());
    Element* xmlElement = elem(*xmlDoc, "igiveuponcreativenames");
    Text* xmlTextNode = keep(xmlDoc->createTextNode("do re mi fa so la ti"));
    xmlElement->appendChild(xmlTextNode, es);
    ProcessingInstruction* pi = keep(xmlDoc->createProcessingInstruction(
        "somePI", "Did you know that \":syn sync fromstart\" is very useful when using vim to edit large amounts of JavaScript embedded in HTML?", es));
    xmlDoc->appendChild(xmlElement, es);
    xmlDoc->appendChild(pi, es);
    Comment* xmlComment = keep(xmlDoc->createComment(
        "I maliciously created a comment that will break incautious XML serializers, but Firefox threw an exception, so all I got was this lousy T-shirt"));
    xmlDoc->appendChild(xmlComment, es);
    Comment* comment = keep(doc->createComment("Alphabet soup?"));
    testDiv->appendChild(comment, es);
    Comment* foreignComment = keep(foreignDoc->createComment(
        "\"Commenter\" and \"commentator\" mean different things.  I've seen non-native speakers trip up on this."));
    foreignDoc->appendChild(foreignComment, es);
    Text* foreignTextNode = keep(foreignDoc->createTextNode(
        "I admit that I harbor doubts about whether we really need so many things to test, but it's too late to stop now."));
    foreignDoc->body()->appendChild(foreignTextNode, es);
    names = {{"document", doc.get()}, {"testDiv", testDiv}, {"detachedDiv", detachedDiv}, {"detachedPara1", dp1}, {"detachedPara2", dp2},
             {"foreignDoc", foreignDoc.get()}, {"foreignPara1", fp1}, {"foreignPara2", fp2}, {"xmlDoc", xmlDoc.get()},
             {"xmlElement", xmlElement}, {"detachedXmlElement", detachedXmlElement}, {"detachedTextNode", detachedTextNode},
             {"foreignTextNode", foreignTextNode}, {"detachedForeignTextNode", detachedForeignTextNode}, {"xmlTextNode", xmlTextNode},
             {"detachedXmlTextNode", detachedXmlTextNode}, {"processingInstruction", pi}, {"detachedProcessingInstruction", detachedPI},
             {"comment", comment}, {"detachedComment", detachedComment}, {"foreignComment", foreignComment},
             {"detachedForeignComment", detachedForeignComment}, {"xmlComment", xmlComment}, {"detachedXmlComment", detachedXmlComment},
             {"docfrag", docfrag}, {"foreignDocfrag", foreignDocfrag}, {"xmlDocfrag", xmlDocfrag}, {"doctype", doc->doctype()},
             {"foreignDoctype", foreignDoc->doctype()}, {"xmlDoctype", xmlDoctype.get()}};
    held_.push_back(xmlDocument);
    held_.push_back(xmlDoctype);
  }

  // Evaluates the JS-ish expressions used by the WPT tables: names, paras[i], .firstChild/.lastChild/..., .length,
  // .childNodes.length, string literals, integers and a trailing "- n" / "+ n".
  Val eval(std::string e) {
    Val v;
    trim(e);
    if (e == "null") return v;
    if (e.size() >= 2 && e.front() == '"') {
      v.kind = Val::Str;
      v.str = String(e.substr(1, e.size() - 2).c_str());
      return v;
    }
    long long delta = 0;
    size_t op = e.find_last_of("+-");
    if (op != std::string::npos && op > 0 && e[op - 1] == ' ') {
      delta = std::stoll(e.substr(op + 1)) * (e[op] == '-' ? -1 : 1);
      e = e.substr(0, op);
      trim(e);
    }
    if (e.find_first_not_of("-0123456789") == std::string::npos) {
      v.kind = Val::Num;
      v.num = std::stoll(e);
      return v;
    }
    size_t i = 0;
    while (i < e.size() && (isalnum(static_cast<unsigned char>(e[i])) || e[i] == '_')) ++i;
    std::string name = e.substr(0, i);
    bool viaChildNodes = false;
    if (name == "paras") {
      size_t close = e.find(']', i);
      v.node = paras.at(std::stoul(e.substr(i + 1, close - i - 1)));
      i = close + 1;
    } else {
      auto it = names.find(name);
      if (it == names.end()) return v;
      v.node = it->second;
    }
    v.kind = Val::NodeV;
    while (i < e.size() && v.kind != Val::Null) {
      size_t j = e.find_first_of(".", i + 1);
      std::string prop = e.substr(i + 1, (j == std::string::npos ? e.size() : j) - i - 1);
      i = j == std::string::npos ? e.size() : j;
      Node* n = v.node;
      if (prop == "childNodes") { viaChildNodes = true; continue; }
      if (prop == "length") {
        v.kind = Val::Num;
        v.num = viaChildNodes ? static_cast<long long>(n->childCount()) : n->isCharacterDataNode() ? static_cast<CharacterData*>(n)->length() : 0;
        continue;
      }
      if (prop == "data" || prop == "nodeValue") { v.kind = Val::Str; v.str = n->nodeValue(); continue; }
      if (prop == "textContent") { v.kind = Val::Str; v.str = n->textContent(); continue; }
      Node* r = nullptr;
      if (prop == "firstChild") r = n->firstChild();
      else if (prop == "lastChild") r = n->lastChild();
      else if (prop == "parentNode") r = n->parentNode();
      else if (prop == "nextSibling") r = n->nextSibling();
      else if (prop == "previousSibling") r = n->previousSibling();
      else if (prop == "documentElement") r = static_cast<Document*>(n)->documentElement();
      else if (prop == "head") r = static_cast<Document*>(n)->head();
      else if (prop == "body") r = static_cast<Document*>(n)->body();
      else if (prop == "doctype") r = static_cast<Document*>(n)->doctype();
      v.node = r;
      if (!r) v.kind = Val::Null;
    }
    if (v.kind == Val::Num) v.num += delta;
    return v;
  }
  Node* node(const std::string& e) { return eval(e).node; }
  // "[a, n, b, m]" or "[]" (empty)
  bool endpoints(const std::string& list, Endpoints& out) {
    std::string s = list.substr(1, list.size() - 2);
    if (s.empty()) return false;
    std::vector<std::string> parts;
    size_t from = 0;
    for (size_t k = 0; k <= s.size(); ++k)
      if (k == s.size() || s[k] == ',') {
        parts.push_back(s.substr(from, k - from));
        from = k + 1;
      }
    out.a = node(parts[0]);
    out.ao = eval(parts[1]).num;
    if (parts.size() > 3) {
      out.b = node(parts[2]);
      out.bo = eval(parts[3]).num;
    }
    return true;
  }
  RefPtr<Range> range(const Endpoints& ep) {
    RefPtr<Range> r = ownerDoc(ep.a)->createRange();
    ExceptionState es;
    r->setStart(*ep.a, asUnsigned(ep.ao), es);
    r->setEnd(*ep.b, asUnsigned(ep.bo), es);
    return es.hadException() ? nullptr : r;
  }
  RefPtr<Range> range(const std::string& list) {
    Endpoints ep;
    return endpoints(list, ep) ? range(ep) : nullptr;
  }
  Element* elem(Document& d, const char* tag) {
    ExceptionState es;
    RefPtr<Element> e = d.createElement(AtomicString(tag), es);
    held_.push_back(e);
    return e.get();
  }
  template <typename T>
  T* keep(RefPtr<T> p) {
    held_.push_back(p);
    return p.get();
  }
  bool isInMainDocument(Node* n) const { return n && n->shadowIncludingRoot() == doc.get(); }

 private:
  static void trim(std::string& s) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
  }
  std::vector<RefPtr<Node>> held_;
};

std::vector<std::string> concat(std::vector<std::string> a, const std::vector<std::string>& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
const std::vector<std::string> kRanges = concat(kRangesShort, kRangesExtra);
const std::vector<std::string> kNodes = concat(kNodesShort, kNodesExtra);

// --- reference oracles (dom/common.js) ---------------------------------------------------------------------------
unsigned nodeLen(Node* n) { return n->isDocumentTypeNode() ? 0 : n->isCharacterDataNode() ? static_cast<CharacterData*>(n)->length() : n->isAttributeNode() ? 0 : static_cast<unsigned>(n->childCount()); }
unsigned indexOf(Node* n) { return n->parentNode() ? NodeTraversal::index(*n) : 0; }
bool isAncestorContainer(Node* a, Node* b) { return a == b || (b->compareDocumentPosition(*a) & 8); }
Node* nextNodeDescendants(Node* n) {
  while (n && !n->nextSibling()) n = n->parentNode();
  return n ? n->nextSibling() : nullptr;
}
Node* nextNode(Node* n) { return n->hasChildNodes() ? n->firstChild() : nextNodeDescendants(n); }
// "before" = -1, "equal" = 0, "after" = 1
int getPosition(Node* a, long long oa, Node* b, long long ob) {
  if (a == b) return oa == ob ? 0 : oa < ob ? -1 : 1;
  if (b->compareDocumentPosition(*a) & 4) {  // a follows b
    int pos = getPosition(b, ob, a, oa);
    if (pos < 0) return 1;
    if (pos > 0) return -1;
  }
  if (b->compareDocumentPosition(*a) & 8) {  // a is an ancestor of b
    Node* child = b;
    while (child->parentNode() != a) child = child->parentNode();
    if (static_cast<long long>(indexOf(child)) < oa) return 1;
  }
  return -1;
}
bool isContained(Node* n, Range& r) {
  return furthestAncestor(n) == furthestAncestor(r.startContainer()) && getPosition(n, 0, r.startContainer(), r.startOffset()) == 1 &&
         getPosition(n, nodeLen(n), r.endContainer(), r.endOffset()) == -1;
}
bool isPartiallyContained(Node* n, Range& r) {
  bool c1 = isAncestorContainer(n, r.startContainer()), c2 = isAncestorContainer(n, r.endContainer());
  return c1 != c2;
}
std::string indexPath(Node* n) {
  std::string s;
  for (; n; n = n->parentNode()) s = std::to_string(indexOf(n)) + "-" + s;
  return s;
}

// Port of myExtractContents/myCloneContents (extract = true removes what it copies). Returns an error code or kNone.
int myContents(Range& range, bool extract, RefPtr<DocumentFragment>& out) {
  Document* ownerDocument = ownerDoc(range.startContainer());
  RefPtr<DocumentFragment> frag = ownerDocument->createDocumentFragment();
  out = frag;
  Node* sn = range.startContainer();
  Node* en = range.endContainer();
  unsigned so = range.startOffset(), eo = range.endOffset();
  ExceptionState es;
  if (sn == en && so == eo) return kNone;
  if (sn == en && sn->isCharacterDataNode()) {
    RefPtr<Node> clone = sn->cloneNode(false);
    static_cast<CharacterData*>(clone.get())->setData(static_cast<CharacterData*>(sn)->substringData(so, eo - so, es));
    frag->appendChild(clone, es);
    if (extract) static_cast<CharacterData*>(sn)->deleteData(so, eo - so, es);
    return kNone;
  }
  Node* common = sn;
  while (!isAncestorContainer(common, en)) common = common->parentNode();
  Node* firstPartial = nullptr;
  Node* lastPartial = nullptr;
  if (!isAncestorContainer(sn, en))
    for (Node* c = common->firstChild(); c; c = c->nextSibling())
      if (isPartiallyContained(c, range)) { firstPartial = c; break; }
  if (!isAncestorContainer(en, sn))
    for (Node* c = common->lastChild(); c; c = c->previousSibling())
      if (isPartiallyContained(c, range)) { lastPartial = c; break; }
  std::vector<RefPtr<Node>> contained;
  for (Node* c = common->firstChild(); c; c = c->nextSibling())
    if (isContained(c, range)) {
      if (c->isDocumentTypeNode()) return kHierarchy;
      contained.push_back(c);
    }
  Node* newNode;
  unsigned newOffset;
  if (isAncestorContainer(sn, en)) {
    newNode = sn;
    newOffset = so;
  } else {
    Node* ref = sn;
    while (ref->parentNode() && !isAncestorContainer(ref->parentNode(), en)) ref = ref->parentNode();
    newNode = ref->parentNode();
    newOffset = 1 + indexOf(ref);
  }
  auto sub = [&](Node* cn, Node* subStart, unsigned subStartOffset, Node* subEnd, unsigned subEndOffset, Node* clone) {
    RefPtr<Range> subrange = ownerDocument->createRange();
    subrange->setStart(*subStart, subStartOffset, es);
    subrange->setEnd(*subEnd, subEndOffset, es);
    RefPtr<DocumentFragment> subfrag;
    myContents(*subrange, extract, subfrag);
    while (subfrag->firstChild()) clone->appendChild(subfrag->firstChild(), es);
    (void)cn;
  };
  if (firstPartial && firstPartial->isCharacterDataNode()) {
    RefPtr<Node> clone = sn->cloneNode(false);
    CharacterData* cd = static_cast<CharacterData*>(sn);
    static_cast<CharacterData*>(clone.get())->setData(cd->substringData(so, nodeLen(sn) - so, es));
    frag->appendChild(clone, es);
    if (extract) cd->deleteData(so, nodeLen(sn) - so, es);
  } else if (firstPartial) {
    RefPtr<Node> clone = firstPartial->cloneNode(false);
    frag->appendChild(clone, es);
    sub(firstPartial, sn, so, firstPartial, nodeLen(firstPartial), clone.get());
  }
  for (auto& c : contained) frag->appendChild(extract ? c : c->cloneNode(true), es);
  if (lastPartial && lastPartial->isCharacterDataNode()) {
    RefPtr<Node> clone = en->cloneNode(false);
    CharacterData* cd = static_cast<CharacterData*>(en);
    static_cast<CharacterData*>(clone.get())->setData(cd->substringData(0, eo, es));
    frag->appendChild(clone, es);
    if (extract) cd->deleteData(0, eo, es);
  } else if (lastPartial) {
    RefPtr<Node> clone = lastPartial->cloneNode(false);
    frag->appendChild(clone, es);
    sub(lastPartial, lastPartial, 0, en, eo, clone.get());
  }
  if (extract) {
    range.setStart(*newNode, newOffset, es);
    range.setEnd(*newNode, newOffset, es);
  }
  return kNone;
}

// Port of myInsertNode (step 6 "ensure pre-insertion validity" is the engine's own check, which is dom-core's).
int myInsertNode(Range& range, Node* node) {
  Node* sn = range.startContainer();
  ExceptionState es;
  if (sn->nodeType() == NodeType::ProcessingInstruction || sn->nodeType() == NodeType::Comment || (sn->isTextNode() && !sn->parentNode()) || sn == node)
    return kHierarchy;
  Node* ref = nullptr;
  if (sn->isTextNode()) ref = sn;
  else if (range.startOffset() < nodeLen(sn)) ref = NodeTraversal::childAt(static_cast<ContainerNode&>(*sn), range.startOffset());
  Node* parent = ref ? ref->parentNode() : sn;
  if (!parent->isContainerNode()) return kHierarchy;
  if (!static_cast<ContainerNode*>(parent)->checkPreInsertionValidity(*node, ref, es)) return static_cast<int>(es.code());
  RefPtr<Node> refHold;
  if (sn->isTextNode()) {
    refHold = static_cast<Text*>(sn)->splitText(range.startOffset(), es);
    ref = refHold.get();
  }
  if (node == ref) ref = ref->nextSibling();
  if (node->parentNode()) node->parentNode()->removeChild(*node, es);
  unsigned newOffset = ref ? indexOf(ref) : nodeLen(parent);
  newOffset += node->isDocumentFragment() ? nodeLen(node) : 1;
  parent->insertBefore(node, ref, es);
  if (range.startContainer() == range.endContainer() && range.startOffset() == range.endOffset()) range.setEnd(*parent, newOffset, es);
  return es.hadException() ? static_cast<int>(es.code()) : kNone;
}

// All nodes of the tree containing `n`, in tree order (the "actualAllNodes" list of the WPT tests).
std::vector<RefPtr<Node>> allNodes(Node* n) {
  std::vector<RefPtr<Node>> out;
  for (Node* x = furthestAncestor(n); x; x = nextNode(x)) out.push_back(x);
  return out;
}
std::vector<Node*> rootsOf(const std::vector<RefPtr<Node>>& nodes) {
  std::vector<Node*> roots;
  for (auto& n : nodes)
    if (!n->parentNode()) roots.push_back(n.get());
  return roots;
}
// Same-shape comparison of the result of an actual operation (env a) and the oracle (env b).
void expectSameTrees(const std::vector<RefPtr<Node>>& na, const std::vector<RefPtr<Node>>& nb, const std::string& what) {
  std::vector<Node*> ra = rootsOf(na), rb = rootsOf(nb);
  CK_EQ(ra.size(), rb.size()) << what << ": different number of pieces";
  for (size_t i = 0; i < ra.size() && i < rb.size(); ++i) { CK_TRUE(ra[i]->isEqualNode(rb[i])) << what << ": tree " << i << " differs"; }
}
void expectSamePosition(Range& a, Range& b, const std::string& what) {
  CK_EQ(a.startOffset(), b.startOffset()) << what;
  CK_EQ(a.endOffset(), b.endOffset()) << what;
  CK_TRUE(a.startContainer()->isEqualNode(b.startContainer())) << what << ": start container";
  CK_TRUE(a.endContainer()->isEqualNode(b.endContainer())) << what << ": end container";
  CK_EQ(indexPath(a.startContainer()), indexPath(b.startContainer())) << what << ": start container path";
  CK_EQ(indexPath(a.endContainer()), indexPath(b.endContainer())) << what << ": end container path";
}

}  // namespace

// === dom/ranges/Range-attributes.html, Range-constructor.html, Range-detach.html [wpt 3d98b9b]
TEST(RangeWpt, AttributesConstructorDetach) {
  Env e;
  RefPtr<Range> r = e.doc->createRange();
  CK_EQ(r->startContainer(), e.doc.get());
  CK_EQ(r->endContainer(), e.doc.get());
  CK_EQ(r->startOffset(), 0u);
  CK_EQ(r->endOffset(), 0u);
  CK_TRUE(r->collapsed());
  r->detach();
  r->detach();  // Range-detach.html: detach() twice is a no-op
  CK_EQ(r->startContainer(), e.doc.get());
  CK_EQ(r->endOffset(), 0u);
  CK_TRUE(r->collapsed());
  RefPtr<Range> c = Range::create(*e.doc);  // Range-constructor.html: new Range()
  CK_EQ(c->startContainer(), e.doc.get());
  CK_EQ(c->endContainer(), e.doc.get());
  CK_EQ(c->startOffset(), 0u);
  CK_EQ(c->endOffset(), 0u);
  CK_TRUE(c->collapsed());
  CK_EQ(c->commonAncestorContainer(), e.doc.get());
  ++gCases;
}

// === dom/ranges/Range-collapse.html [wpt 3d98b9b]
TEST(RangeWpt, Collapse) {
  for (const std::string& spec : kRanges)
    for (int toStart = 0; toStart < 2; ++toStart) {  // the "toStart omitted" case is the IDL default (false) of the binding
      Env e;
      RefPtr<Range> r = e.range(spec);
      ASSERT_TRUE(r) << spec;
      Node* expectedContainer = toStart ? r->startContainer() : r->endContainer();
      unsigned expectedOffset = toStart ? r->startOffset() : r->endOffset();
      CK_EQ(r->collapsed(), r->startContainer() == r->endContainer() && r->startOffset() == r->endOffset());
      r->collapse(toStart != 0);
      CK_EQ(r->startContainer(), expectedContainer) << spec;
      CK_EQ(r->endContainer(), expectedContainer) << spec;
      CK_EQ(r->startOffset(), expectedOffset) << spec;
      CK_EQ(r->endOffset(), expectedOffset) << spec;
      CK_TRUE(r->collapsed()) << spec;
      ++gCases;
    }
}

// === dom/ranges/Range-commonAncestorContainer.html and -2.html [wpt 3d98b9b]
TEST(RangeWpt, CommonAncestorContainer) {
  Env e;
  RefPtr<Range> detached = e.doc->createRange();
  detached->detach();
  CK_EQ(detached->commonAncestorContainer(), e.doc.get());  // -2.html "Detached Range"
  for (const std::string& spec : kRanges) {
    Env env;
    RefPtr<Range> r = env.range(spec);
    ASSERT_TRUE(r);
    Node* container = r->startContainer();
    while (container != r->endContainer() && !(r->endContainer()->compareDocumentPosition(*container) & 8)) container = container->parentNode();
    CK_EQ(r->commonAncestorContainer(), container) << spec;
    ++gCases;
  }
  // -2.html "Normal Ranges"
  RefPtr<DocumentFragment> df = e.doc->createDocumentFragment();
  ExceptionState es;
  RefPtr<Element> foo = e.doc->createElement(AtomicString("foo"), es), bar = e.doc->createElement(AtomicString("bar"), es);
  df->appendChild(foo, es);
  foo->appendChild(e.doc->createTextNode("Foo"), es);
  df->appendChild(bar, es);
  bar->appendChild(e.doc->createComment("Bar"), es);
  struct T { Node* sn; unsigned so; Node* en; unsigned eo; Node* cac; } tests[] = {
      {foo.get(), 0, bar.get(), 0, df.get()}, {foo.get(), 0, foo->firstChild(), 3, foo.get()},
      {foo->firstChild(), 0, bar.get(), 0, df.get()}, {foo->firstChild(), 3, bar->firstChild(), 2, df.get()}};
  for (const T& t : tests) {
    RefPtr<Range> r = e.doc->createRange();
    r->setStart(*t.sn, t.so, es);
    r->setEnd(*t.en, t.eo, es);
    CK_EQ(r->commonAncestorContainer(), t.cac);
    ++gCases;
  }
}

// === dom/ranges/Range-compareBoundaryPoints.html [wpt 3d98b9b]
TEST(RangeWpt, CompareBoundaryPoints) {
  Env e;
  std::vector<RefPtr<Range>> ranges, clones;
  for (const std::string& spec : kRangesShort) {
    RefPtr<Range> r = e.range(spec);
    ranges.push_back(r);
    clones.push_back(r ? r->cloneRange() : nullptr);
  }
  const Range::CompareHow hows[] = {Range::kStartToStart, Range::kStartToEnd, Range::kEndToEnd, Range::kEndToStart};
  for (size_t i = 0; i < ranges.size(); ++i)
    for (size_t j = 0; j <= clones.size(); ++j) {
      Range* r1 = ranges[i].get();
      Range* r2 = j == clones.size() ? r1 : clones[j].get();
      ASSERT_TRUE(r1 && r2);
      for (Range::CompareHow how : hows) {
        ExceptionState es;
        short got = r1->compareBoundaryPointsWith(how, *r2, es);
        if (furthestAncestor(r1->startContainer()) != furthestAncestor(r2->startContainer())) {
          CK_EQ(static_cast<int>(es.code()), kWrongDoc);
          CK_TRUE(es.hadException());
        } else {
          bool thisStart = how == Range::kStartToStart || how == Range::kEndToStart;
          bool otherStart = how == Range::kStartToStart || how == Range::kStartToEnd;
          int expected = getPosition(thisStart ? r1->startContainer() : r1->endContainer(), thisStart ? r1->startOffset() : r1->endOffset(),
                                     otherStart ? r2->startContainer() : r2->endContainer(), otherStart ? r2->startOffset() : r2->endOffset());
          CK_FALSE(es.hadException());
          CK_EQ(static_cast<int>(got), expected) << i << "," << j << "," << static_cast<int>(how);
        }
        ++gCases;
      }
    }
  // invalid "how" values (the WebIDL conversion to unsigned short happens in the binding; the engine rejects > 3)
  for (int how : {4, 5, 6, 65535}) {
    ExceptionState es;
    ranges[0]->compareBoundaryPointsWith(static_cast<Range::CompareHow>(how), *ranges[0], es);
    CK_EQ(static_cast<int>(es.code()), kNotSupported);
  }
}

// === dom/ranges/Range-comparePoint.html, Range-comparePoint-2.html, Range-isPointInRange.html [wpt 3d98b9b]
TEST(RangeWpt, ComparePointAndIsPointInRange) {
  Env e;
  std::vector<RefPtr<Range>> ranges;
  for (const std::string& spec : kRanges) ranges.push_back(e.range(spec));
  for (const std::string& pt : kPoints) {
    Endpoints p;
    e.endpoints(pt, p);
    Node* node = p.a;
    long long offset = p.ao;
    unsigned normalized = asUnsigned(offset);
    for (size_t j = 0; j < ranges.size(); ++j) {
      RefPtr<Range> range = ranges[j]->cloneRange();
      // comparePoint()
      {
        ExceptionState es;
        short got = range->comparePoint(*node, normalized, es);
        if (furthestAncestor(node) != furthestAncestor(range->startContainer())) {
          CK_EQ(static_cast<int>(es.code()), kWrongDoc);
        } else if (node->isDocumentTypeNode()) {
          CK_EQ(static_cast<int>(es.code()), kInvalidNodeType);
        } else if (normalized > nodeLen(node)) {
          CK_EQ(static_cast<int>(es.code()), kIndexSize);
        } else if (getPosition(node, normalized, range->startContainer(), range->startOffset()) == -1) {
          CK_EQ(static_cast<int>(got), -1);
        } else if (getPosition(node, normalized, range->endContainer(), range->endOffset()) == 1) {
          CK_EQ(static_cast<int>(got), 1);
        } else {
          CK_EQ(static_cast<int>(got), 0);
        }
      }
      // isPointInRange()
      {
        ExceptionState es;
        bool got = range->isPointInRange(*node, normalized, es);
        if (furthestAncestor(node) != furthestAncestor(range->startContainer())) {
          CK_FALSE(got);
          CK_FALSE(es.hadException());
        } else if (node->isDocumentTypeNode()) {
          CK_EQ(static_cast<int>(es.code()), kInvalidNodeType);
        } else if (normalized > nodeLen(node)) {
          CK_EQ(static_cast<int>(es.code()), kIndexSize);
        } else if (getPosition(node, normalized, range->startContainer(), range->startOffset()) == -1 ||
                   getPosition(node, normalized, range->endContainer(), range->endOffset()) == 1) {
          CK_FALSE(got);
        } else {
          CK_TRUE(got);
        }
      }
      ++gCases;
    }
  }
  // Range-comparePoint-2.html
  RefPtr<Range> r = e.doc->createRange();
  ExceptionState es;
  CK_EQ(static_cast<int>(r->comparePoint(*e.doc->body(), 0, es)), 1);
  RefPtr<Document> other = e.doc->implementation().createHTMLDocument("tralala");
  CK_EQ(codeOf([&](ExceptionState& s) { r->comparePoint(*other->body(), 0, s); }), kWrongDoc);
}

// === dom/ranges/Range-intersectsNode.html and -2.html [wpt 3d98b9b]
TEST(RangeWpt, IntersectsNode) {
  Env e;
  std::vector<RefPtr<Range>> ranges;
  for (const std::string& spec : kRanges) ranges.push_back(e.range(spec));
  for (const std::string& nodeExpr : kNodes) {
    Node* node = e.node(nodeExpr);
    for (auto& base : ranges) {
      RefPtr<Range> range = base->cloneRange();
      bool got = range->intersectsNode(*node);
      if (furthestAncestor(node) != furthestAncestor(range->startContainer())) {
        CK_FALSE(got);
      } else if (!node->parentNode()) {
        CK_TRUE(got);
      } else {
        unsigned offset = indexOf(node);
        bool expected = getPosition(node->parentNode(), offset, range->endContainer(), range->endOffset()) == -1 &&
                        getPosition(node->parentNode(), offset + 1, range->startContainer(), range->startOffset()) == 1;
        CK_EQ(got, expected) << nodeExpr;
      }
      ++gCases;
    }
  }
  // -2.html (crbug.com/822510): <div id=div><span id=s0></span><span id=s1></span><span id=s2></span></div>
  ExceptionState es;
  RefPtr<Element> div = e.doc->createElement(AtomicString("div"), es);
  RefPtr<Element> s[3];
  for (auto& x : s) {
    x = e.doc->createElement(AtomicString("span"), es);
    div->appendChild(x, es);
  }
  RefPtr<Range> range = Range::create(*e.doc);
  for (unsigned k = 0; k < 3; ++k) {
    range->setStart(*div, k, es);
    range->setEnd(*div, k + 1, es);
    for (unsigned m = 0; m < 3; ++m) CK_EQ(range->intersectsNode(*s[m]), m == k);
  }
  ++gCases;
}

// === dom/ranges/Range-selectNode.html [wpt 3d98b9b]
TEST(RangeWpt, SelectNode) {
  Env e;
  RefPtr<Range> range = e.doc->createRange(), foreignRange = e.foreignDoc->createRange(), xmlRange = e.xmlDoc->createRange();
  std::vector<Node*> nodes;
  std::function<void(Node*)> walk = [&](Node* n) {
    nodes.push_back(n);
    for (Node* c = n->firstChild(); c; c = c->nextSibling()) walk(c);
  };
  walk(e.doc.get());
  walk(e.foreignDoc.get());
  walk(e.node("detachedDiv"));
  for (const char* name : {"xmlDoc", "xmlElement", "detachedTextNode", "foreignTextNode", "xmlTextNode", "processingInstruction", "comment",
                           "foreignComment", "xmlComment", "docfrag", "foreignDocfrag", "xmlDocfrag"})
    walk(e.node(name));
  for (Node* node : nodes)
    for (Range* r : {range.get(), foreignRange.get(), xmlRange.get()}) {
      ExceptionState es;
      if (!node->parentNode()) {
        CK_EQ(codeOf([&](ExceptionState& s) { r->selectNode(*node, s); }), kInvalidNodeType);
      } else {
        unsigned index = indexOf(node);
        r->selectNode(*node, es);
        CK_EQ(r->startContainer(), node->parentNode());
        CK_EQ(r->endContainer(), node->parentNode());
        CK_EQ(r->startOffset(), index);
        CK_EQ(r->endOffset(), index + 1);
      }
      if (node->isDocumentTypeNode()) {
        CK_EQ(codeOf([&](ExceptionState& s) { r->selectNodeContents(*node, s); }), kInvalidNodeType);
      } else {
        r->selectNodeContents(*node, es);
        CK_EQ(r->startContainer(), node);
        CK_EQ(r->endContainer(), node);
        CK_EQ(r->startOffset(), 0u);
        CK_EQ(r->endOffset(), nodeLen(node));
      }
      ++gCases;
    }
}

// === dom/ranges/Range-set.html [wpt 3d98b9b]
namespace {
void testSetStart(Range& range, Node* node, long long offset, bool isStart) {
  unsigned u = asUnsigned(offset);
  ExceptionState es;
  if (node->isDocumentTypeNode()) {
    RefPtr<Range> r = range.cloneRange();
    if (isStart) r->setStart(*node, u, es); else r->setEnd(*node, u, es);
    CK_EQ(static_cast<int>(es.code()), kInvalidNodeType);
    return;
  }
  if (offset < 0 || u > nodeLen(node)) {
    RefPtr<Range> r = range.cloneRange();
    if (isStart) r->setStart(*node, u, es); else r->setEnd(*node, u, es);
    CK_EQ(static_cast<int>(es.code()), kIndexSize);
    return;
  }
  RefPtr<Range> n = range.cloneRange();
  ExceptionState ignore;
  bool differentRoot = furthestAncestor(node) != furthestAncestor(range.startContainer());
  short cmp = differentRoot ? 0 : range.comparePoint(*node, u, ignore);
  if (isStart) {
    n->setStart(*node, u, es);
    CK_EQ(n->startContainer(), node);
    CK_EQ(n->startOffset(), u);
    if (differentRoot || cmp > 0) {
      CK_EQ(n->endContainer(), node);
      CK_EQ(n->endOffset(), u);
    } else {
      CK_EQ(n->endContainer(), range.endContainer());
      CK_EQ(n->endOffset(), range.endOffset());
    }
  } else {
    n->setEnd(*node, u, es);
    if (differentRoot || cmp < 0) {
      CK_EQ(n->startContainer(), node);
      CK_EQ(n->startOffset(), u);
    } else {
      CK_EQ(n->startContainer(), range.startContainer());
      CK_EQ(n->startOffset(), range.startOffset());
    }
    CK_EQ(n->endContainer(), node);
    CK_EQ(n->endOffset(), u);
  }
}
}  // namespace

TEST(RangeWpt, SetStartAndEnd) {
  Env e;
  for (const std::string& spec : kRangesShort) {
    RefPtr<Range> range = e.range(spec);
    ASSERT_TRUE(range) << spec;
    for (const std::string& pt : kPoints) {
      Endpoints p;
      e.endpoints(pt, p);
      testSetStart(*range, p.a, p.ao, true);
      testSetStart(*range, p.a, p.ao, false);
      ++gCases;
    }
    for (const std::string& nodeExpr : kNodesShort) {
      Node* node = e.node(nodeExpr);
      // setStartBefore/After, setEndBefore/After
      for (int variant = 0; variant < 4; ++variant) {
        bool isStart = variant < 2, after = variant & 1;
        RefPtr<Range> probe = range->cloneRange();
        ExceptionState es;
        if (!node->parentNode()) {
          switch (variant) {
            case 0: probe->setStartBefore(*node, es); break;
            case 1: probe->setStartAfter(*node, es); break;
            case 2: probe->setEndBefore(*node, es); break;
            default: probe->setEndAfter(*node, es); break;
          }
          CK_EQ(static_cast<int>(es.code()), kInvalidNodeType);
          CK_EQ(probe->startContainer(), range->startContainer());
        } else {
          switch (variant) {
            case 0: probe->setStartBefore(*node, es); break;
            case 1: probe->setStartAfter(*node, es); break;
            case 2: probe->setEndBefore(*node, es); break;
            default: probe->setEndAfter(*node, es); break;
          }
          RefPtr<Range> expected = range->cloneRange();
          ExceptionState es2;
          unsigned idx = indexOf(node) + (after ? 1 : 0);
          if (isStart) expected->setStart(*node->parentNode(), idx, es2); else expected->setEnd(*node->parentNode(), idx, es2);
          CK_EQ(static_cast<int>(es.code()), static_cast<int>(es2.code()));
          CK_EQ(probe->startContainer(), expected->startContainer());
          CK_EQ(probe->startOffset(), expected->startOffset());
          CK_EQ(probe->endContainer(), expected->endContainer());
          CK_EQ(probe->endOffset(), expected->endOffset());
        }
        ++gCases;
      }
    }
  }
}

// === dom/ranges/Range-cloneRange.html [wpt 3d98b9b]
TEST(RangeWpt, CloneRange) {
  {
    Env e;
    RefPtr<Range> detached = e.doc->createRange();
    detached->detach();
    RefPtr<Range> c = detached->cloneRange();
    CK_EQ(c->startContainer(), detached->startContainer());
    CK_EQ(c->startOffset(), detached->startOffset());
    CK_EQ(c->endContainer(), detached->endContainer());
    CK_EQ(c->endOffset(), detached->endOffset());
  }
  for (const std::string& spec : kRanges) {
    Env e;
    Endpoints ep;
    e.endpoints(spec, ep);
    Document* od = ownerDoc(ep.a);
    RefPtr<Range> range = od->createRange();
    CK_EQ(range->startContainer(), od);
    CK_EQ(range->endContainer(), od);
    CK_EQ(range->startOffset(), 0u);
    CK_EQ(range->endOffset(), 0u);
    ExceptionState es;
    range->setStart(*ep.a, asUnsigned(ep.ao), es);
    range->setEnd(*ep.b, asUnsigned(ep.bo), es);
    CK_EQ(range->startContainer(), ep.a);
    CK_EQ(range->endContainer(), ep.b);
    RefPtr<Range> cloned = range->cloneRange();
    CK_EQ(cloned->startContainer(), range->startContainer());
    CK_EQ(cloned->startOffset(), range->startOffset());
    CK_EQ(cloned->endContainer(), range->endContainer());
    CK_EQ(cloned->endOffset(), range->endOffset());
    RefPtr<Text> t1 = od->createTextNode("testing"), t2 = od->createTextNode("testing with different length");
    range->setStart(*t1, 1, es);
    range->setEnd(*t1, 2, es);
    CK_EQ(cloned->startContainer(), ep.a);
    CK_EQ(cloned->startOffset(), asUnsigned(ep.ao));
    CK_EQ(cloned->endContainer(), ep.b);
    CK_EQ(cloned->endOffset(), asUnsigned(ep.bo));
    cloned->setStart(*t2, 3, es);
    cloned->setStart(*t2, 4, es);
    CK_EQ(range->startContainer(), t1.get());
    CK_EQ(range->startOffset(), 1u);
    CK_EQ(range->endContainer(), t1.get());
    CK_EQ(range->endOffset(), 2u);
    ++gCases;
  }
}

// === dom/ranges/Range-stringifier.html [wpt 3d98b9b]
TEST(RangeWpt, Stringifier) {
  Env e;
  ExceptionState es;
  Document& doc = *e.doc;
  Element* body = doc.body();
  while (body->firstChild()) body->removeChild(*body->firstChild(), es);
  const char* ids[] = {"test", "another", "last"};
  const char* texts[] = {"Test div", "Another div", "Last div"};
  RefPtr<Element> divs[3];
  for (int i = 0; i < 3; ++i) {
    body->appendChild(doc.createTextNode("\n"), es);
    divs[i] = doc.createElement(AtomicString("div"), es);
    divs[i]->setAttribute("id", ids[i], es);
    divs[i]->appendChild(doc.createTextNode(texts[i]), es);
    body->appendChild(divs[i], es);
  }
  body->appendChild(doc.createTextNode("\n"), es);
  RefPtr<Range> r = Range::create(doc);
  r->selectNodeContents(*divs[0], es);
  CK_FALSE(r->collapsed());
  CK_EQ(r->toString(), divs[0]->textContent());
  Node* textNode = divs[0]->firstChild();
  r->setStart(*textNode, 5, es);
  r->setEnd(*textNode, 7, es);
  CK_FALSE(r->collapsed());
  CK_EQ(r->toString(), String("di"));
  r->setStart(*divs[0], 0, es);
  r->setEnd(*divs[1], 0, es);
  CK_EQ(r->toString(), String("Test div\n"));
  r->setStart(*textNode, 5, es);
  r->setEnd(*divs[2]->firstChild(), 4, es);
  CK_EQ(r->toString(), String("div\nAnother div\n" "Last"));
  ++gCases;
}

// === dom/ranges/StaticRange-constructor.html [wpt 3d98b9b]
TEST(RangeWpt, StaticRangeConstructor) {
  Env e;
  ExceptionState es;
  Element* testDiv = e.testDiv;
  Node* testText = testDiv->firstChild()->firstChild();  // a Text node
  auto make = [&](Node* sn, unsigned so, Node* en, unsigned eo) {
    ExceptionState s;
    RefPtr<StaticRange> r = StaticRange::create({sn, so}, {en, eo}, s);
    CK_FALSE(s.hadException());
    return r;
  };
  auto check = [&](Node* sn, unsigned so, Node* en, unsigned eo, bool collapsed) {
    RefPtr<StaticRange> r = make(sn, so, en, eo);
    ASSERT_TRUE(r);
    CK_EQ(r->startContainer(), sn);
    CK_EQ(r->startOffset(), so);
    CK_EQ(r->endContainer(), en);
    CK_EQ(r->endOffset(), eo);
    CK_EQ(r->collapsed(), collapsed);
    CK_FALSE(r->isLiveRange());
    ++gCases;
  };
  RefPtr<ProcessingInstruction> pi = e.doc->createProcessingInstruction("foo", "abc", es);
  RefPtr<Comment> comment = e.doc->createComment("abc");
  RefPtr<CDATASection> cdata = e.xmlDoc->createCDATASection("abc", es);
  RefPtr<DocumentFragment> frag = e.doc->createDocumentFragment();
  frag->appendChild(e.doc->createTextNode("a"), es);
  frag->appendChild(e.doc->createTextNode("b"), es);
  frag->appendChild(e.doc->createTextNode("c"), es);
  RefPtr<Text> standalone = e.doc->createTextNode("abc");
  RefPtr<Element> otherRoot = e.doc->createElement(AtomicString("div"), es);
  otherRoot->appendChild(e.doc->createTextNode("a"), es);
  otherRoot->appendChild(e.doc->createTextNode("b"), es);
  check(testDiv, 1, testDiv, 2, false);                      // Element container
  check(testText, 1, testText, 2, false);                    // Text container
  check(testDiv, 0, testText, 1, false);                     // Element start, Text end
  check(testText, 0, testDiv, 3, false);                     // Text start, Element end
  check(pi.get(), 1, pi.get(), 2, false);                    // ProcessingInstruction
  check(comment.get(), 1, comment.get(), 2, false);          // Comment
  check(cdata.get(), 1, cdata.get(), 2, false);              // CDATASection
  check(e.doc.get(), 0, e.doc.get(), 1, false);              // Document
  check(frag.get(), 0, frag.get(), 1, false);                // DocumentFragment
  check(testDiv, 0, testDiv, 0, true);                       // collapsed
  check(testDiv, 1, e.doc->body(), 0, false);                // inverted
  check(testDiv, 0, testDiv, 15, false);                     // offset greater than length
  check(standalone.get(), 1, standalone.get(), 2, false);    // standalone node
  check(testDiv, 1, otherRoot.get(), 2, false);              // disconnected trees
  check(e.doc.get(), 0, e.xmlDoc.get(), 0, false);           // disconnected documents
  // DocumentType and Attr containers throw InvalidNodeTypeError
  CK_EQ(codeOf([&](ExceptionState& s) { StaticRange::create({e.doc->doctype(), 0}, {e.doc->doctype(), 0}, s); }), kInvalidNodeType);
  RefPtr<Attr> attr = e.doc->createAttribute(AtomicString("id"), es);
  CK_EQ(codeOf([&](ExceptionState& s) { StaticRange::create({attr.get(), 0}, {attr.get(), 0}, s); }), kInvalidNodeType);
  // valid() (DOM §5.3)
  CK_TRUE(make(testDiv, 1, testDiv, 2)->valid());
  CK_TRUE(make(testDiv, 0, testDiv, 0)->valid());
  CK_FALSE(make(testDiv, 1, e.doc->body(), 0)->valid());              // start after end
  CK_FALSE(make(testDiv, 0, testDiv, 15)->valid());                   // offset past length
  CK_FALSE(make(testDiv, 1, otherRoot.get(), 2)->valid());            // different roots
  CK_TRUE(make(testDiv, 0, testText, 1)->valid());
  ++gCases;
}

// === dom/ranges/Range-extractContents.html, Range-cloneContents.html, Range-deleteContents.html [wpt 3d98b9b]
namespace {
// Port of myDeleteContents (Range-deleteContents.html).
void myDelete(Range& range) {
  Node* sn = range.startContainer();
  Node* en = range.endContainer();
  unsigned so = range.startOffset(), eo = range.endOffset();
  ExceptionState es;
  if (sn == en && so == eo) return;
  if (sn == en && sn->isCharacterDataNode()) {
    static_cast<CharacterData*>(sn)->deleteData(so, eo - so, es);
    return;
  }
  std::vector<RefPtr<Node>> nodesToRemove;
  Node* stop = nextNodeDescendants(en);
  for (Node* n = sn; n != stop; n = nextNode(n))
    if (isContained(n, range) && !(n->parentNode() && isContained(n->parentNode(), range))) nodesToRemove.push_back(n);
  Node* newNode;
  unsigned newOffset;
  if (sn == en || (en->compareDocumentPosition(*sn) & 8)) {
    newNode = sn;
    newOffset = so;
  } else {
    Node* ref = sn;
    while (ref->parentNode() && ref->parentNode() != en && !(en->compareDocumentPosition(*ref->parentNode()) & 8)) ref = ref->parentNode();
    newNode = ref->parentNode();
    newOffset = 1 + indexOf(ref);
  }
  if (sn->isCharacterDataNode()) static_cast<CharacterData*>(sn)->deleteData(so, nodeLen(sn) - so, es);
  for (auto& n : nodesToRemove) n->parentNode()->removeChild(*n, es);
  if (en->isCharacterDataNode()) static_cast<CharacterData*>(en)->deleteData(0, eo, es);
  range.setStart(*newNode, newOffset, es);
  range.setEnd(*newNode, newOffset, es);
}

// One WPT subtest triple (DOM / position / fragment) for range i: run `actual` on env A and the oracle on env B.
void testContents(const std::string& spec, int mode /*0 extract, 1 clone, 2 delete*/) {
  Env a, b;
  RefPtr<Range> ra = a.range(spec), rb = b.range(spec);
  ASSERT_TRUE(ra && rb) << spec;
  auto nodesA = allNodes(ra->startContainer()), nodesB = allNodes(rb->startContainer());
  RefPtr<DocumentFragment> expectedFrag, actualFrag;
  int expectedErr = kNone;
  if (mode == 2) {
    myDelete(*rb);
  } else {
    expectedErr = myContents(*rb, mode == 0, expectedFrag);
  }
  ExceptionState es;
  if (mode == 0) actualFrag = ra->extractContents(es);
  else if (mode == 1) actualFrag = ra->cloneContents(es);
  else ra->deleteContents(es);
  if (mode != 2 && expectedErr != kNone) {
    CK_EQ(es.hadException() ? static_cast<int>(es.code()) : kNone, expectedErr) << spec;
  } else {
    CK_FALSE(es.hadException()) << spec;
  }
  expectSameTrees(nodesA, nodesB, spec);
  if (expectedErr == kNone) {
    if (mode != 1) {
      CK_EQ(ra->startContainer(), ra->endContainer()) << spec;
      CK_EQ(ra->startOffset(), ra->endOffset()) << spec;
    }
    expectSamePosition(*ra, *rb, spec);
    if (mode != 2 && actualFrag && expectedFrag) { CK_TRUE(actualFrag->isEqualNode(expectedFrag.get())) << spec << ": returned fragment"; }
  }
  ++gCases;
}
}  // namespace

TEST(RangeWpt, ExtractContents) {
  Env e;
  RefPtr<Range> detached = e.doc->createRange();
  ExceptionState es;
  CK_EQ(detached->extractContents(es)->childCount(), 0u);  // "Detached Range"
  for (const std::string& spec : kRanges) testContents(spec, 0);
}
TEST(RangeWpt, CloneContents) {
  Env e;
  RefPtr<Range> detached = e.doc->createRange();
  ExceptionState es;
  CK_EQ(detached->cloneContents(es)->childCount(), 0u);
  for (const std::string& spec : kRanges) testContents(spec, 1);
}
TEST(RangeWpt, DeleteContents) {
  Env e;
  RefPtr<Range> detached = e.doc->createRange();
  ExceptionState es;
  detached->deleteContents(es);
  CK_FALSE(es.hadException());
  for (const std::string& spec : kRanges) testContents(spec, 2);
}

// === dom/ranges/Range-insertNode.html and Range-surroundContents.html [wpt 3d98b9b]
namespace {
void testInsertOrSurround(const std::string& rangeSpec, const std::string& nodeExpr, bool surround) {
  Env a, b;
  RefPtr<Range> ra = a.range(rangeSpec), rb = b.range(rangeSpec);
  Node* na = a.node(nodeExpr);
  Node* nb = b.node(nodeExpr);
  ASSERT_TRUE(ra && rb && na && nb) << rangeSpec << " / " << nodeExpr;
  std::vector<RefPtr<Node>> allA = allNodes(ra->startContainer()), allB = allNodes(rb->startContainer());
  std::vector<RefPtr<Node>> nodeTreeA = allNodes(na), nodeTreeB = allNodes(nb);
  int expected = kNone;
  if (!surround) {
    expected = myInsertNode(*rb, nb);
  } else {
    // mySurroundContents
    Node* cac = rb->commonAncestorContainer();
    Node* stop = nextNodeDescendants(cac);
    for (Node* n = cac; n != stop; n = nextNode(n))
      if (!n->isTextNode() && isPartiallyContained(n, *rb)) {
        expected = kInvalidState;
        break;
      }
    if (expected == kNone && (nb->isDocumentNode() || nb->isDocumentTypeNode() || nb->isDocumentFragment())) expected = kInvalidNodeType;
    if (expected == kNone) {
      RefPtr<DocumentFragment> frag;
      expected = myContents(*rb, true, frag);
      if (expected == kNone) {
        ExceptionState es;
        while (nb->firstChild()) nb->removeChild(*nb->firstChild(), es);
        expected = myInsertNode(*rb, nb);
        if (expected == kNone) {
          nb->appendChild(frag, es);
          if (es.hadException()) expected = static_cast<int>(es.code());
          else if (!nb->parentNode()) expected = kInvalidNodeType;
          else {
            rb->setStart(*nb->parentNode(), indexOf(nb), es);
            rb->setEnd(*nb->parentNode(), indexOf(nb) + 1, es);
          }
        }
      }
    }
  }
  ExceptionState es;
  if (surround) ra->surroundContents(na, es);
  else ra->insertNode(na, es);
  CK_EQ(es.hadException() ? static_cast<int>(es.code()) : kNone, expected) << rangeSpec << " / " << nodeExpr;
  expectSameTrees(allA, allB, rangeSpec + " / " + nodeExpr);
  expectSameTrees(nodeTreeA, nodeTreeB, rangeSpec + " / " + nodeExpr + " (node)");
  if (expected == kNone || surround) {
    CK_EQ(ra->startOffset(), rb->startOffset()) << rangeSpec << " / " << nodeExpr;
    CK_EQ(ra->endOffset(), rb->endOffset()) << rangeSpec << " / " << nodeExpr;
    CK_TRUE(ra->startContainer()->isEqualNode(rb->startContainer())) << rangeSpec << " / " << nodeExpr;
    CK_EQ(indexPath(ra->startContainer()), indexPath(rb->startContainer())) << rangeSpec << " / " << nodeExpr;
  }
  ++gCases;
}
}  // namespace

TEST(RangeWpt, InsertNode) {
  for (const std::string& r : kRangesShort)
    for (const std::string& n : kNodesShort) testInsertOrSurround(r, n, false);
}
TEST(RangeWpt, SurroundContents) {
  for (const std::string& r : kRangesShort)
    for (const std::string& n : kNodesShort) testInsertOrSurround(r, n, true);
}

// === dom/ranges/Range-mutations.js and Range-mutations-*.html [wpt 3d98b9b]
namespace {
using Row = std::vector<std::string>;
using MutFn = std::function<Endpoints(Env&, std::vector<Val>&, const Endpoints&)>;

// doTests/doTest of Range-mutations.js: every row is run with an unselected range and with the range added to the
// Selection (the mutation must update the selection's range the same way).
void runMutRows(const std::vector<Row>& rows, const MutFn& fn) {
  for (const Row& row : rows)
    for (int useSelection = 0; useSelection < 2; ++useSelection) {
      Env e;
      size_t n = row.size();
      std::vector<Val> vals;
      for (size_t k = 0; k + 4 < n; ++k) vals.push_back(e.eval(row[k]));
      Endpoints ep{e.node(row[n - 4]), e.eval(row[n - 3]).num, e.node(row[n - 2]), e.eval(row[n - 1]).num};
      RefPtr<Range> range = e.range(ep);
      ASSERT_TRUE(range) << row[0];
      if (useSelection) {
        e.selection->removeAllRanges();
        e.selection->addRange(*range);
        if (!e.selection->rangeCount()) continue;  // the range is not in the document: nothing to test (as upstream)
        ExceptionState es;
        range = e.selection->getRangeAt(0, es);
      }
      Endpoints expected = fn(e, vals, ep);
      CK_EQ(range->startContainer(), expected.a) << row[0] << (useSelection ? " selected" : "");
      CK_EQ(static_cast<long long>(range->startOffset()), expected.ao) << row[0] << (useSelection ? " selected" : "");
      CK_EQ(range->endContainer(), expected.b) << row[0] << (useSelection ? " selected" : "");
      CK_EQ(static_cast<long long>(range->endOffset()), expected.bo) << row[0] << (useSelection ? " selected" : "");
      ++gCases;
    }
}

const std::vector<std::string> kTextNodes = {"paras[0].firstChild", "paras[1].firstChild", "foreignTextNode", "xmlTextNode",
                                              "detachedTextNode", "detachedForeignTextNode", "detachedXmlTextNode"};
const std::vector<std::string> kCommentNodes = {"comment", "foreignComment", "xmlComment", "detachedComment", "detachedForeignComment", "detachedXmlComment"};

// testSplitText
Endpoints mutSplitText(Env&, std::vector<Val>& v, const Endpoints& r) {
  Text* oldNode = static_cast<Text*>(v[0].node);
  long long offset = v[1].num, so = r.ao, eo = r.bo, originalStart = r.ao, originalEnd = r.bo;
  Node *sc = r.a, *ec = r.b;
  long long originalLength = oldNode->length();
  ExceptionState es;
  RefPtr<Text> newNode = oldNode->splitText(asUnsigned(offset), es);
  if (es.hadException()) return r;
  if (sc == oldNode && so > offset && so <= originalLength) so = offset;
  if (ec == oldNode && eo > offset && eo <= originalLength) eo = offset;
  if (sc == oldNode->parentNode() && so > 1 + static_cast<long long>(indexOf(oldNode))) so++;
  if (ec == oldNode->parentNode() && eo > 1 + static_cast<long long>(indexOf(oldNode))) eo++;
  if (oldNode->parentNode()) {
    if (sc == oldNode && originalStart > offset) { sc = newNode.get(); so = originalStart - offset; }
    if (ec == oldNode && originalEnd > offset) { ec = newNode.get(); eo = originalEnd - offset; }
    if (sc == oldNode->parentNode() && so == 1 + static_cast<long long>(indexOf(oldNode))) so++;
    if (ec == oldNode->parentNode() && eo == 1 + static_cast<long long>(indexOf(oldNode))) eo++;
  }
  return {sc, so, ec, eo};
}

// testReplaceDataAlgorithm: `callback` does the mutation and reports whether it threw.
Endpoints mutReplaceData(CharacterData* node, long long offset, long long count, const String& data, const std::function<bool()>& callback, const Endpoints& r) {
  Endpoints x = r;
  Node* originalParent = node->parentNode();
  String originalData = node->data();
  bool thrown = callback();
  CK_EQ(node->parentNode(), originalParent);
  std::u16string od(originalData.view());
  if (thrown) {
    CK_TRUE(node->data() == originalData);
  } else {
    std::u16string expectedData = od.substr(0, static_cast<size_t>(offset)) + std::u16string(data.view()) +
                                  (static_cast<size_t>(offset + count) <= od.size() ? od.substr(static_cast<size_t>(offset + count)) : std::u16string());
    CK_TRUE(std::u16string(node->data().view()) == expectedData);
  }
  if (thrown) return x;
  long long len = static_cast<long long>(data.length());
  if (r.a == node && r.ao > offset && r.ao <= offset + count) x.ao = offset;
  if (r.b == node && r.bo > offset && r.bo <= offset + count) x.bo = offset;
  if (r.a == node && r.ao > offset + count) x.ao += len - count;
  if (r.b == node && r.bo > offset + count) x.bo += len - count;
  return x;
}

// Rows of the insertData/appendData/deleteData/replaceData generators. kind: 0 insert, 1 append, 2 delete, 3 replace.
std::vector<Row> dataRows(int kind) {
  std::vector<Row> rows;
  std::vector<std::string> nodes = concat(kTextNodes, kCommentNodes);
  const char* foo = "\"foo\"";
  const char* empty = "\"\"";
  std::vector<std::vector<std::string>> variants;
  if (kind == 0) variants = {{foo}, {empty}};
  if (kind == 2) variants = {{"2"}, {"0"}, {"631"}};
  if (kind == 3) variants = {{"0", foo}, {"0", empty}, {"1", foo}, {"1", empty}, {"47", foo}, {"47", empty}};
  for (const std::string& n : nodes) {
    std::string len = n + ".length";
    if (kind == 1) {
      for (const char* data : {foo, empty}) {
        rows.push_back({n, data, n, "0", n, "1"});
        rows.push_back({n, data, n, "0", n, "0"});
        rows.push_back({n, data, n, "1", n, "1"});
        rows.push_back({n, data, n, "0", n, len});
        rows.push_back({n, data, n, "1", n, len});
        rows.push_back({n, data, n, len, n, len});
        rows.push_back({n, data, n, "1", n, "3"});
      }
      continue;
    }
    for (auto& var : variants) {
      const std::string offs[7] = {"376", "0", "1", len, "1", "2", "3"};
      const std::string so[7] = {"0", "0", "1", len, "1", "1", "1"};
      const std::string eo[7] = {"1", "0", "1", len, "3", "3", "3"};
      for (int k = 0; k < 7; ++k) {
        Row r = {n, offs[k]};
        r.insert(r.end(), var.begin(), var.end());
        r.insert(r.end(), {n, so[k], n, eo[k]});
        rows.push_back(r);
      }
    }
  }
  const char* const ranges[9][4] = {{"paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "1", "paras[0]", "1"},
                                    {"paras[0].firstChild", "1", "paras[0]", "1"}, {"paras[0].firstChild", "1", "paras[0]", "1"},
                                    {"paras[0].firstChild", "1", "paras[0]", "1"}, {"paras[0]", "0", "paras[0].firstChild", "3"},
                                    {"paras[0]", "0", "paras[0].firstChild", "3"}, {"paras[0]", "0", "paras[0].firstChild", "3"}};
  const char* const offs[9] = {"1", "1", "1", "1", "2", "3", "1", "2", "3"};
  if (kind == 1) {
    for (const char* data : {empty, foo})
      for (int idx : {0, 1, 2, 3, 6}) rows.push_back({"paras[0].firstChild", data, ranges[idx][0], ranges[idx][1], ranges[idx][2], ranges[idx][3]});
    return rows;
  }
  std::vector<std::vector<std::string>> tailVars;
  if (kind == 0) tailVars = {{foo}};
  if (kind == 2) tailVars = {{"2"}};
  if (kind == 3) tailVars = {{"0", foo}, {"1", foo}, {"47", foo}};
  for (auto& var : tailVars)
    for (int i = 0; i < 9; ++i) {
      Row r = {"paras[0].firstChild", offs[i]};
      r.insert(r.end(), var.begin(), var.end());
      r.insert(r.end(), {ranges[i][0], ranges[i][1], ranges[i][2], ranges[i][3]});
      rows.push_back(r);
    }
  return rows;
}

struct Pt {
  Node* n;
  long long o;
};
Pt modifyForRemove(Node* removed, Pt p) {
  ContainerNode* oldParent = removed->parentNode();
  long long oldIndex = indexOf(removed);
  if (!oldParent) return p;
  if (removed->contains(p.n)) return {oldParent, oldIndex};
  if (p.n == oldParent && p.o > oldIndex) return {p.n, p.o - 1};
  return p;
}
Pt modifyForInsert(Node* inserted, Pt p) {
  if (p.n == inserted->parentNode() && p.o > static_cast<long long>(indexOf(inserted))) return {p.n, p.o + 1};
  return p;
}
Endpoints fromPts(Pt s, Pt e) { return {s.n, s.o, e.n, e.o}; }

// The child-list mutation rows of Range-mutations.js (insertBefore, replaceChild, appendChild, removeChild).
const std::vector<Row> kInsertBeforeRows = {
    {"testDiv", "paras[0]", "paras[1]", "paras[0]", "0", "paras[0]", "0"}, {"testDiv", "paras[0]", "paras[1]", "paras[0]", "0", "paras[0]", "1"},
    {"testDiv", "paras[0]", "paras[1]", "paras[0]", "1", "paras[0]", "1"}, {"testDiv", "paras[0]", "paras[1]", "testDiv", "0", "testDiv", "2"},
    {"testDiv", "paras[0]", "paras[1]", "testDiv", "1", "testDiv", "1"}, {"testDiv", "paras[0]", "paras[1]", "testDiv", "1", "testDiv", "2"},
    {"testDiv", "paras[0]", "paras[1]", "testDiv", "2", "testDiv", "2"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "1", "paras[0]", "1"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "0", "testDiv", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "0", "testDiv", "2"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "1", "testDiv", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "1", "testDiv", "2"}, {"paras[0]", "paras[1]", "null", "paras[0]", "0", "paras[0]", "0"},
    {"paras[0]", "paras[1]", "null", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "paras[1]", "null", "paras[0]", "1", "paras[0]", "1"},
    {"paras[0]", "paras[1]", "null", "testDiv", "0", "testDiv", "1"}, {"paras[0]", "paras[1]", "null", "testDiv", "0", "testDiv", "2"},
    {"paras[0]", "paras[1]", "null", "testDiv", "1", "testDiv", "1"}, {"paras[0]", "paras[1]", "null", "testDiv", "1", "testDiv", "2"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "0"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "2"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "1", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "0"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "2"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "1", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "null", "foreignDoc", "0", "foreignDoc", "1"},
    {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "1", "paras[0]", "1"},
    {"paras[0]", "paras[0]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "testDiv", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "document", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "foreignDoc", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "document.doctype", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}};
const std::vector<Row> kReplaceChildRows = {
    {"testDiv", "paras[0]", "paras[0]", "paras[0]", "0", "paras[0]", "0"}, {"testDiv", "paras[0]", "paras[0]", "paras[0]", "0", "paras[0]", "1"},
    {"testDiv", "paras[0]", "paras[0]", "paras[0]", "1", "paras[0]", "1"}, {"testDiv", "paras[0]", "paras[0]", "testDiv", "0", "testDiv", "2"},
    {"testDiv", "paras[0]", "paras[0]", "testDiv", "1", "testDiv", "1"}, {"testDiv", "paras[0]", "paras[0]", "testDiv", "1", "testDiv", "2"},
    {"testDiv", "paras[0]", "paras[0]", "testDiv", "2", "testDiv", "2"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "paras[0]", "1", "paras[0]", "1"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "0", "testDiv", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "0", "testDiv", "2"}, {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "1", "testDiv", "1"},
    {"paras[0]", "paras[1]", "paras[0].firstChild", "testDiv", "1", "testDiv", "2"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "0"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "2"},
    {"foreignDoc", "detachedComment", "foreignDoc.documentElement", "foreignDoc", "1", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "0"}, {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "1"},
    {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "0", "foreignDoc", "2"}, {"foreignDoc", "detachedComment", "foreignDoc.doctype", "foreignDoc", "1", "foreignDoc", "1"},
    {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "xmlTextNode", "paras[0].firstChild", "paras[0]", "1", "paras[0]", "1"},
    {"paras[0]", "paras[0]", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "testDiv", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "document", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "foreignDoc", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"},
    {"paras[0]", "document.doctype", "paras[0].firstChild", "paras[0]", "0", "paras[0]", "1"}};
std::vector<Row> appendChildRows() {
  std::vector<Row> rows;
  for (const char* div : {"testDiv", "detachedDiv"}) {
    std::string d = div, last = d + ".lastChild", cn = d + ".childNodes.length";
    rows.push_back({d, last, last, "0", last, "0"});
    rows.push_back({d, last, last, "0", last, "1"});
    rows.push_back({d, last, last, "1", last, "1"});
    rows.push_back({d, last, d, cn + " - 2", d, cn});
    rows.push_back({d, last, d, cn + " - 2", d, cn + " - 1"});
    rows.push_back({d, last, d, cn + " - 1", d, cn});
    rows.push_back({d, last, d, cn + " - 1", d, cn + " - 1"});
    rows.push_back({d, last, d, cn, d, cn});
  }
  rows.push_back({"paras[0]", "paras[1]", "paras[0]", "0", "paras[0]", "0"});
  rows.push_back({"paras[0]", "paras[1]", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "paras[1]", "paras[0]", "1", "paras[0]", "1"});
  rows.push_back({"paras[0]", "paras[1]", "testDiv", "0", "testDiv", "1"});
  rows.push_back({"paras[0]", "paras[1]", "testDiv", "0", "testDiv", "2"});
  rows.push_back({"paras[0]", "paras[1]", "testDiv", "1", "testDiv", "1"});
  rows.push_back({"paras[0]", "paras[1]", "testDiv", "1", "testDiv", "2"});
  rows.push_back({"foreignDoc", "detachedComment", "foreignDoc", "foreignDoc.childNodes.length - 1", "foreignDoc", "foreignDoc.childNodes.length"});
  rows.push_back({"foreignDoc", "detachedComment", "foreignDoc", "foreignDoc.childNodes.length - 1", "foreignDoc", "foreignDoc.childNodes.length - 1"});
  rows.push_back({"foreignDoc", "detachedComment", "foreignDoc", "foreignDoc.childNodes.length", "foreignDoc", "foreignDoc.childNodes.length"});
  rows.push_back({"foreignDoc", "detachedComment", "detachedComment", "0", "detachedComment", "5"});
  rows.push_back({"paras[0]", "xmlTextNode", "paras[0]", "0", "paras[0]", "0"});
  rows.push_back({"paras[0]", "xmlTextNode", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "xmlTextNode", "paras[0]", "1", "paras[0]", "1"});
  rows.push_back({"paras[0]", "paras[0]", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "testDiv", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "document", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "foreignDoc", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({"paras[0]", "document.doctype", "paras[0]", "0", "paras[0]", "1"});
  return rows;
}
const std::vector<Row> kRemoveChildRows = {
    {"paras[0]", "paras[0]", "0", "paras[0]", "0"}, {"paras[0]", "paras[0]", "0", "paras[0]", "1"}, {"paras[0]", "paras[0]", "1", "paras[0]", "1"},
    {"paras[0]", "testDiv", "0", "testDiv", "0"}, {"paras[0]", "testDiv", "0", "testDiv", "1"}, {"paras[0]", "testDiv", "1", "testDiv", "1"},
    {"paras[0]", "testDiv", "0", "testDiv", "2"}, {"paras[0]", "testDiv", "1", "testDiv", "2"}, {"paras[0]", "testDiv", "2", "testDiv", "2"},
    {"foreignDoc.documentElement", "foreignDoc", "0", "foreignDoc", "foreignDoc.childNodes.length"}};

Endpoints mutDataOp(int kind, std::vector<Val>& v, const Endpoints& r) {
  CharacterData* node = static_cast<CharacterData*>(v[0].node);
  ExceptionState es;
  auto done = [&] { return es.hadException(); };
  switch (kind) {
    case 0: {  // insertData(offset, data)
      long long off = v[1].num;
      String data = v[2].str;
      return mutReplaceData(node, off, 0, data, [&] { node->insertData(asUnsigned(off), data, es); return done(); }, r);
    }
    case 1: {  // appendData(data)
      String data = v[1].str;
      return mutReplaceData(node, node->length(), 0, data, [&] { node->appendData(data); return false; }, r);
    }
    case 2: {  // deleteData(offset, count)
      long long off = v[1].num, count = v[2].num;
      return mutReplaceData(node, off, count, String(), [&] { node->deleteData(asUnsigned(off), asUnsigned(count), es); return done(); }, r);
    }
    default: {  // replaceData(offset, count, data)
      long long off = v[1].num, count = v[2].num;
      String data = v[3].str;
      return mutReplaceData(node, off, count, data, [&] { node->replaceData(asUnsigned(off), asUnsigned(count), data, es); return done(); }, r);
    }
  }
}
}  // namespace

TEST(RangeWpt, MutationsSplitText) {
  std::vector<Row> rows;
  for (const std::string& n : kTextNodes) {
    std::string len = n + ".length";
    rows.push_back({n, "376", n, "0", n, "1"}); rows.push_back({n, "0", n, "0", n, "0"}); rows.push_back({n, "1", n, "1", n, "1"});
    rows.push_back({n, len, n, len, n, len}); rows.push_back({n, "1", n, "1", n, "3"}); rows.push_back({n, "2", n, "1", n, "3"});
    rows.push_back({n, "3", n, "1", n, "3"});
  }
  const char* fc = "paras[0].firstChild";
  rows.push_back({fc, "1", "paras[0]", "0", "paras[0]", "0"}); rows.push_back({fc, "1", "paras[0]", "0", "paras[0]", "1"});
  rows.push_back({fc, "1", "paras[0]", "1", "paras[0]", "1"}); rows.push_back({fc, "1", fc, "1", "paras[0]", "1"});
  rows.push_back({fc, "2", fc, "1", "paras[0]", "1"}); rows.push_back({fc, "3", fc, "1", "paras[0]", "1"});
  rows.push_back({fc, "1", "paras[0]", "0", fc, "3"}); rows.push_back({fc, "2", "paras[0]", "0", fc, "3"}); rows.push_back({fc, "3", "paras[0]", "0", fc, "3"});
  runMutRows(rows, [](Env& e, std::vector<Val>& v, const Endpoints& r) { return mutSplitText(e, v, r); });
}
TEST(RangeWpt, MutationsInsertData) {
  runMutRows(dataRows(0), [](Env&, std::vector<Val>& v, const Endpoints& r) { return mutDataOp(0, v, r); });
}
TEST(RangeWpt, MutationsAppendData) {
  runMutRows(dataRows(1), [](Env&, std::vector<Val>& v, const Endpoints& r) { return mutDataOp(1, v, r); });
}
TEST(RangeWpt, MutationsDeleteData) {
  runMutRows(dataRows(2), [](Env&, std::vector<Val>& v, const Endpoints& r) { return mutDataOp(2, v, r); });
}
TEST(RangeWpt, MutationsReplaceData) {
  runMutRows(dataRows(3), [](Env&, std::vector<Val>& v, const Endpoints& r) { return mutDataOp(3, v, r); });
}
// Range-mutations-dataChange.html: node.data / textContent / nodeValue assignment and +=
TEST(RangeWpt, MutationsDataChange) {
  std::vector<Row> rows;
  std::vector<std::string> nodes = concat(kTextNodes, kCommentNodes);
  for (const std::string& n : nodes) {
    std::string len = n + ".length";
    std::vector<std::array<std::string, 4>> shapes = {{"0", "0"}, {"0", "1"}, {"1", "1"}, {"0", len}, {"1", len}, {len, len}};
    for (auto& sh : shapes)
      for (const char* attr : {"data", "textContent", "nodeValue"}) {
        std::string a = std::string("\"") + attr + "\"";
        for (const char* op : {"\"=\"", "\"+=\""})
          for (const std::string& rval : {std::string("\"\""), std::string("\"foo\""), n + "." + attr})
            rows.push_back({n, a, op, rval, n, sh[0], n, sh[1]});
      }
  }
  runMutRows(rows, [](Env&, std::vector<Val>& v, const Endpoints& r) {
    CharacterData* node = static_cast<CharacterData*>(v[0].node);
    std::string attr = v[1].str.toUtf8();
    bool assign = v[2].str.toUtf8() == "=";
    String rval = v[3].str;
    String current = attr == "data" ? node->data() : attr == "textContent" ? node->textContent() : node->nodeValue();
    String newData = rval;
    if (!assign) {
      StringBuilder sb;
      sb.append(current);
      sb.append(rval);
      newData = sb.releaseString();
    }
    return mutReplaceData(node, 0, node->length(), newData, [&] {
      ExceptionState es;
      String value = newData;
      if (attr == "data") node->setData(value);
      else if (attr == "textContent") node->setTextContent(value, es);
      else node->setNodeValue(value, es);
      return false;
    }, r);
  });
}
TEST(RangeWpt, MutationsInsertBefore) {
  runMutRows(kInsertBeforeRows, [](Env&, std::vector<Val>& v, const Endpoints& r) {
    Node *parent = v[0].node, *affected = v[1].node, *ref = v[2].node;
    Pt s = modifyForRemove(affected, {r.a, r.ao}), en = modifyForRemove(affected, {r.b, r.bo});
    ExceptionState es;
    parent->insertBefore(affected, ref, es);
    if (es.hadException()) return r;
    return fromPts(modifyForInsert(affected, s), modifyForInsert(affected, en));
  });
}
TEST(RangeWpt, MutationsReplaceChild) {
  runMutRows(kReplaceChildRows, [](Env&, std::vector<Val>& v, const Endpoints& r) {
    Node *parent = v[0].node, *newChild = v[1].node, *oldChild = v[2].node;
    Pt s = modifyForRemove(oldChild, {r.a, r.ao}), en = modifyForRemove(oldChild, {r.b, r.bo});
    if (newChild != oldChild) { s = modifyForRemove(newChild, s); en = modifyForRemove(newChild, en); }
    ExceptionState es;
    parent->replaceChild(newChild, *oldChild, es);
    if (es.hadException()) return r;
    return fromPts(modifyForInsert(newChild, s), modifyForInsert(newChild, en));
  });
}
TEST(RangeWpt, MutationsAppendChild) {
  runMutRows(appendChildRows(), [](Env&, std::vector<Val>& v, const Endpoints& r) {
    Node *parent = v[0].node, *affected = v[1].node;
    Pt s = modifyForRemove(affected, {r.a, r.ao}), en = modifyForRemove(affected, {r.b, r.bo});
    ExceptionState es;
    parent->appendChild(affected, es);
    if (es.hadException()) return r;
    return fromPts(modifyForInsert(affected, s), modifyForInsert(affected, en));
  });
}
TEST(RangeWpt, MutationsRemoveChild) {
  runMutRows(kRemoveChildRows, [](Env&, std::vector<Val>& v, const Endpoints& r) {
    Node* affected = v[0].node;
    Pt s = modifyForRemove(affected, {r.a, r.ao}), en = modifyForRemove(affected, {r.b, r.bo});
    ExceptionState es;
    affected->parentNode()->removeChild(*affected, es);
    return fromPts(s, en);
  });
}

// === dom/ranges/Range-mutations-normalize.html [wpt 3d98b9b]
namespace {
// createTestNode(): <div><span></span>"A""BB""CCC""DDDD"<span></span></div> in the body; normalizeTestNode() merges the four texts.
RefPtr<Element> normalizeFixture(Env& e) {
  ExceptionState es;
  RefPtr<Element> div = e.doc->createElement(AtomicString("div"), es);
  div->appendChild(e.doc->createElement(AtomicString("span"), es), es);
  for (const char* t : {"A", "BB", "CCC", "DDDD"}) div->appendChild(e.doc->createTextNode(t), es);
  div->appendChild(e.doc->createElement(AtomicString("span"), es), es);
  e.doc->body()->appendChild(div, es);
  return div;
}
Node* childOf(Element& div, unsigned i) { return NodeTraversal::childAt(div, i); }
void normalizeTestNode(Element& div) {
  div.normalize();
  CK_EQ(div.childCount(), 3u);
  CK_TRUE(static_cast<CharacterData*>(childOf(div, 1))->data() == String("ABBCCCDDDD"));
}
}  // namespace

TEST(RangeWpt, MutationsNormalize) {
  ExceptionState es;
  {
    Env e;
    RefPtr<Element> div = normalizeFixture(e);
    RefPtr<Range> r = e.doc->createRange();
    r->setStart(*childOf(*div, 1), 0, es);
    r->setEnd(*childOf(*div, 4), 4, es);
    normalizeTestNode(*div);
    CK_EQ(r->startContainer(), childOf(*div, 1));
    CK_EQ(r->startOffset(), 0u);
    CK_EQ(r->endContainer(), childOf(*div, 1));
    CK_EQ(r->endOffset(), 10u);
  }
  {
    Env e;
    RefPtr<Element> div = normalizeFixture(e);
    RefPtr<Range> r = e.doc->createRange();
    r->setStart(*childOf(*div, 3), 2, es);
    r->setEnd(*childOf(*div, 3), 2, es);
    normalizeTestNode(*div);
    CK_EQ(r->startContainer(), childOf(*div, 1));
    CK_EQ(r->startOffset(), 5u);
    CK_EQ(r->endContainer(), childOf(*div, 1));
    CK_EQ(r->endOffset(), 5u);
  }
  {
    Env e;
    RefPtr<Element> div = normalizeFixture(e);
    RefPtr<Range> r = e.doc->createRange();
    r->setStart(*div, 3, es);
    r->setEnd(*div, 4, es);
    normalizeTestNode(*div);
    CK_EQ(r->startContainer(), childOf(*div, 1));
    CK_EQ(r->startOffset(), 3u);
    CK_EQ(r->endContainer(), childOf(*div, 1));
    CK_EQ(r->endOffset(), 6u);
  }
  {
    Env e;
    RefPtr<Element> div = normalizeFixture(e);
    RefPtr<Range> r1 = e.doc->createRange(), r2 = e.doc->createRange();
    r1->setStart(*div, 0, es);
    r1->setEnd(*div, 0, es);
    r2->setStart(*div, 5, es);
    r2->setEnd(*div, 5, es);
    normalizeTestNode(*div);
    CK_EQ(r1->startContainer(), div.get());
    CK_EQ(r1->startOffset(), 0u);
    CK_EQ(r1->endContainer(), div.get());
    CK_EQ(r1->endOffset(), 0u);
    CK_EQ(r2->startContainer(), div.get());
    CK_EQ(r2->startOffset(), 2u);
    CK_EQ(r2->endContainer(), div.get());
    CK_EQ(r2->endOffset(), 2u);
  }
  ++gCases;
}

// === dom/ranges/Range-adopt-test.html [wpt 3d98b9b]
// Expected failures: the live-range update hooks in Node::removeChildInternal iterate Document::liveRanges() of the
// node's current document, so a Range registered with the old document misses mutations of a parentless subtree that was
// adopted elsewhere (cases 3 and 4). The spec updates "each live range"; fix = iterate Range::allLiveRanges() in node.cpp.
namespace {
RefPtr<Range> rangeWithUnparentedContainer(Env& e) {
  ExceptionState es;
  RefPtr<Range> range = e.doc->createRange();
  RefPtr<Element> container = e.doc->createElement(AtomicString("container"), es);
  RefPtr<Element> element = e.doc->createElement(AtomicString("element"), es);
  container->appendChild(element, es);
  range->selectNode(*element, es);
  return range;
}
}  // namespace
TEST(RangeWpt, Adopt) {
  ExceptionState es;
  {  // removing the only element collapses the range
    Env e;
    RefPtr<Range> r = rangeWithUnparentedContainer(e);
    r->startContainer()->removeChild(*r->startContainer()->firstChild(), es);
    CK_EQ(r->endOffset(), 0u);
  }
  {  // parented range container moved to another document with appendChild
    Env e;
    RefPtr<Range> r = rangeWithUnparentedContainer(e);
    RefPtr<Element> outer = e.doc->createElement(AtomicString("outer"), es);
    outer->appendChild(r->startContainer(), es);
    RefPtr<Document> other = e.doc->implementation().createDocument(AtomicString::null(), String(), nullptr, es);
    other->appendChild(r->startContainer(), es);
    CK_EQ(r->endOffset(), 0u);
  }
  ++gCases;
}
TEST(RangeWpt, AdoptParentlessContainer) {
  TEST_SKIP_UNTIL("dom-core-shadow-custom");
  ExceptionState es;
  {  // parentless range container moved to another document, then its only element removed
    Env e;
    RefPtr<Range> r = rangeWithUnparentedContainer(e);
    RefPtr<Document> other = e.doc->implementation().createDocument(AtomicString::null(), String(), nullptr, es);
    other->appendChild(r->startContainer(), es);
    r->startContainer()->removeChild(*r->startContainer()->firstChild(), es);
    CK_EQ(r->endOffset(), 0u);
  }
  {  // the container's parentless container moved to another document
    Env e;
    RefPtr<Range> r = rangeWithUnparentedContainer(e);
    RefPtr<Element> outer = e.doc->createElement(AtomicString("outer"), es);
    outer->appendChild(r->startContainer(), es);
    RefPtr<Document> other = e.doc->implementation().createDocument(AtomicString::null(), String(), nullptr, es);
    other->appendChild(outer, es);
    r->startContainer()->removeChild(*r->startContainer()->firstChild(), es);
    CK_EQ(r->endOffset(), 0u);
  }
  ++gCases;
}

// === selection/ [wpt 3d98b9b]
namespace {
bool isSelectable(Env& e, Node* n) { return n && !n->isDocumentTypeNode() && e.isInMainDocument(n); }  // selection/common.js isSelectableNode
void setSelectionForwards(Env& e, const Endpoints& ep, bool have) {
  e.selection->removeAllRanges();
  if (have) e.selection->addRange(*e.range(ep));
}
void setSelectionBackwards(Env& e, const Endpoints& ep, bool have) {
  e.selection->removeAllRanges();
  ExceptionState es;
  if (have) {
    e.selection->collapse(ep.b, asUnsigned(ep.bo), es);
    e.selection->extend(*ep.a, asUnsigned(ep.ao), es);
  }
}
struct SelState {
  unsigned count;
  Range* range;
  Node *an, *fn;
  unsigned ao, fo;
};
SelState snapshot(Selection& s) {
  ExceptionState es;
  return {s.rangeCount(), s.rangeCount() ? s.getRangeAt(0, es) : nullptr, s.anchorNode(), s.focusNode(), s.anchorOffset(), s.focusOffset()};
}
void expectNoChange(const SelState& a, const SelState& b, const std::string& what) {  // assertSelectionNoChange
  CK_EQ(b.count, a.count) << what;
  CK_EQ(b.an, a.an) << what;
  CK_EQ(b.ao, a.ao) << what;
  CK_EQ(b.fn, a.fn) << what;
  CK_EQ(b.fo, a.fo) << what;
  CK_EQ(b.range, a.range) << what;
}
}  // namespace

// --- selection/addRange.js (addRange-00..56.html) and addRange.htm [wpt 3d98b9b]
TEST(SelectionWpt, AddRange) {
  Env e;
  Selection& selection = *e.selection;
  // addRange.htm
  {
    ExceptionState es;
    RefPtr<Range> range = e.doc->createRange();
    range->selectNode(*e.testDiv->firstChild(), es);
    selection.addRange(*range);
    CK_EQ(selection.anchorNode(), range->startContainer());
    CK_EQ(selection.anchorOffset(), range->startOffset());
    CK_EQ(selection.focusNode(), range->endContainer());
    CK_EQ(selection.focusOffset(), range->endOffset());
    CK_EQ(selection.isCollapsed(), range->collapsed());
    CK_EQ(selection.rangeCount(), 1u);
    CK_EQ(selection.toString(), range->toString());
  }
  // addRange.js: every range followed by every range
  for (size_t i = 0; i < kSelRanges.size(); ++i)
    for (size_t j = 0; j < kSelRanges.size(); ++j) {
      selection.removeAllRanges();
      Endpoints e1, e2;
      e.endpoints(kSelRanges[i], e1);
      e.endpoints(kSelRanges[j], e2);
      RefPtr<Range> r1 = e.range(e1), r2 = e.range(e2);
      ASSERT_TRUE(r1 && r2);
      if (isSelectable(e, e1.a) && isSelectable(e, e1.b)) {
        selection.addRange(*r1);
        CK_EQ(r1->startContainer(), e1.a);
        CK_EQ(r1->startOffset(), asUnsigned(e1.ao));
        CK_EQ(r1->endContainer(), e1.b);
        CK_EQ(r1->endOffset(), asUnsigned(e1.bo));
        CK_EQ(selection.rangeCount(), 1u);
        ExceptionState es;
        Range* added = selection.getRangeAt(selection.rangeCount() - 1, es);
        CK_EQ(added, r1.get());  // the same object we added
        // modifying the added range modifies the selection's range, and the other way round
        if (r1->startContainer() == e.paras[0]->firstChild() && r1->startOffset() == 0 && r1->endContainer() == e.paras[0]->firstChild() && r1->endOffset() == 2)
          r1->setStart(*e.paras[0]->firstChild(), 1, es);
        else {
          r1->setStart(*e.paras[0]->firstChild(), 0, es);
          r1->setEnd(*e.paras[0]->firstChild(), 2, es);
        }
        CK_EQ(added->startContainer(), r1->startContainer());
        CK_EQ(added->startOffset(), r1->startOffset());
        CK_EQ(added->endOffset(), r1->endOffset());
        added->setStart(*e.paras[0]->firstChild(), 4, es);
        added->setStart(*e.paras[0]->firstChild(), 6, es);
        CK_EQ(added->startOffset(), r1->startOffset());
        CK_EQ(added->endContainer(), r1->endContainer());
        // a second addRange() does nothing
        SelState before = snapshot(selection);
        selection.addRange(*r2);
        expectNoChange(before, snapshot(selection), kSelRanges[j]);
      } else {
        SelState before = snapshot(selection);
        selection.addRange(*r1);
        expectNoChange(before, snapshot(selection), kSelRanges[i]);
      }
      ++gCases;
    }
}

// --- selection/collapse.js (collapse-NN.html, collapse.htm) and the setPosition alias [wpt 3d98b9b]
TEST(SelectionWpt, CollapseAndSetPosition) {
  Env e;
  Selection& selection = *e.selection;
  {  // collapse.htm
    ExceptionState es;
    RefPtr<Range> range = e.doc->createRange();
    Node* p1 = e.paras[0];
    range->selectNode(*p1, es);
    selection.addRange(*range);
    selection.collapse(p1, 0, es);
    CK_EQ(selection.anchorNode(), p1);
    CK_EQ(selection.anchorOffset(), 0u);
    CK_EQ(selection.focusNode(), p1);
    CK_EQ(selection.focusOffset(), 0u);
    CK_TRUE(selection.isCollapsed());
    CK_EQ(selection.rangeCount(), 1u);
    CK_EQ(selection.toString(), String(""));
  }
  std::vector<std::string> ranges = {"[]"};
  ranges.insert(ranges.end(), kSelRanges.begin(), kSelRanges.end());
  for (const std::string& spec : ranges)
    for (const std::string& pt : kSelPoints)
      for (int method = 0; method < 2; ++method) {
        Endpoints ep, p;
        bool have = e.endpoints(spec, ep);
        e.endpoints(pt, p);
        selection.removeAllRanges();
        RefPtr<Range> added;
        if (have) {
          added = e.range(ep)->cloneRange();
          selection.addRange(*added);
        }
        unsigned off = asUnsigned(p.ao);
        auto call = [&](ExceptionState& es) { if (method == 0) selection.collapse(p.a, off, es); else selection.setPosition(p.a, off, es); };
        if (p.a->isDocumentTypeNode()) {
          CK_EQ(codeOf(call), kInvalidNodeType);
        } else if (p.ao < 0 || off > nodeLen(p.a)) {
          CK_EQ(codeOf(call), kIndexSize);
        } else if (!e.isInMainDocument(p.a)) {
          SelState before = snapshot(selection);
          CK_EQ(codeOf(call), kNone);
          expectNoChange(before, snapshot(selection), spec + " " + pt);
        } else {
          CK_EQ(codeOf(call), kNone);
          CK_EQ(selection.rangeCount(), 1u);
          CK_EQ(selection.focusNode(), p.a);
          CK_EQ(selection.focusOffset(), off);
          CK_EQ(selection.anchorNode(), p.a);
          CK_EQ(selection.anchorOffset(), off);
          if (have) {
            CK_EQ(added->startContainer(), ep.a);
            CK_EQ(added->startOffset(), asUnsigned(ep.ao));
            CK_EQ(added->endContainer(), ep.b);
            CK_EQ(added->endOffset(), asUnsigned(ep.bo));
          }
        }
        ++gCases;
      }
}

// --- selection/extend.js (extend-NN.html) and extend-exception.html [wpt 3d98b9b]
TEST(SelectionWpt, Extend) {
  Env e;
  Selection& selection = *e.selection;
  {  // extend-exception.html: no ranges
    ExceptionState es;
    RefPtr<Element> div = e.doc->createElement(AtomicString("div"), es);
    e.doc->body()->appendChild(div, es);
    selection.removeAllRanges();
    CK_EQ(codeOf([&](ExceptionState& s) { selection.extend(*div, 0, s); }), kInvalidState);
  }
  std::vector<std::string> ranges = {"[]"};
  ranges.insert(ranges.end(), kSelRanges.begin(), kSelRanges.end());
  for (const std::string& spec : ranges)
    for (int dir = 0; dir < 2; ++dir)
      for (const std::string& pt : kSelPoints) {
        Endpoints ep, target;
        bool have = e.endpoints(spec, ep);
        if (have && (!isSelectable(e, ep.a) || !isSelectable(e, ep.b))) continue;
        if (have && ep.a == ep.b && ep.ao == ep.bo && dir == 1) continue;  // collapsed: one direction only
        e.endpoints(pt, target);
        if (dir == 0) setSelectionForwards(e, ep, have); else setSelectionBackwards(e, ep, have);
        CK_EQ(selection.rangeCount(), have ? 1u : 0u);
        Node* node = target.a;
        unsigned offset = asUnsigned(target.ao);
        if (!e.isInMainDocument(node)) {
          SelState before = snapshot(selection);
          { ExceptionState ignored; selection.extend(*node, offset, ignored); }
          expectNoChange(before, snapshot(selection), spec);
          ++gCases;
          continue;
        }
        if (!have) {
          CK_EQ(codeOf([&](ExceptionState& s) { selection.extend(*node, offset, s); }), kInvalidState);
          ++gCases;
          continue;
        }
        Node* anchorNode = selection.anchorNode();
        unsigned anchorOffset = selection.anchorOffset();
        if (node->isDocumentTypeNode()) {
          CK_EQ(codeOf([&](ExceptionState& s) { selection.extend(*node, offset, s); }), kInvalidNodeType);
        } else if (target.ao < 0 || offset > nodeLen(node)) {
          CK_EQ(codeOf([&](ExceptionState& s) { selection.extend(*node, offset, s); }), kIndexSize);
        } else {
          ExceptionState es;
          Range* original = selection.getRangeAt(0, es);
          selection.extend(*node, offset, es);
          if (furthestAncestor(anchorNode) == furthestAncestor(node)) {
            CK_EQ(selection.anchorNode(), anchorNode);
            CK_EQ(selection.anchorOffset(), anchorOffset);
          } else {
            CK_EQ(selection.anchorNode(), node);
            CK_EQ(selection.anchorOffset(), offset);
          }
          CK_EQ(selection.focusNode(), node);
          CK_EQ(selection.focusOffset(), offset);
          CK_TRUE(selection.getRangeAt(0, es) != original);  // a new range replaces the old one
        }
        ++gCases;
      }
}

// --- selection/collapseToStartEnd.html [wpt 3d98b9b]
TEST(SelectionWpt, CollapseToStartAndEnd) {
  Env e;
  Selection& selection = *e.selection;
  selection.removeAllRanges();
  CK_EQ(codeOf([&](ExceptionState& s) { selection.collapseToStart(s); }), kInvalidState);
  CK_EQ(codeOf([&](ExceptionState& s) { selection.collapseToEnd(s); }), kInvalidState);
  for (const std::string& spec : kSelRanges) {
    Endpoints ep;
    e.endpoints(spec, ep);
    if (!isSelectable(e, ep.a) || !isSelectable(e, ep.b)) continue;
    for (int toEnd = 0; toEnd < 2; ++toEnd) {
      selection.removeAllRanges();
      RefPtr<Range> added = e.range(ep);
      selection.addRange(*added);
      CK_EQ(selection.rangeCount(), 1u);
      ExceptionState es;
      Node* node = toEnd ? added->endContainer() : added->startContainer();
      unsigned offset = toEnd ? added->endOffset() : added->startOffset();
      if (toEnd) selection.collapseToEnd(es); else selection.collapseToStart(es);
      CK_FALSE(es.hadException());
      CK_EQ(selection.rangeCount(), 1u);
      CK_EQ(selection.focusNode(), node);
      CK_EQ(selection.focusOffset(), offset);
      CK_EQ(selection.anchorNode(), node);
      CK_EQ(selection.anchorOffset(), offset);
      CK_EQ(added->startContainer(), ep.a);
      CK_EQ(added->startOffset(), asUnsigned(ep.ao));
      CK_EQ(added->endContainer(), ep.b);
      CK_EQ(added->endOffset(), asUnsigned(ep.bo));
      ++gCases;
    }
  }
}

// --- selection/removeAllRanges.html, removeRange.html, getRangeAt.html, isCollapsed.html, type.html [wpt 3d98b9b]
TEST(SelectionWpt, RemoveAllRangesAndEmpty) {
  Env e;
  Selection& selection = *e.selection;
  RefPtr<Range> range = e.range("[paras[0].firstChild, 0, paras[0].firstChild, 1]");
  std::vector<std::string> ranges = {"[]"};
  ranges.insert(ranges.end(), kSelRanges.begin(), kSelRanges.end());
  for (const std::string& spec : ranges)
    for (int method = 0; method < 2; ++method)
      for (int dir = 0; dir < 2; ++dir) {
        Endpoints ep;
        bool have = e.endpoints(spec, ep);
        if (have && (!isSelectable(e, ep.a) || !isSelectable(e, ep.b))) continue;
        if (dir == 0) setSelectionForwards(e, ep, have); else setSelectionBackwards(e, ep, have);
        if (method == 0) selection.removeAllRanges(); else selection.empty();
        CK_EQ(selection.rangeCount(), 0u);
        selection.addRange(*range);  // must be forwards after removal
        ExceptionState es;
        CK_EQ(selection.anchorOffset(), selection.getRangeAt(0, es)->startOffset());
        CK_EQ(selection.focusOffset(), selection.getRangeAt(0, es)->endOffset());
        selection.removeAllRanges();
        ++gCases;
      }
}
TEST(SelectionWpt, RemoveRange) {
  Env e;
  Selection& selection = *e.selection;
  for (const std::string& spec : kSelRanges) {
    Endpoints ep;
    e.endpoints(spec, ep);
    if (!isSelectable(e, ep.a) || !isSelectable(e, ep.b)) continue;
    selection.removeAllRanges();
    RefPtr<Range> range = e.range(ep);
    selection.addRange(*range);
    CK_EQ(selection.rangeCount(), 1u);
    ExceptionState es;
    selection.removeRange(*range, es);
    CK_EQ(selection.rangeCount(), 0u);
    CK_EQ(selection.anchorNode(), nullptr);
    CK_EQ(selection.focusNode(), nullptr);
    selection.addRange(*range);
    CK_EQ(selection.rangeCount(), 1u);
    RefPtr<Range> equivalent = e.range(ep);
    CK_EQ(codeOf([&](ExceptionState& s) { selection.removeRange(*equivalent, s); }), kNotFound);
    CK_EQ(selection.rangeCount(), 1u);
    ++gCases;
  }
}
TEST(SelectionWpt, GetRangeAt) {
  Env e;
  Selection& sel = *e.selection;
  ExceptionState es;
  sel.addRange(*e.doc->createRange());
  CK_EQ(codeOf([&](ExceptionState& s) { sel.getRangeAt(asUnsigned(-1), s); }), kIndexSize);
  CK_EQ(codeOf([&](ExceptionState& s) { sel.getRangeAt(1, s); }), kIndexSize);
  sel.removeAllRanges();
  CK_EQ(codeOf([&](ExceptionState& s) { sel.getRangeAt(0, s); }), kIndexSize);
  sel.addRange(*e.doc->createRange());
  CK_EQ(sel.getRangeAt(0, es), sel.getRangeAt(0, es));
  Range* range = sel.getRangeAt(0, es);
  sel.collapse(e.doc->body(), 0, es);
  CK_TRUE(range != sel.getRangeAt(0, es));
  ++gCases;
}
TEST(SelectionWpt, IsCollapsedAndType) {
  Env e;
  Selection& selection = *e.selection;
  selection.removeAllRanges();
  CK_TRUE(selection.isCollapsed());
  CK_EQ(selection.type(), String("None"));
  CK_EQ(selection.rangeCount(), 0u);
  for (const std::string& spec : kSelRanges) {
    Endpoints ep;
    e.endpoints(spec, ep);
    if (!isSelectable(e, ep.a) || !isSelectable(e, ep.b)) continue;
    selection.removeAllRanges();
    selection.addRange(*e.range(ep));
    bool collapsed = ep.a == ep.b && ep.ao == ep.bo;
    CK_EQ(selection.isCollapsed(), collapsed);
    CK_EQ(selection.type(), String(collapsed ? "Caret" : "Range"));
    ++gCases;
  }
}

// --- selection/selectAllChildren.html [wpt 3d98b9b]
TEST(SelectionWpt, SelectAllChildren) {
  Env e;
  Selection& selection = *e.selection;
  std::vector<std::string> ranges = {"[]"};
  ranges.insert(ranges.end(), kSelRanges.begin(), kSelRanges.end());
  for (const std::string& spec : ranges)
    for (const std::string& nodeExpr : kNodes) {
      Endpoints ep;
      bool have = e.endpoints(spec, ep);
      setSelectionForwards(e, ep, have);
      ExceptionState es;
      Range* original = selection.rangeCount() ? selection.getRangeAt(0, es) : nullptr;
      Node* node = e.node(nodeExpr);
      if (node->isDocumentTypeNode()) {
        CK_EQ(codeOf([&](ExceptionState& s) { selection.selectAllChildren(*node, s); }), kInvalidNodeType);
      } else {
        selection.selectAllChildren(*node, es);
        if (!e.isInMainDocument(node)) {
          if (original) { CK_EQ(selection.getRangeAt(0, es), original); } else { CK_EQ(selection.rangeCount(), 0u); }
        } else {
          CK_EQ(selection.rangeCount(), 1u);
          CK_EQ(selection.anchorNode(), node);
          CK_EQ(selection.anchorOffset(), 0u);
          CK_EQ(selection.focusNode(), node);
          CK_EQ(selection.focusOffset(), static_cast<unsigned>(node->childCount()));
          if (original) { CK_TRUE(selection.getRangeAt(0, es) != original); }
        }
      }
      ++gCases;
    }
}

// --- selection/setBaseAndExtent.html [wpt 3d98b9b]
TEST(SelectionWpt, SetBaseAndExtent) {
  Env e;
  Selection& selection = *e.selection;
  for (const std::string& spec : kSelRanges)
    for (int reverse = 0; reverse < 2; ++reverse) {
      Endpoints d;
      e.endpoints(spec, d);
      selection.removeAllRanges();
      ExceptionState es;
      Node *an = reverse ? d.b : d.a, *fn = reverse ? d.a : d.b;
      long long ao = reverse ? d.bo : d.ao, fo = reverse ? d.ao : d.bo;
      selection.setBaseAndExtent(*an, asUnsigned(ao), *fn, asUnsigned(fo), es);
      if (!e.isInMainDocument(d.a) || !e.isInMainDocument(d.b)) {
        CK_EQ(selection.rangeCount(), 0u);
      } else {
        CK_EQ(selection.rangeCount(), 1u);
        CK_EQ(selection.anchorNode(), an);
        CK_EQ(selection.anchorOffset(), asUnsigned(ao));
        CK_EQ(selection.focusNode(), fn);
        CK_EQ(selection.focusOffset(), asUnsigned(fo));
      }
      ++gCases;
    }
  Node* title = e.doc->head()->firstChild();
  CK_EQ(codeOf([&](ExceptionState& s) { selection.setBaseAndExtent(*title, 0, *title, 99, s); }), kIndexSize);
  CK_EQ(codeOf([&](ExceptionState& s) { selection.setBaseAndExtent(*title, 99, *title, 0, s); }), kIndexSize);
  CK_EQ(codeOf([&](ExceptionState& s) { selection.setBaseAndExtent(*title, 0, *title, asUnsigned(-1), s); }), kIndexSize);
  CK_EQ(codeOf([&](ExceptionState& s) { selection.setBaseAndExtent(*title, asUnsigned(-1), *title, 0, s); }), kIndexSize);
}

// --- selection/deleteFromDocument.html [wpt 3d98b9b]
TEST(SelectionWpt, DeleteFromDocument) {
  std::vector<std::string> ranges = {"[]"};
  ranges.insert(ranges.end(), kSelRanges.begin(), kSelRanges.end());
  for (const std::string& spec : ranges) {
    Env actual, expected;
    Endpoints ep;
    bool have = actual.endpoints(spec, ep);
    if (have && (!isSelectable(actual, ep.a) || !isSelectable(actual, ep.b))) continue;  // not selectable: addRange ignores it
    ExceptionState es;
    std::vector<RefPtr<Node>> nodesA = allNodes(actual.doc.get()), nodesB = allNodes(expected.doc.get());
    actual.selection->removeAllRanges();
    if (have) {
      actual.selection->addRange(*actual.range(spec));
      expected.range(spec)->deleteContents(es);
    }
    actual.selection->deleteFromDocument(es);
    CK_FALSE(es.hadException());
    CK_TRUE(actual.doc->isEqualNode(expected.doc.get())) << spec;
    ++gCases;
  }
}

// --- selection/anchor-removal.html, document-selectionchange.html, onselectionchange-on-document.html [wpt 3d98b9b]
TEST(SelectionWpt, AnchorSnapsToParentOnRemoval) {
  Env e;
  ExceptionState es;
  Element* body = e.doc->body();
  while (body->firstChild()) body->removeChild(*body->firstChild(), es);
  RefPtr<Element> parentDiv = e.doc->createElement(AtomicString("div"), es);
  RefPtr<Element> parentParagraph = e.doc->createElement(AtomicString("span"), es);
  RefPtr<Element> childDiv = e.doc->createElement(AtomicString("div"), es);
  RefPtr<Element> childParagraph1 = e.doc->createElement(AtomicString("span"), es);
  parentParagraph->appendChild(e.doc->createTextNode("Parent paragraph"), es);
  childParagraph1->appendChild(e.doc->createTextNode("Child paragraph one"), es);
  childDiv->appendChild(childParagraph1, es);
  parentDiv->appendChild(parentParagraph, es);
  parentDiv->appendChild(childDiv, es);
  body->appendChild(parentDiv, es);
  e.selection->setBaseAndExtent(*parentParagraph->firstChild(), 0, *childParagraph1->firstChild(), 3, es);
  CK_EQ(e.selection->anchorNode(), parentParagraph->firstChild());
  parentParagraph->remove();
  CK_EQ(e.selection->anchorNode(), parentDiv.get());  // "anchorNode snaps up to parent"
  CK_EQ(e.selection->anchorOffset(), 0u);
  ++gCases;
}

TEST(SelectionWpt, SelectionChangeEvents) {
  Env e;
  ExceptionState es;
  EventLoop& loop = e.doc->eventLoop();
  int count = 0;
  e.doc->addEventListener(AtomicString("selectionchange"), makeRef<NativeEventListener>([&](Event& ev) {
                            ++count;
                            CK_FALSE(ev.bubbles());
                          }), false);
  RefPtr<Element> container = e.doc->createElement(AtomicString("div"), es);
  container->appendChild(e.doc->createElement(AtomicString("br"), es), es);
  container->appendChild(e.doc->createElement(AtomicString("br"), es), es);
  e.doc->body()->appendChild(container, es);
  Selection& s = *e.selection;
  // onselectionchange-on-document.html: the event is queued, not synchronous, and coalesced
  s.setPosition(container.get(), 1, es);
  CK_EQ(count, 0);
  s.setPosition(container.get(), 2, es);
  CK_EQ(count, 0);
  loop.runReadyTasks();
  CK_EQ(count, 1);
  s.setPosition(container.get(), 0, es);
  s.setPosition(container.get(), 2, es);
  CK_EQ(count, 1);
  loop.runReadyTasks();
  CK_EQ(count, 2);
  // a listener that changes the selection schedules another event ("has scheduled selectionchange event" is reset first)
  RefPtr<EventListener> again = makeRef<NativeEventListener>([&](Event&) {
    if (count == 3) { ExceptionState x; s.setPosition(container.get(), 1, x); s.setPosition(container.get(), 0, x); }
  });
  e.doc->addEventListener(AtomicString("selectionchange"), again, false);
  s.setPosition(container.get(), 1, es);
  loop.runReadyTasks();
  CK_EQ(count, 4);
  // document-selectionchange.html: no event when nothing changed
  Node* target = e.testDiv;
  s.removeAllRanges();
  loop.runReadyTasks();
  int base = count;
  s.setBaseAndExtent(*target, 0, *target, 1, es);
  CK_EQ(count, base);
  loop.runReadyTasks();
  CK_EQ(count, base + 1);
  s.setBaseAndExtent(*target, 0, *target, 1, es);  // same arguments: no event
  loop.runReadyTasks();
  CK_EQ(count, base + 1);
  s.setBaseAndExtent(*target, 0, *target, 2, es);
  loop.runReadyTasks();
  CK_EQ(count, base + 2);
  s.selectAllChildren(*target, es);
  loop.runReadyTasks();
  CK_EQ(count, base + 3);
  s.selectAllChildren(*target, es);
  loop.runReadyTasks();
  CK_EQ(count, base + 3);
  s.removeAllRanges();
  loop.runReadyTasks();
  CK_EQ(count, base + 4);
  s.removeAllRanges();
  loop.runReadyTasks();
  CK_EQ(count, base + 4);
  s.setBaseAndExtent(*target, 0, *target, 1, es);
  loop.runReadyTasks();
  s.collapseToStart(es);
  loop.runReadyTasks();
  CK_EQ(count, base + 6);
  s.collapseToStart(es);
  loop.runReadyTasks();
  CK_EQ(count, base + 6);
  ++gCases;
}

// --- Selection beyond WPT: direction, composed ranges, modify() hook ------------------------------------------------
TEST(SelectionWpt, DirectionComposedRangesAndModify) {
  Env e;
  ExceptionState es;
  Selection& s = *e.selection;
  CK_EQ(s.direction(), String("none"));
  s.setBaseAndExtent(*e.paras[2]->firstChild(), 5, *e.paras[2]->firstChild(), 1, es);
  CK_EQ(s.direction(), String("backward"));
  CK_EQ(s.anchorOffset(), 5u);
  CK_EQ(s.focusOffset(), 1u);
  s.extend(*e.paras[2]->firstChild(), 7, es);
  CK_EQ(s.direction(), String("forward"));
  CK_EQ(s.range()->startOffset(), 5u);
  CK_EQ(s.range()->endOffset(), 7u);
  CK_EQ(s.toString(), String("vw"));
  // shadow content: anchor/focus are retargeted to the host's position, getComposedRanges exposes the real points
  RefPtr<Element> host = e.doc->createElement(AtomicString("div"), es);
  e.doc->body()->appendChild(host, es);
  RefPtr<ShadowRoot> root = host->attachShadow(ShadowRootInit{}, es);
  RefPtr<Element> inner = e.doc->createElement(AtomicString("span"), es);
  root->appendChild(inner, es);
  inner->appendChild(e.doc->createTextNode("shadow"), es);
  s.setBaseAndExtent(*inner->firstChild(), 1, *inner->firstChild(), 4, es);
  CK_EQ(s.rangeCount(), 1u);
  CK_EQ(s.anchorNode(), host->parentNode());
  CK_EQ(s.anchorOffset(), indexOf(host.get()));
  auto composed = s.getComposedRanges({});
  ASSERT_EQ(composed.size(), 1u);
  CK_EQ(composed[0]->startContainer(), host->parentNode());
  CK_EQ(composed[0]->startOffset(), indexOf(host.get()));
  CK_EQ(composed[0]->endOffset(), indexOf(host.get()) + 1);
  auto reachable = s.getComposedRanges({root.get()});
  ASSERT_EQ(reachable.size(), 1u);
  CK_EQ(reachable[0]->startContainer(), inner->firstChild());
  CK_EQ(reachable[0]->endOffset(), 4u);
  // modify(): invalid arguments are ignored, valid ones reach the browser's hook
  int calls = 0;
  String seenAlter;
  Selection::setModifyHook([&](Selection&, const String& a, const String&, const String&) { ++calls; seenAlter = a; });
  s.modify("move", "forward", "character");
  s.modify("EXTEND", "left", "word");
  s.modify("bogus", "forward", "character");
  s.modify("move", "sideways", "character");
  s.modify("move", "forward", "galaxy");
  CK_EQ(calls, 2);
  CK_EQ(seenAlter, String("EXTEND"));
  Selection::setModifyHook(nullptr);
  ++gCases;
}


// Moving a node inside the document (insertBefore of an attached node) must apply DOM "remove" before "insert" (the
// adopt step of pre-insert). Node::insertBeforeInternal runs the range insert fix-up first, which mis-places boundary
// points between the new and the old position. dom-core-shadow-custom owns node.cpp.
TEST(RangeWpt, MoveWithinParentAdjustsRanges) {
  TEST_SKIP_UNTIL("dom-core-shadow-custom");
  Env e;
  ExceptionState es;
  RefPtr<Element> p = e.doc->createElement(AtomicString("div"), es);
  std::vector<RefPtr<Element>> c;
  for (int i = 0; i < 6; ++i) {
    c.push_back(e.doc->createElement(AtomicString("i"), es));
    p->appendChild(c.back(), es);
  }
  RefPtr<Range> r = e.doc->createRange();
  r->setStart(*p, 5, es);
  r->setEnd(*p, 5, es);
  p->insertBefore(c[5], c[2].get(), es);  // c0 c1 c5 c2 c3 c4: the point stays after c4
  CK_EQ(r->startOffset(), 6u);
  CK_EQ(r->endOffset(), 6u);
  ++gCases;
}

// === robustness: random mutation / range / selection operation sequences ====================================================
// Not a WPT port. Hostile call sequences (invalid offsets, cycles, foreign nodes, detached roots) must never crash and
// every live range must keep its invariants: both boundary points in one tree, offsets within the node length, start
// not after end.
namespace {
struct Rng {
  uint64_t s;
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t below(uint32_t n) { return n ? next() % n : 0; }
};
void checkRange(Range& r, int step, const char* what, unsigned op) {
  Node* sn = r.startContainer();
  Node* en = r.endContainer();
  ASSERT_TRUE(sn && en) << what << " step " << step << " op " << op;
  EXPECT_TRUE(furthestAncestor(sn) == furthestAncestor(en)) << what << " step " << step << " op " << op;
  EXPECT_TRUE(r.startOffset() <= nodeLen(sn)) << what << " step " << step << " op " << op << " start offset " << r.startOffset() << " > " << nodeLen(sn);
  EXPECT_TRUE(r.endOffset() <= nodeLen(en)) << what << " step " << step << " op " << op << " end offset " << r.endOffset() << " > " << nodeLen(en);
  EXPECT_TRUE(compareBoundaryPoints(r.start(), r.end()) <= 0) << what << " step " << step << " op " << op << " start after end";
}
}  // namespace

TEST(RangeFuzz, RandomOperationSequencesKeepRangesValid) {
  for (uint64_t seed : {1ull, 2ull, 3ull, 4ull, 5ull, 6ull, 7ull, 0x9e3779b97f4a7c15ull}) {
    Env e;
    Rng rng{seed};
    ExceptionState es;
    std::vector<RefPtr<Node>> pool;
    for (auto& kv : e.names) pool.push_back(kv.second);
    for (Element* p : e.paras) pool.push_back(p);
    for (int i = 0; i < 6; ++i) pool.push_back(e.doc->createTextNode("text " + String::number(i)));
    auto pick = [&] { return pool[rng.below(static_cast<uint32_t>(pool.size()))].get(); };
    auto pickContainer = [&]() -> Node* {
      for (int tries = 0; tries < 8; ++tries) {
        Node* n = pick();
        if (n->isContainerNode()) return n;
      }
      return e.testDiv;
    };
    std::vector<RefPtr<Range>> ranges;
    for (int i = 0; i < 5; ++i) ranges.push_back(e.doc->createRange());
    e.selection->setBaseAndExtent(*e.paras[0]->firstChild(), 1, *e.paras[2]->firstChild(), 3, es);
    auto offsetFor = [&](Node* n) { return rng.below(nodeLen(n) + 3); };  // sometimes invalid on purpose
    std::vector<int> okOps(24, 0);
    for (int step = 0; step < 20000 && !web::testing::currentTestFailed(); ++step) {
      ExceptionState ex;
      Node* a = pick();
      Node* b = pick();
      Range* r = ranges[rng.below(static_cast<uint32_t>(ranges.size()))].get();
      unsigned op = rng.below(24);
      switch (op) {
        // Nodes only move inside one document and are detached first: the cross-document and move-within-parent
        // fix-ups belong to Node::insertBeforeInternal (see AdoptParentlessContainer, MoveWithinParentAdjustsRanges).
        case 0: { Node* c = pickContainer(); if (&a->document() != &c->document()) break; if (a->parentNode()) a->remove(); c->appendChild(a, ex); break; }
        case 1: { Node* c = pickContainer(); if (&a->document() != &c->document()) break; if (a->parentNode() && a != b) a->remove(); c->insertBefore(a, rng.below(2) ? b : nullptr, ex); break; }
        case 2: if (a->parentNode()) a->parentNode()->removeChild(*a, ex); break;
        case 3: if (a->isTextNode()) static_cast<Text*>(a)->splitText(offsetFor(a), ex); break;
        case 4: a->normalize(); break;
        case 5: if (a->isCharacterDataNode()) static_cast<CharacterData*>(a)->insertData(offsetFor(a), "xy", ex); break;
        case 6: if (a->isCharacterDataNode()) static_cast<CharacterData*>(a)->deleteData(offsetFor(a), rng.below(5), ex); break;
        case 7: if (a->isCharacterDataNode()) static_cast<CharacterData*>(a)->replaceData(offsetFor(a), rng.below(5), "abc", ex); break;
        case 8: if (!a->isDocumentNode()) a->setTextContent(rng.below(2) ? "new" : "", ex); break;
        case 9: r->setStart(*a, offsetFor(a), ex); break;
        case 10: r->setEnd(*a, offsetFor(a), ex); break;
        case 11: r->selectNode(*a, ex); break;
        case 12: r->selectNodeContents(*a, ex); break;
        case 13: r->collapse(rng.below(2)); break;
        case 14: if (pool.size() < 260) { RefPtr<DocumentFragment> f = r->extractContents(ex); if (f && pool.size() < 260) pool.push_back(f); } break;
        case 15: if (pool.size() < 260) { RefPtr<DocumentFragment> f = r->cloneContents(ex); (void)f; } break;
        case 16: r->deleteContents(ex); break;
        case 17: if (&a->document() == &r->startContainer()->document()) r->insertNode(a, ex); break;
        case 18: if (&a->document() == &r->startContainer()->document()) r->surroundContents(a, ex); break;
        case 19: e.selection->collapse(a, offsetFor(a), ex); break;
        case 20: e.selection->extend(*a, offsetFor(a), ex); break;
        case 21: e.selection->setBaseAndExtent(*a, offsetFor(a), *b, offsetFor(b), ex); break;
        case 22: e.selection->deleteFromDocument(ex); break;
        default: (void)r->toString(); (void)r->commonAncestorContainer(); (void)r->intersectsNode(*a); r->isPointInRange(*a, offsetFor(a), ex); r->comparePoint(*a, offsetFor(a), ex); break;
      }
      if (!ex.hadException()) ++okOps[op];
      for (auto& range : ranges) checkRange(*range, step, "range", op);
      if (e.selection->rangeCount()) checkRange(*e.selection->range(), step, "selection", op);
    }
    for (int k = 0; k < 23; ++k) EXPECT_TRUE(okOps[k] > 0) << "operation " << k << " never succeeded, seed " << seed;
  }
}

// Deeply nested trees: extractContents/cloneContents/deleteContents/toString must neither overflow the stack nor crash.
TEST(RangeFuzz, DeepTreesAreRejectedNotCrashed) {
  Env e;
  ExceptionState es;
  RefPtr<Element> root = e.doc->createElement(AtomicString("div"), es);
  Element* cur = root.get();
  std::vector<RefPtr<Element>> chain;
  for (int i = 0; i < 6000; ++i) {
    RefPtr<Element> child = e.doc->createElement(AtomicString("i"), es);
    cur->appendChild(child, es);
    chain.push_back(child);
    cur = child.get();
  }
  cur->appendChild(e.doc->createTextNode("leaf"), es);
  RefPtr<Element> other = e.doc->createElement(AtomicString("p"), es);
  other->appendChild(e.doc->createTextNode("other"), es);
  root->appendChild(other, es);
  RefPtr<Range> r = e.doc->createRange();
  r->setStart(*cur->firstChild(), 1, es);
  r->setEnd(*other->firstChild(), 2, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(r->toString(), String("eaf" "ot"));
  RefPtr<DocumentFragment> f = r->cloneContents(es);  // too deep: an exception or a fragment, but no crash
  (void)f;
  RefPtr<Range> r2 = r->cloneRange();
  ExceptionState es2;
  r2->deleteContents(es2);
  EXPECT_FALSE(es2.hadException());
  EXPECT_TRUE(r2->collapsed());
  // detach from the top before the chain destructs (the DOM's own destructor recursion is dom-core's concern)
}

// Totals for the report.
TEST(SelectionWpt, ZZPortedTotals) {
  std::printf("    [range_test] WPT ports: %ld cases, %ld assertions\n", gCases, gAsserts);
}

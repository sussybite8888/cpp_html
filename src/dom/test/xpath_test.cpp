// dom-xpath tests. The TESTs prefixed Wpt are hand-ports of web-platform-tests files from domxpath/
// (https://github.com/web-platform-tests/wpt, commit 3d98b9b722ca38685e04dea4e5208d45ce7fd55f); each names its
// upstream file and ports every assertion in it, with innerHTML replaced by building the same tree in C++. Ported:
// booleans, numbers, fn-concat, fn-contains, fn-starts-with, fn-substring, fn-substring-before, fn-substring-after,
// fn-translate, fn-normalize-space, fns-name-related, predicates, node-set-tree-order,
// elements-are-parents-of-their-attributes, evaluate-non-node-set-result-type. Not ported (need a browser: realms,
// iframes, idlharness, crash pages) : *cross-realm*, *different-document*, resolver-callback-interface*,
// xml_xpath_runner. The remaining TESTs (Arithmetic, AxesAndNodeTests, ...) are engine-specific and have no upstream file.
#include <cmath>
#include <string>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "dom/xpath/xpath_evaluator.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

constexpr const char* kNS = "http://example.com/ns";

RefPtr<Element> make(Document& doc, const char* tag, Node* parent = nullptr, const char* id = nullptr) {
  IgnoredExceptionState es;
  RefPtr<Element> e = doc.createElement(AtomicString(tag), es);
  if (id) e->setAttribute(AtomicString("id"), AtomicString(id), es);
  if (parent) parent->appendChild(e, es);
  return e;
}
void text(Document& doc, Node& parent, const char* data) {
  IgnoredExceptionState es;
  parent.appendChild(doc.createTextNode(data), es);
}

// <html><body><div id=a lang=en-US><p id=p1>one</p><p id=p2 class=x>two</p><span id=s1/><!--c--><?pi data?></div>
//      <div id=b><p id=p3>three</p></div></body></html>
struct Fixture {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html, body, a, b, p1, p2, p3, s1;
  Fixture() {
    IgnoredExceptionState es;
    html = make(*doc, "html", doc.get());
    body = make(*doc, "body", html.get());
    a = make(*doc, "div", body.get(), "a");
    a->setAttribute(AtomicString("lang"), AtomicString("en-US"), es);
    p1 = make(*doc, "p", a.get(), "p1");
    text(*doc, *p1, "one");
    p2 = make(*doc, "p", a.get(), "p2");
    p2->setAttribute(AtomicString("class"), AtomicString("x"), es);
    text(*doc, *p2, "two");
    s1 = make(*doc, "span", a.get(), "s1");
    a->appendChild(doc->createComment("c"), es);
    a->appendChild(doc->createProcessingInstruction("pi", "data", es), es);
    b = make(*doc, "div", body.get(), "b");
    p3 = make(*doc, "p", b.get(), "p3");
    text(*doc, *p3, "three");
  }
};

RefPtr<XPathResult> ev(Node& ctx, const char* expr, uint16_t type = 0, XPathNSResolver* r = nullptr) {
  ExceptionState es;
  RefPtr<XPathResult> res = XPathEvaluator::evaluate(expr, ctx, r, type, nullptr, es);
  if (es.hadException()) return nullptr;
  return res;
}
double num(Node& ctx, const char* expr) {
  ExceptionState es;
  RefPtr<XPathResult> r = ev(ctx, expr, XPathResult::NUMBER_TYPE);
  return r ? r->numberValue(es) : -12345.678;
}
String str(Node& ctx, const char* expr) {
  ExceptionState es;
  RefPtr<XPathResult> r = ev(ctx, expr, XPathResult::STRING_TYPE);
  return r ? r->stringValue(es) : String("<error>");
}
bool boolean(Node& ctx, const char* expr) {
  ExceptionState es;
  RefPtr<XPathResult> r = ev(ctx, expr, XPathResult::BOOLEAN_TYPE);
  return r && r->booleanValue(es);
}
// Space-separated ids of the ordered snapshot ("#TAG" for id-less elements, else the node name).
String nodes(Node& ctx, const char* expr, XPathNSResolver* r = nullptr) {
  ExceptionState es;
  RefPtr<XPathResult> res = ev(ctx, expr, XPathResult::ORDERED_NODE_SNAPSHOT_TYPE, r);
  if (!res) return String("<error>");
  StringBuilder sb;
  for (unsigned i = 0; i < res->snapshotLength(es); ++i) {
    Node* n = res->snapshotItem(i, es);
    if (i) sb.append(u' ');
    String id;
    if (n->isElementNode()) id = static_cast<Element*>(n)->idAttribute().string();
    if (n->isElementNode() && id.isEmpty()) sb.append(String("#") + n->nodeName().view());
    else sb.append(id.isEmpty() ? n->nodeName() : id);
  }
  return sb.releaseString();
}
// 0 = no exception; -1 = TypeError; otherwise the DOMException code.
int errorOf(Node& ctx, const char* expr, XPathNSResolver* r = nullptr, uint16_t type = 0) {
  ExceptionState es;
  XPathEvaluator::evaluate(expr, ctx, r, type, nullptr, es);
  if (!es.hadException()) return 0;
  return es.kind() == ExceptionState::Kind::TypeError ? -1 : static_cast<int>(es.code());
}
constexpr int kSyntax = static_cast<int>(DOMExceptionCode::SyntaxError);
constexpr int kNamespace = static_cast<int>(DOMExceptionCode::NamespaceError);
constexpr int kNotSupported = static_cast<int>(DOMExceptionCode::NotSupportedError);

}  // namespace

// domxpath/ number and string function behaviour (XPath 1.0 §3.5, §4.2, §4.4).
TEST(XPath, Arithmetic) {
  Fixture f;
  EXPECT_EQ(num(*f.doc, "1 + 2 * 3"), 7.0);
  EXPECT_EQ(num(*f.doc, "7 mod 3"), 1.0);
  EXPECT_EQ(num(*f.doc, "-7 mod 3"), -1.0);
  EXPECT_EQ(num(*f.doc, "5 mod -2"), 1.0);
  EXPECT_EQ(num(*f.doc, "10 div 4"), 2.5);
  EXPECT_TRUE(std::isinf(num(*f.doc, "1 div 0")));
  EXPECT_TRUE(std::isnan(num(*f.doc, "0 div 0")));
  EXPECT_EQ(num(*f.doc, "- - 3"), 3.0);
  EXPECT_EQ(num(*f.doc, "2*3"), 6.0);
  EXPECT_EQ(num(*f.doc, "round(2.5)"), 3.0);
  EXPECT_EQ(num(*f.doc, "round(-2.5)"), -2.0);
  EXPECT_EQ(num(*f.doc, "floor(-1.5)"), -2.0);
  EXPECT_EQ(num(*f.doc, "ceiling(-1.5)"), -1.0);
  EXPECT_EQ(num(*f.doc, "number('  12.5 ')"), 12.5);
  EXPECT_TRUE(std::isnan(num(*f.doc, "number('1e3')")));
  EXPECT_TRUE(std::isnan(num(*f.doc, "number('+1')")));
  EXPECT_TRUE(std::isnan(num(*f.doc, "number('')")));
  EXPECT_EQ(num(*f.doc, "number('.5')"), 0.5);
  EXPECT_EQ(num(*f.doc, "sum(//p/@id[0])"), 0.0);
  EXPECT_EQ(num(*f.doc, "count(//p) + count(//div)"), 5.0);
}

TEST(XPath, NumberToString) {
  Fixture f;
  EXPECT_EQ(str(*f.doc, "string(0.1 + 0.2)"), String("0.30000000000000004"));
  EXPECT_EQ(str(*f.doc, "string(1 div 3)"), String("0.3333333333333333"));
  EXPECT_EQ(str(*f.doc, "string(100000000000000000000 + 0)"), String("100000000000000000000"));
  EXPECT_EQ(str(*f.doc, "string(0.00000001)"), String("0.00000001"));
  EXPECT_EQ(str(*f.doc, "string(-0)"), String("0"));
  EXPECT_EQ(str(*f.doc, "string(-12.50)"), String("-12.5"));
  EXPECT_EQ(str(*f.doc, "string(1 div 0)"), String("Infinity"));
  EXPECT_EQ(str(*f.doc, "string(-1 div 0)"), String("-Infinity"));
  EXPECT_EQ(str(*f.doc, "string(0 div 0)"), String("NaN"));
  EXPECT_EQ(str(*f.doc, "string(true())"), String("true"));
}

// XPath 1.0 §4.2 examples for substring/translate etc.
TEST(XPath, StringFunctions) {
  Fixture f;
  EXPECT_EQ(str(*f.doc, "concat('a', 'b', 'c')"), String("abc"));
  EXPECT_EQ(str(*f.doc, "substring('12345', 1.5, 2.6)"), String("234"));
  EXPECT_EQ(str(*f.doc, "substring('12345', 0, 3)"), String("12"));
  EXPECT_EQ(str(*f.doc, "substring('12345', 0 div 0, 3)"), String(""));
  EXPECT_EQ(str(*f.doc, "substring('12345', 1, 0 div 0)"), String(""));
  EXPECT_EQ(str(*f.doc, "substring('12345', -42, 1 div 0)"), String("12345"));
  EXPECT_EQ(str(*f.doc, "substring('12345', -1 div 0, 1 div 0)"), String(""));
  EXPECT_EQ(str(*f.doc, "substring('12345', 2)"), String("2345"));
  EXPECT_EQ(str(*f.doc, "substring-before('1999/04/01', '/')"), String("1999"));
  EXPECT_EQ(str(*f.doc, "substring-after('1999/04/01', '/')"), String("04/01"));
  EXPECT_EQ(str(*f.doc, "substring-after('1999/04/01', '19')"), String("99/04/01"));
  EXPECT_EQ(str(*f.doc, "substring-before('abc', 'x')"), String(""));
  EXPECT_EQ(str(*f.doc, "translate('bar', 'abc', 'ABC')"), String("BAr"));
  EXPECT_EQ(str(*f.doc, "translate('--aaa--', 'abc-', 'ABC')"), String("AAA"));
  EXPECT_EQ(str(*f.doc, "normalize-space('  a \t b\n c  ')"), String("a b c"));
  EXPECT_EQ(num(*f.doc, "string-length('hello')"), 5.0);
  EXPECT_EQ(num(*f.p1, "string-length()"), 3.0);
  EXPECT_EQ(str(*f.p2, "normalize-space()"), String("two"));
  EXPECT_TRUE(boolean(*f.doc, "starts-with('abc', 'ab')"));
  EXPECT_FALSE(boolean(*f.doc, "starts-with('abc', 'bc')"));
  EXPECT_TRUE(boolean(*f.doc, "contains('abc', '')"));
  EXPECT_TRUE(boolean(*f.doc, "contains('abc', 'bc')"));
  EXPECT_TRUE(boolean(*f.doc, "boolean('false')"));
  EXPECT_FALSE(boolean(*f.doc, "boolean('')"));
  EXPECT_FALSE(boolean(*f.doc, "boolean(0 div 0)"));
  EXPECT_TRUE(boolean(*f.doc, "not(false())"));
}

// domxpath/ axes, node tests and predicates (XPath 1.0 §2).
TEST(XPath, AxesAndNodeTests) {
  Fixture f;
  EXPECT_EQ(nodes(*f.doc, "//p"), String("p1 p2 p3"));
  EXPECT_EQ(nodes(*f.doc, "/html/body/div/p[2]"), String("p2"));
  EXPECT_EQ(nodes(*f.doc, "//div/p[last()]"), String("p2 p3"));
  EXPECT_EQ(nodes(*f.doc, "(//p)[last()]"), String("p3"));
  EXPECT_EQ(nodes(*f.doc, "//p[position() > 1]"), String("p2"));
  EXPECT_EQ(nodes(*f.p2, "ancestor::*"), String("#HTML #BODY a"));
  EXPECT_EQ(nodes(*f.p2, "ancestor-or-self::*"), String("#HTML #BODY a p2"));
  EXPECT_EQ(nodes(*f.p2, "ancestor::*[1]"), String("a"));
  EXPECT_EQ(nodes(*f.p2, "preceding-sibling::*"), String("p1"));
  EXPECT_EQ(nodes(*f.p2, "following-sibling::node()"), String("s1 #comment pi"));
  EXPECT_EQ(nodes(*f.p2, "following::*"), String("s1 b p3"));
  EXPECT_EQ(nodes(*f.p3, "preceding::*"), String("a p1 p2 s1"));
  EXPECT_EQ(nodes(*f.p3, "preceding::*[1]"), String("s1"));
  EXPECT_EQ(nodes(*f.a, "descendant::*"), String("p1 p2 s1"));
  EXPECT_EQ(nodes(*f.a, "descendant-or-self::*"), String("a p1 p2 s1"));
  EXPECT_EQ(nodes(*f.p1, "parent::div | self::p"), String("a p1"));
  EXPECT_EQ(nodes(*f.p1, ".."), String("a"));
  EXPECT_EQ(nodes(*f.a, "comment()"), String("#comment"));
  EXPECT_EQ(nodes(*f.a, "processing-instruction()"), String("pi"));
  EXPECT_EQ(nodes(*f.a, "processing-instruction('pi')"), String("pi"));
  EXPECT_EQ(nodes(*f.a, "processing-instruction('other')"), String(""));
  EXPECT_EQ(nodes(*f.p1, "text()"), String("#text"));
  EXPECT_EQ(nodes(*f.doc, "//p/text()"), String("#text #text #text"));
  EXPECT_EQ(nodes(*f.doc, "//span | //p"), String("p1 p2 s1 p3"));  // a union is in document order
  EXPECT_EQ(nodes(*f.doc, "//p[. = 'two']"), String("p2"));
  EXPECT_EQ(nodes(*f.doc, "//*[@class]"), String("p2"));
  EXPECT_EQ(nodes(*f.doc, "//*[@class='x']/preceding-sibling::*"), String("p1"));
  EXPECT_EQ(nodes(*f.doc, "//@id/.."), String("a p1 p2 s1 b p3"));
  EXPECT_EQ(num(*f.doc, "count(//@id)"), 6.0);
  EXPECT_EQ(num(*f.doc, "count(//node())"), 13.0);  // html body 2 div 3 p span comment pi + 3 texts
  EXPECT_EQ(nodes(*f.doc, "namespace::*"), String(""));
  EXPECT_EQ(nodes(*f.doc, "/"), String("#document"));
  EXPECT_EQ(nodes(*f.p1, "/html"), String("#HTML"));
  EXPECT_EQ(nodes(*f.p1, "id('p2 p3 nope')"), String("p2 p3"));
  EXPECT_EQ(nodes(*f.doc, "(//p)[2]/following::p"), String("p3"));
  EXPECT_EQ(nodes(*f.doc, "//p[1]"), String("p1 p3"));
  EXPECT_EQ(nodes(*f.doc, "//*[self::p or self::span][not(@class)]"), String("p1 s1 p3"));
}

// Attribute nodes sit between their element and its children in document order.
TEST(XPath, AttributeOrder) {
  Fixture f;
  IgnoredExceptionState es;
  f.p1->setAttribute(AtomicString("title"), AtomicString("t"), es);
  EXPECT_EQ(num(*f.doc, "count(//p[1]/@*)"), 3.0);  // p1: id and title; p3: id
  EXPECT_EQ(nodes(*f.doc, "(//@title | //p[1] | //p[1]/text())"), String("p1 title #text p3 #text"));
  EXPECT_EQ(nodes(*f.doc, "//p[1]/@id/following::*[1]"), String("p2"));
  EXPECT_EQ(str(*f.doc, "//p[1]/@title"), String("t"));
  EXPECT_EQ(str(*f.doc, "name(//p[1]/@title)"), String("title"));
  EXPECT_EQ(nodes(*f.doc, "//p[1]/@title/parent::*"), String("p1"));
  EXPECT_EQ(nodes(*f.doc, "//p[1]/@title/ancestor::div"), String("a"));
  EXPECT_EQ(nodes(*f.doc, "//p[1]/@title/preceding::*"), String(""));
  EXPECT_EQ(nodes(*f.p1, "@title/following::text()"), String("#text #text #text"));
}

TEST(XPath, NamesAndFunctions) {
  Fixture f;
  EXPECT_EQ(str(*f.doc, "local-name(//p)"), String("p"));
  EXPECT_EQ(str(*f.doc, "name(//span)"), String("span"));
  EXPECT_EQ(str(*f.doc, "namespace-uri(//p)"), String("http://www.w3.org/1999/xhtml"));
  EXPECT_EQ(str(*f.a, "name(comment())"), String(""));
  EXPECT_EQ(str(*f.a, "name(processing-instruction())"), String("pi"));
  EXPECT_EQ(str(*f.doc, "name(/)"), String(""));
  EXPECT_EQ(str(*f.p1, "name()"), String("p"));
  EXPECT_TRUE(boolean(*f.p1, "lang('en')"));
  EXPECT_TRUE(boolean(*f.p1, "lang('EN-us')"));
  EXPECT_FALSE(boolean(*f.p1, "lang('e')"));
  EXPECT_FALSE(boolean(*f.p3, "lang('en')"));
  EXPECT_EQ(str(*f.doc, "string(//p)"), String("one"));  // first in document order
  EXPECT_EQ(str(*f.doc, "string(/)"), String("onetwothree"));
  EXPECT_TRUE(std::isnan(num(*f.doc, "sum(//p[1]/@id)")));
  EXPECT_EQ(num(*f.doc, "count(id('a')/p)"), 2.0);
}

// Chrome: in an HTML document, name tests match HTML elements case-insensitively.
TEST(XPath, HtmlCaseRules) {
  Fixture f;
  EXPECT_EQ(nodes(*f.doc, "//P"), String("p1 p2 p3"));
  EXPECT_EQ(nodes(*f.doc, "//Div/Span"), String("s1"));
  EXPECT_EQ(nodes(*f.doc, "/HTML/BODY"), String("#BODY"));
  EXPECT_EQ(nodes(*f.doc, "//p[@ID]"), String(""));  // attribute names stay exact
  // An XML document is case-sensitive and unprefixed tests address null-namespace elements.
  Document::Init init;
  init.type = DocumentType_::XML;
  init.contentType = "application/xml";
  RefPtr<Document> xml = Document::create(init);
  IgnoredExceptionState es;
  RefPtr<Element> root = xml->createElementNS(AtomicString::null(), AtomicString("Root"), es);
  xml->appendChild(root, es);
  RefPtr<Element> item = xml->createElementNS(AtomicString::null(), AtomicString("Item"), es);
  root->appendChild(item, es);
  EXPECT_EQ(num(*xml, "count(//Item)"), 1.0);
  EXPECT_EQ(num(*xml, "count(//item)"), 0.0);
  EXPECT_EQ(num(*xml, "count(/root)"), 0.0);
  RefPtr<Element> xhtmlP = xml->createElementNS(AtomicString("http://www.w3.org/1999/xhtml"), AtomicString("p"), es);
  root->appendChild(xhtmlP, es);
  EXPECT_EQ(num(*xml, "count(//p)"), 0.0);
}

TEST(XPath, Namespaces) {
  Document::Init init;
  init.type = DocumentType_::XML;
  init.contentType = "application/xml";
  RefPtr<Document> doc = Document::create(init);
  IgnoredExceptionState es;
  RefPtr<Element> root = doc->createElementNS(AtomicString::null(), AtomicString("root"), es);
  doc->appendChild(root, es);
  root->setAttributeNS(AtomicString("http://www.w3.org/2000/xmlns/"), AtomicString("xmlns:n"), AtomicString(kNS), es);
  RefPtr<Element> i1 = doc->createElementNS(AtomicString(kNS), AtomicString("n:item"), es);
  i1->setAttribute(AtomicString("id"), AtomicString("i1"), es);
  i1->setAttributeNS(AtomicString(kNS), AtomicString("n:attr"), AtomicString("v"), es);
  root->appendChild(i1, es);
  RefPtr<Element> i2 = doc->createElementNS(AtomicString::null(), AtomicString("item"), es);
  i2->setAttribute(AtomicString("id"), AtomicString("i2"), es);
  root->appendChild(i2, es);
  RefPtr<Element> i3 = doc->createElementNS(AtomicString("http://other"), AtomicString("o:item"), es);
  i3->setAttribute(AtomicString("id"), AtomicString("i3"), es);
  root->appendChild(i3, es);

  RefPtr<NodeXPathNSResolver> res = NodeXPathNSResolver::create(*root);
  EXPECT_EQ(nodes(*doc, "//n:item", res.get()), String("i1"));
  EXPECT_EQ(nodes(*doc, "//item", res.get()), String("i2"));
  EXPECT_EQ(nodes(*doc, "//n:*", res.get()), String("i1"));
  EXPECT_EQ(nodes(*doc, "//*[local-name() = 'item']", res.get()), String("i1 i2 i3"));
  EXPECT_EQ(nodes(*doc, "//*[namespace-uri() = 'http://other']", res.get()), String("i3"));
  EXPECT_EQ(nodes(*doc, "//n:item/@n:attr/..", res.get()), String("i1"));
  EXPECT_EQ(num(*doc, "count(//@*)"), 4.0);  // the xmlns declaration is not an attribute
  EXPECT_EQ(errorOf(*doc, "name(//o:item)", res.get()), kNamespace);
  EXPECT_EQ(errorOf(*doc, "//zz:item", res.get()), kNamespace);
  EXPECT_EQ(errorOf(*doc, "//n:item", nullptr), kNamespace);
  EXPECT_EQ(errorOf(*doc, "//item", nullptr), 0);
}

TEST(XPath, Comparisons) {
  Fixture f;
  EXPECT_TRUE(boolean(*f.doc, "//p = 'two'"));
  EXPECT_TRUE(boolean(*f.doc, "//p != 'one'"));  // some p differs
  EXPECT_FALSE(boolean(*f.doc, "//p = 'zzz'"));
  EXPECT_TRUE(boolean(*f.doc, "not(//p = 'zzz')"));
  EXPECT_FALSE(boolean(*f.doc, "//nothing = ''"));
  EXPECT_FALSE(boolean(*f.doc, "//nothing != ''"));
  EXPECT_FALSE(boolean(*f.doc, "//p/@id = //span/@id"));
  EXPECT_TRUE(boolean(*f.doc, "//p/@id = //*/@id"));
  EXPECT_TRUE(boolean(*f.doc, "//p = true()"));
  EXPECT_TRUE(boolean(*f.doc, "//nothing = false()"));
  EXPECT_TRUE(boolean(*f.doc, "'3' = 3.0"));
  EXPECT_TRUE(boolean(*f.doc, "'abc' = 'abc'"));
  EXPECT_FALSE(boolean(*f.doc, "'a' < 'b'"));  // NaN comparisons
  EXPECT_TRUE(boolean(*f.doc, "'2' < '10'"));
  EXPECT_TRUE(boolean(*f.doc, "true() = 1"));
  EXPECT_TRUE(boolean(*f.doc, "2 <= 2 and 3 >= 3 and 3 > 2"));
  EXPECT_FALSE(boolean(*f.doc, "(0 div 0) = (0 div 0)"));
  EXPECT_TRUE(boolean(*f.doc, "(0 div 0) != (0 div 0)"));
  EXPECT_TRUE(boolean(*f.doc, "false() or 1"));
  EXPECT_TRUE(boolean(*f.doc, "count(//p) = 3"));
  EXPECT_FALSE(boolean(*f.doc, "1 < //nothing"));
}

// domxpath/ XPathResult types and accessors (DOM §8.3).
TEST(XPath, ResultTypes) {
  Fixture f;
  ExceptionState es;
  RefPtr<XPathResult> r = ev(*f.doc, "//p", XPathResult::ANY_TYPE);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->resultType(), static_cast<uint16_t>(XPathResult::UNORDERED_NODE_ITERATOR_TYPE));
  EXPECT_EQ(r->iterateNext(es), f.p1.get());
  EXPECT_EQ(r->iterateNext(es), f.p2.get());
  EXPECT_EQ(r->iterateNext(es), f.p3.get());
  EXPECT_TRUE(r->iterateNext(es) == nullptr);
  EXPECT_FALSE(es.hadException());
  r->snapshotLength(es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();

  EXPECT_EQ(ev(*f.doc, "1", XPathResult::ANY_TYPE)->resultType(), static_cast<uint16_t>(XPathResult::NUMBER_TYPE));
  EXPECT_EQ(ev(*f.doc, "'s'", XPathResult::ANY_TYPE)->resultType(), static_cast<uint16_t>(XPathResult::STRING_TYPE));
  EXPECT_EQ(ev(*f.doc, "true()", XPathResult::ANY_TYPE)->resultType(), static_cast<uint16_t>(XPathResult::BOOLEAN_TYPE));
  EXPECT_EQ(ev(*f.doc, "//p", XPathResult::ORDERED_NODE_ITERATOR_TYPE)->resultType(),
            static_cast<uint16_t>(XPathResult::ORDERED_NODE_ITERATOR_TYPE));

  r = ev(*f.doc, "//p", XPathResult::UNORDERED_NODE_SNAPSHOT_TYPE);
  EXPECT_EQ(r->snapshotLength(es), 3u);
  EXPECT_EQ(r->snapshotItem(2, es), f.p3.get());
  EXPECT_TRUE(r->snapshotItem(3, es) == nullptr);
  EXPECT_FALSE(es.hadException());
  r->numberValue(es);
  EXPECT_TRUE(es.hadException());
  es.clear();

  r = ev(*f.doc, "//p", XPathResult::FIRST_ORDERED_NODE_TYPE);
  EXPECT_EQ(r->singleNodeValue(es), f.p1.get());
  r = ev(*f.doc, "//p", XPathResult::ANY_UNORDERED_NODE_TYPE);
  EXPECT_EQ(r->singleNodeValue(es), f.p1.get());
  r = ev(*f.doc, "//nothing", XPathResult::FIRST_ORDERED_NODE_TYPE);
  EXPECT_TRUE(r->singleNodeValue(es) == nullptr);
  EXPECT_FALSE(es.hadException());

  // Conversions of a node-set into scalar types.
  EXPECT_EQ(str(*f.doc, "//p"), String("one"));
  EXPECT_TRUE(boolean(*f.doc, "//p"));
  EXPECT_TRUE(std::isnan(num(*f.doc, "//p")));

  // Node-set types need a node-set expression.
  EXPECT_EQ(errorOf(*f.doc, "1 + 1", nullptr, XPathResult::ORDERED_NODE_SNAPSHOT_TYPE), -1);
  EXPECT_EQ(errorOf(*f.doc, "'x'", nullptr, XPathResult::FIRST_ORDERED_NODE_TYPE), -1);
  EXPECT_EQ(errorOf(*f.doc, "//p", nullptr, 10), kNotSupported);
  // A fragment is not a valid context node.
  RefPtr<DocumentFragment> frag = f.doc->createDocumentFragment();
  EXPECT_EQ(errorOf(*frag, "//p"), kNotSupported);
}

TEST(XPath, IteratorInvalidation) {
  Fixture f;
  ExceptionState es;
  RefPtr<XPathResult> it = ev(*f.doc, "//p", XPathResult::ORDERED_NODE_ITERATOR_TYPE);
  RefPtr<XPathResult> snap = ev(*f.doc, "//p", XPathResult::ORDERED_NODE_SNAPSHOT_TYPE);
  EXPECT_EQ(it->iterateNext(es), f.p1.get());
  EXPECT_FALSE(it->invalidIteratorState());
  f.b->removeChild(*f.p3, es);
  EXPECT_TRUE(it->invalidIteratorState());
  EXPECT_TRUE(it->iterateNext(es) == nullptr);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  EXPECT_EQ(snap->snapshotLength(es), 3u);  // snapshots are unaffected
  EXPECT_EQ(snap->snapshotItem(2, es), f.p3.get());
  // An empty iterator goes stale too.
  RefPtr<XPathResult> empty = ev(*f.doc, "//nothing", XPathResult::ORDERED_NODE_ITERATOR_TYPE);
  make(*f.doc, "i", f.body.get());
  EXPECT_TRUE(empty->invalidIteratorState());
}

TEST(XPath, CompiledExpressionReuse) {
  Fixture f;
  ExceptionState es;
  RefPtr<XPathExpression> expr = XPathEvaluator::createExpression("count(//p)", nullptr, es);
  ASSERT_TRUE(expr);
  EXPECT_EQ(expr->source(), String("count(//p)"));
  EXPECT_EQ(expr->evaluate(*f.doc, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 3.0);
  make(*f.doc, "p", f.b.get());
  EXPECT_EQ(expr->evaluate(*f.doc, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 4.0);
  EXPECT_EQ(expr->evaluate(*f.b, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 4.0);
  RefPtr<XPathExpression> rel = XPathEvaluator::createExpression("count(p)", nullptr, es);
  EXPECT_EQ(rel->evaluate(*f.b, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 2.0);
  EXPECT_EQ(rel->evaluate(*f.a, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 2.0);
  EXPECT_EQ(rel->evaluate(*f.body, XPathResult::NUMBER_TYPE, nullptr, es)->numberValue(es), 0.0);
  // A detached tree: '/' is the tree root.
  RefPtr<Element> loose = make(*f.doc, "section");
  RefPtr<Element> inner = make(*f.doc, "em", loose.get());
  EXPECT_EQ(nodes(*inner, "/"), String("#SECTION"));
  EXPECT_EQ(nodes(*inner, "/*"), String("#EM"));
  EXPECT_EQ(nodes(*inner, "//em"), String("#EM"));
}

// domxpath/ syntax errors are SyntaxError DOMExceptions (DOM §8.1.1).
TEST(XPath, SyntaxErrors) {
  Fixture f;
  const char* bad[] = {"",         "//",         "a b",        "foo(",       "unknownfn()", "1 +",        "a[",       "$x",
                       "child::",  "@@a",        "count()",    "not(1, 2)",  "'abc",        "a ! b",      ")",        "a/",
                       "1 2",      "text(1)",    "foo:bar()",  "bogus::a",   "a[1",         "(1",         "1 div",    "a | ",
                       "..a",      "child::*::a", "//@",       "/ /",        "a b c",       "[1]",        "1]",       "a,b",
                       "processing-instruction(a)", "node(",   "substring('a')", "concat('a')", "true(1)", "id()",     "lang()"};
  for (const char* b : bad) {
    ExceptionState es;
    RefPtr<XPathExpression> e = XPathEvaluator::createExpression(b, nullptr, es);
    EXPECT_TRUE(!e && es.hadException() && es.code() == DOMExceptionCode::SyntaxError) << b;
  }
  const char* good[] = {"a-b",   "div div div", "* * *",   "a/*",      ". | .",   "child::*/ancestor-or-self::node()", "- - 1",
                        "processing-instruction('x')", "a[1][2]", "@*", "//*[@a]", "1 div 2 mod 3", "a and b or c", "and", "div",
                        "mod and or", "(a)/b", "(a)[1]//b", "id('x')/y", "text()", ".5 + 5.", "'a'='b'", "a/.//b/..",
                        "string(.)", "ancestor::a", "following::a/preceding-sibling::b", "namespace::a"};
  for (const char* g : good) {
    ExceptionState es;
    RefPtr<XPathExpression> e = XPathEvaluator::createExpression(g, nullptr, es);
    EXPECT_TRUE(e && !es.hadException()) << g;
  }
  ExceptionState es;
  RefPtr<NodeXPathNSResolver> res = NodeXPathNSResolver::create(*f.doc);
  EXPECT_TRUE(!XPathEvaluator::createExpression("a:*", res.get(), es) && es.code() == DOMExceptionCode::NamespaceError);
}

// Type errors raised while evaluating (a node-set was required).
TEST(XPath, RuntimeTypeErrors) {
  Fixture f;
  EXPECT_EQ(errorOf(*f.doc, "count('a')"), -1);
  EXPECT_EQ(errorOf(*f.doc, "sum(1)"), -1);
  EXPECT_EQ(errorOf(*f.doc, "'a' | //p"), -1);
  EXPECT_EQ(errorOf(*f.doc, "'a'/p"), -1);
  EXPECT_EQ(errorOf(*f.doc, "(1)[1]"), -1);
  EXPECT_EQ(errorOf(*f.doc, "local-name(1)"), -1);
}

// Hostile expressions must fail cleanly, never crash or hang.
TEST(XPath, HostileInput) {
  Fixture f;
  auto code = [&](const std::string& s) {
    ExceptionState es;
    XPathEvaluator::createExpression(String::fromUtf8(s), nullptr, es);
    return es.hadException() ? static_cast<int>(es.code()) : 0;
  };
  EXPECT_EQ(code(std::string(5000, '(') + "1" + std::string(5000, ')')), kSyntax);
  EXPECT_EQ(code(std::string(5000, '(')), kSyntax);
  std::string chain = "1";
  for (int i = 0; i < 5000; ++i) chain += "+1";
  EXPECT_EQ(code(chain), kSyntax);
  EXPECT_EQ(code(std::string(100000, '-') + "1"), 0);
  EXPECT_EQ(code("a" + std::string(2000, '[')), kSyntax);
  std::string preds = "a";
  for (int i = 0; i < 300; ++i) preds += "[b" + std::to_string(i) + "]";
  EXPECT_EQ(code(preds), 0);
  EXPECT_EQ(code(std::string("a\0b", 3)), kSyntax);
  (void)code("\xff\xfe");  // must simply not crash
  EXPECT_EQ(num(*f.doc, "count(//p) + 1000000000000000000000000000000"), 1e30 + 3);
  EXPECT_FALSE(boolean(*f.doc, "//* = 'no such text'"));
}

// A larger document: ordering, de-duplication and positional predicates at scale.
TEST(XPath, LargeDocument) {
  Fixture f;
  IgnoredExceptionState es;
  RefPtr<Element> list = make(*f.doc, "ul", f.body.get(), "list");
  for (int i = 0; i < 600; ++i) {
    RefPtr<Element> li = make(*f.doc, "li", list.get());
    text(*f.doc, *li, std::to_string(i).c_str());
    RefPtr<Element> em = make(*f.doc, "em", li.get());
    em->setAttribute(AtomicString("n"), AtomicString(String::number(i)), es);
  }
  EXPECT_EQ(num(*f.doc, "count(//li)"), 600.0);
  EXPECT_EQ(num(*f.doc, "count(//li | //em | //li)"), 1200.0);
  EXPECT_EQ(num(*f.doc, "count(//li/following-sibling::li)"), 599.0);
  EXPECT_EQ(num(*f.doc, "count(//em/preceding::li)"), 599.0);
  EXPECT_EQ(str(*f.doc, "//li[300]/em/@n"), String("299"));
  EXPECT_EQ(str(*f.doc, "//li[last()]"), String("599"));
  EXPECT_EQ(num(*f.doc, "sum(//em/@n)"), 599.0 * 600.0 / 2);
  EXPECT_EQ(nodes(*f.doc, "//li[em/@n = 42]"), String("#LI"));
  EXPECT_EQ(num(*f.doc, "count(//ul//node()[self::li or self::em][position() mod 2 = 0])"), 300.0);
  EXPECT_EQ(num(*f.doc, "count(//em/ancestor::*)"), 603.0);
  EXPECT_EQ(num(*f.doc, "count(//em/ancestor-or-self::*)"), 1203.0);
}

// ---- WPT ports (domxpath/, wpt 3d98b9b) -------------------------------------------------------------------------
namespace {
// <div id=context> holding the children described by tiny (tag, text, inner-tag, inner-text) rows.
struct Ctx {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> context;
  Ctx() {
    IgnoredExceptionState es;
    RefPtr<Element> html = make(*doc, "html", doc.get());
    RefPtr<Element> body = make(*doc, "body", html.get());
    context = make(*doc, "div", body.get(), "context");
  }
  void add(const char* tag, const char* txt = nullptr, const char* inner = nullptr, const char* innerTxt = nullptr) {
    RefPtr<Element> e = make(*doc, tag, context.get());
    if (txt) text(*doc, *e, txt);
    if (inner) {
      RefPtr<Element> i = make(*doc, inner, e.get());
      if (innerTxt) text(*doc, *i, innerTxt);
    }
  }
  String s(const char* x) { return str(*context, x); }
  bool b(const char* x) { return boolean(*context, x); }
  double n(const char* x) { return num(*context, x); }
};
}  // namespace

// domxpath/booleans.html and numbers.html: operators depending on the context node.
TEST(XPath, WptBooleansAndNumbers) {
  Ctx c;
  c.add("span"); c.add("span"); c.add("span"); c.add("br"); c.add("br");
  EXPECT_TRUE(c.b("(./span)[4] or ./br[2]"));
  EXPECT_TRUE(c.b("count((./span)[3]) = count(./br[2])"));
  EXPECT_FALSE(c.b("count((./span)[3]) != count(./br[2])"));
  EXPECT_TRUE(c.b("count((./span)[3]) < count(./br)"));
  EXPECT_FALSE(c.b("count((./span)[3]) > count(./br[2])"));
  EXPECT_FALSE(c.b("count((./span)[3]) >= count(./br)"));
  EXPECT_EQ(c.n("count((./span)[1]) + count(./br)"), 3.0);
  EXPECT_EQ(c.n("count((./span)[1]) - count(./br)"), -1.0);
  EXPECT_EQ(c.n("count((./span)[1]) * count(./br)"), 2.0);
  EXPECT_EQ(c.n("count((./span)[1]) div count(./br)"), 0.5);
  EXPECT_EQ(c.n("count((./span)[1]) mod count(./br)"), 1.0);
}

// domxpath/fn-concat.html, fn-contains.html, fn-starts-with.html.
TEST(XPath, WptConcatContainsStartsWith) {
  { Ctx c; c.add("span", "foo"); c.add("span", "bar"); c.add("b", "ber");
    EXPECT_EQ(c.s("concat((./span)[2], ./b)"), String("barber")); }
  { Ctx c; c.add("span", "bar bar"); c.add("span", "bar", "b", "ber"); c.add("b", "bar");
    EXPECT_TRUE(c.b("contains((./span)[1], ./b)")); }
  { Ctx c; c.add("span", "foo"); c.add("span", "bar", "b", "ber"); c.add("b", "bar");
    EXPECT_TRUE(c.b("starts-with((./span)[2], ./b)")); }
}

// domxpath/fn-substring.html, fn-substring-before.html, fn-substring-after.html, fn-translate.html.
TEST(XPath, WptSubstringAndTranslate) {
  { Ctx c; c.add("span", "^^^bar$$$"); c.add("span"); c.add("br"); c.add("br"); c.add("br"); c.add("br");
    EXPECT_EQ(c.s("substring((./span)[1], count(./br))"), String("bar$$$")); }
  { Ctx c; c.add("span", "^^^bar$$$"); c.add("span", "bar", "b", "$"); c.add("b", "bar");
    EXPECT_EQ(c.s("substring-before((./span)[1], ./b)"), String("^^^")); }
  { Ctx c; c.add("span", "^^^bar$$$"); c.add("span", "bar", "b", "^"); c.add("b", "bar");
    EXPECT_EQ(c.s("substring-after((./span)[1], ./b)"), String("$$$")); }
  { Ctx c; c.add("span", "^^^bar$$$"); c.add("span", nullptr, "b", "^^^"); c.add("b", "bar"); c.add("b", "foo");
    EXPECT_EQ(c.s("translate((./span)[1], (./b)[1], ./b[2])"), String("^^^foo$$$")); }
}

// domxpath/fn-normalize-space.html.
TEST(XPath, WptNormalizeSpace) {
  Fixture f;
  IgnoredExceptionState es;
  RefPtr<Element> t = make(*f.doc, "div", f.body.get(), "target");
  text(*f.doc, *t, " a ");
  make(*f.doc, "br", t.get());
  text(*f.doc, *t, " b");
  EXPECT_EQ(str(*t, "normalize-space()"), String("a b"));
  EXPECT_EQ(str(*f.doc, "normalize-space(\" a \t  b\r\nc \")"), String("a b c"));
  EXPECT_EQ(str(*f.doc, "normalize-space(\"y\x0B\x0C\x0E\x0Fz\")"), String("y\x0B\x0C\x0E\x0Fz"));
  ExceptionState es2;
  RefPtr<XPathResult> r = XPathEvaluator::evaluate(String::fromUtf8("normalize-space(\"\xC2\xA0 \xE3\x80\x80\")"), *f.doc, nullptr,
                                                    XPathResult::STRING_TYPE, nullptr, es2);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->stringValue(es2), String::fromUtf8("\xC2\xA0 \xE3\x80\x80"));
}

// domxpath/predicates.html: an expression in a predicate does not change the context node.
TEST(XPath, WptPredicates) {
  Ctx c;
  RefPtr<Element> t1 = make(*c.doc, "table", c.context.get());
  RefPtr<Element> t2 = make(*c.doc, "table", c.context.get());
  for (int i = 0; i < 4; ++i) make(*c.doc, "th", t2.get());
  RefPtr<Element> t3 = make(*c.doc, "table", c.context.get());
  ExceptionState es;
  RefPtr<XPathResult> r = XPathEvaluator::evaluate("(//table)[count((//table)[2]/descendant::th)-1]", *c.doc->documentElement(), nullptr,
                                                    XPathResult::ORDERED_NODE_SNAPSHOT_TYPE, nullptr, es);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->snapshotLength(es), 1u);
  EXPECT_TRUE(r->snapshotItem(0, es) == t3.get());
  (void)t1;
}

// domxpath/node-set-tree-order.html.
TEST(XPath, WptNodeSetTreeOrder) {
  Ctx c;
  c.add("span"); c.add("p");
  EXPECT_EQ(nodes(*c.context, "(./p | ./span)[last()]"), String("#P"));
}

// domxpath/elements-are-parents-of-their-attributes.html.
TEST(XPath, WptAttributeParents) {
  Ctx c;
  IgnoredExceptionState es;
  c.context->setAttribute(AtomicString("foo"), AtomicString("bar"), es);
  EXPECT_EQ(nodes(*c.context, "@foo/parent::*"), String("context"));
  EXPECT_EQ(nodes(*c.context, "node()"), String(""));
}

// domxpath/evaluate-non-node-set-result-type.html.
TEST(XPath, WptNonNodeSetResultType) {
  Fixture f;
  for (uint16_t t : {XPathResult::UNORDERED_NODE_ITERATOR_TYPE, XPathResult::ORDERED_NODE_ITERATOR_TYPE,
                     XPathResult::UNORDERED_NODE_SNAPSHOT_TYPE, XPathResult::ORDERED_NODE_SNAPSHOT_TYPE,
                     XPathResult::ANY_UNORDERED_NODE_TYPE, XPathResult::FIRST_ORDERED_NODE_TYPE})
    EXPECT_EQ(errorOf(*f.doc, "string(/)", nullptr, t), -1);
}

// domxpath/fns-name-related.html (built with createElementNS instead of parsing the XML string).
TEST(XPath, WptNameRelated) {
  Document::Init init;
  init.type = DocumentType_::XML;
  init.contentType = "application/xml";
  RefPtr<Document> xml = Document::create(init);
  IgnoredExceptionState es;
  RefPtr<Element> root = xml->createElementNS(AtomicString::null(), AtomicString("root"), es);
  xml->appendChild(root, es);
  RefPtr<Element> beta = xml->createElementNS(AtomicString("http://example.com/alpha"), AtomicString("alpha:beta"), es);
  beta->setAttributeNS(AtomicString("http://example.com/gamma"), AtomicString("gamma:delta"), AtomicString("epsilon"), es);
  root->appendChild(beta, es);
  EXPECT_EQ(str(*root, "name(./*[1])"), String("alpha:beta"));
  EXPECT_EQ(str(*root, "local-name(./*[1])"), String("beta"));
  EXPECT_EQ(str(*root, "namespace-uri(./*[1])"), String("http://example.com/alpha"));
  EXPECT_EQ(str(*root, "name(./*[1]/@*)"), String("gamma:delta"));
  EXPECT_EQ(str(*root, "local-name(./*[1]/@*)"), String("delta"));
  EXPECT_EQ(str(*root, "namespace-uri(./*[1]/@*)"), String("http://example.com/gamma"));
}

// Regression (verifier): a step from many context nodes must not grow with contexts x axis size.
TEST(XPath, ManyContextsBounded) {
  Ctx c;
  for (int i = 0; i < 3000; ++i) c.add("i");
  EXPECT_EQ(c.n("count(//*/following::*)"), 2999.0);
  EXPECT_EQ(c.n("round(0.49999999999999994)"), 0.0);
}

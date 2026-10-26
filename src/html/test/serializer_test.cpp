// html-serializer tests: the Chrome capture tests/conformance/html5lib_serializer/probes/markup.chrome.json
// (HTML fragment serialization, XML serialization with prefix generation, the markup setters, getHTML with
// declarative shadow roots) replayed against the engine, plus the require-well-formed flag, depth and
// escaping edge cases.
#include <functional>
#include <string>

#include "base/file.h"
#include "base/json.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/markup/xml_serializer.h"
#include "html/parser/html_parser.h"
#include "html/parser/template_content.h"
#include "html/serializer.h"

using namespace web;
using namespace web::html;

namespace {

String str(const std::string& s) { return String::fromUtf8(s); }
AtomicString atom(const JsonValue& v) { return v.isNull() ? AtomicString::null() : AtomicString(str(v.asString())); }

RefPtr<dom::Document> newXMLDocument() {
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("about:blank"));
  init.type = dom::DocumentType_::XML;
  init.contentType = "application/xml";
  return dom::Document::create(init);
}

RefPtr<dom::Node> build(dom::Document& doc, const JsonValue& n) {
  ExceptionState es;
  const std::string& k = n.get("k").asString();
  if (k == "e") {
    RefPtr<dom::Element> el = doc.createElementNS(atom(n.get("ns")), atom(n.get("q")), es);
    for (const JsonValue& a : n.get("a").asArray()) el->setAttributeNS(atom(a[0]), atom(a[1]), atom(a[2]), es);
    for (const JsonValue& c : n.get("c").asArray()) el->appendChild(build(doc, c), es);
    return el;
  }
  if (k == "t") return doc.createTextNode(str(n.get("s").asString()));
  if (k == "c") return doc.createComment(str(n.get("s").asString()));
  if (k == "pi") return doc.createProcessingInstruction(str(n.get("t").asString()), str(n.get("d").asString()), es);
  if (k == "cd") return doc.createCDATASection(str(n.get("s").asString()), es);
  if (k == "dt") return dom::DocumentType::create(doc, str(n.get("n").asString()), str(n.get("p").asString()), str(n.get("s").asString()));
  RefPtr<dom::DocumentFragment> f = doc.createDocumentFragment();  // "f"
  for (const JsonValue& c : n.get("c").asArray()) f->appendChild(build(doc, c), es);
  return f;
}

const JsonValue& capture() {
  static JsonValue value = [] {
    auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/conformance/html5lib_serializer/probes/markup.chrome.json");
    auto outer = text ? JsonValue::parse(*text) : std::nullopt;
    auto inner = outer && outer->isString() ? JsonValue::parse(outer->asString()) : std::nullopt;
    return inner ? *inner : JsonValue::array();
  }();
  return value;
}

String errName(const ExceptionState& es) {
  switch (es.code()) {
    case DOMExceptionCode::SyntaxError: return "SyntaxError";
    case DOMExceptionCode::NoModificationAllowedError: return "NoModificationAllowedError";
    case DOMExceptionCode::InvalidStateError: return "InvalidStateError";
    default: return "other";
  }
}

// The fixture of the probe: an HTML document html/head/title/body with the context element inside.
struct Fixture {
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> el;
};

Fixture fixture(const std::string& ctx) {
  Fixture f;
  f.doc = dom::Document::createHTML();
  ExceptionState es;
  auto mk = [&](const char* name) { return f.doc->createElement(AtomicString(name), es); };
  RefPtr<dom::Element> html = mk("html"), head = mk("head"), title = mk("title"), body = mk("body");
  f.doc->appendChild(html, es);
  html->appendChild(head, es);
  head->appendChild(title, es);
  html->appendChild(body, es);
  if (ctx == "html") f.el = html;
  else if (ctx == "body") f.el = body;
  else {
    f.el = mk(ctx.c_str());
    if (ctx == "td") {
      RefPtr<dom::Element> t = mk("table"), tb = mk("tbody"), tr = mk("tr");
      t->appendChild(tb, es);
      tb->appendChild(tr, es);
      tr->appendChild(f.el, es);
      body->appendChild(t, es);
    } else if (ctx == "tbody") {
      RefPtr<dom::Element> t = mk("table");
      t->appendChild(f.el, es);
      body->appendChild(t, es);
    } else {
      body->appendChild(f.el, es);
    }
  }
  return f;
}

// One case of the capture: our output or exception name, as the probe reports it.
void runCase(const JsonValue& c, String& out, String& err) {
  const std::string& m = c.get("m").asString();
  ExceptionState es;
  if (m == "xml" || m == "xmlinner" || m == "xmlouter") {
    RefPtr<dom::Document> doc = newXMLDocument();
    const JsonValue& root = c.get("root");
    if (m == "xml") {
      if (root.get("k").asString() == "d") {
        for (const JsonValue& k : root.get("c").asArray()) doc->appendChild(build(*doc, k), es);
        out = serializeXML(*doc, false, es);
      } else {
        out = XMLSerializer::create(*doc, es)->serializeToString(*build(*doc, root), es);
      }
    } else {
      RefPtr<dom::Node> n = build(*doc, root);
      doc->appendChild(n, es);
      auto& el = static_cast<dom::Element&>(*n);
      out = m == "xmlinner" ? innerHTML(el, es) : outerHTML(el, es);
    }
  } else if (m == "html" || m == "htmlouter" || m == "gethtml") {
    RefPtr<dom::Document> doc = dom::Document::createHTML();
    RefPtr<dom::Element> d = doc->createElement(AtomicString("div"), es);
    if (m == "gethtml") {
      RefPtr<dom::Element> body = doc->createElement(AtomicString("body"), es);
      doc->appendChild(body, es);  // not a valid tree; the div only needs to be connected for DSD
      body->appendChild(d, es);
      setHTMLUnsafe(*d, str(c.get("html").asString()));
      GetHTMLOptions o;
      o.serializableShadowRoots = c.get("opts").get("serializableShadowRoots").asBool();
      if (c.get("opts").has("wantRoots"))
        if (dom::Element* h = d->firstElementChild(); h && h->shadowRoot()) o.shadowRoots.push_back(h->shadowRoot());
      out = getHTML(*d, o);
    } else {
      setInnerHTML(*d, str(c.get("html").asString()), es);
      out = m == "html" ? innerHTML(*d) : outerHTML(*d->firstElementChild());
    }
  } else {  // "op"
    Fixture f = fixture(c.get("ctx").asString());
    const std::string& op = c.get("op").asString();
    String markup = str(c.get("markup").asString());
    if (op == "inner") setInnerHTML(*f.el, markup, es);
    else if (op == "outer") setOuterHTML(*f.el, markup, es);
    else if (op == "unsafe") setHTMLUnsafe(*f.el, markup);
    else if (op == "range") {
      RefPtr<dom::Range> r = dom::Range::create(*f.doc);
      r->selectNodeContents(*f.el, es);
      RefPtr<dom::DocumentFragment> frag = createContextualFragment(*r, markup, es);
      StringBuilder sb;
      bool first = true;
      for (dom::Node* n = frag ? frag->firstChild() : nullptr; n; n = n->nextSibling()) {
        if (!first) sb.append(u'|');
        first = false;
        if (n->isElementNode()) sb.append(outerHTML(static_cast<dom::Element&>(*n)));
        else sb.append(String("#") + String::number(static_cast<int>(n->nodeType())));
      }
      out = sb.releaseString();
    } else {
      insertAdjacentHTML(*f.el, str(op), markup, es);
    }
    if (op == "range") {
    } else if (op == "inner" && c.get("ctx").asString() == "template") {
      dom::DocumentFragment* content = templateContentOf(*f.el);
      out = outerHTML(static_cast<dom::Element&>(*content->firstChild())) + "|" + String::number(static_cast<int>(f.el->childCount()));
    } else if (op == "unsafe") {
      GetHTMLOptions o;
      o.serializableShadowRoots = true;
      out = getHTML(*f.el, o);
    } else {
      out = outerHTML(*f.doc->documentElement());
    }
  }
  if (es.hadException()) {
    err = errName(es);
    out = String();
  }
}

}  // namespace

TEST(Serializer, ChromeCapture) {
  const JsonValue& cases = capture();
  ASSERT_GT(cases.size(), 100u);
  int failures = 0;
  for (const JsonValue& c : cases.asArray()) {
    String out, err;
    runCase(c, out, err);
    String wantErr = c.has("err") ? str(c.get("err").asString()) : String();
    String wantOut = c.has("out") ? str(c.get("out").asString()) : String();
    if (out != wantOut || err != wantErr) {
      ++failures;
      fprintf(stderr, "case %s:\n  want %s %s\n  got  %s %s\n", c.get("name").asString().c_str(), wantOut.toUtf8().c_str(), wantErr.toUtf8().c_str(),
              out.toUtf8().c_str(), err.toUtf8().c_str());
    }
  }
  EXPECT_EQ(failures, 0);
}

TEST(Serializer, EscapeString) {
  EXPECT_EQ(escapeString(u"a&b<c>d\"e\u00a0", false), String(u"a&amp;b&lt;c&gt;d\"e&nbsp;"));
  EXPECT_EQ(escapeString(u"a&b<c>d\"e\u00a0", true), String(u"a&amp;b&lt;c&gt;d&quot;e&nbsp;"));
}

TEST(Serializer, RawTextAndScripting) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> div = doc->createElement(AtomicString("div"), es);
  setInnerHTML(*div, "<noscript>&lt;b&gt;</noscript>", es);
  // Scripting is disabled for a document without a script host: noscript text is escaped.
  EXPECT_EQ(innerHTML(*div), String("<noscript>&lt;b&gt;</noscript>"));
}

TEST(Serializer, ShadowRootOptions) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> host = doc->createElement(AtomicString("div"), es);
  dom::ShadowRootInit init;
  init.serializable = true;
  RefPtr<dom::ShadowRoot> sr = host->attachShadow(init, es);
  setShadowRootInnerHTML(*sr, "<i>x</i>", es);
  EXPECT_EQ(shadowRootInnerHTML(*sr), String("<i>x</i>"));
  EXPECT_EQ(innerHTML(*host), String(""));
  GetHTMLOptions o;
  o.serializableShadowRoots = true;
  EXPECT_EQ(getHTML(*host, o), String("<template shadowrootmode=\"open\" shadowrootserializable=\"\"><i>x</i></template>"));
  o.serializableShadowRoots = false;
  o.shadowRoots.push_back(sr);
  EXPECT_EQ(getHTML(*host, o), String("<template shadowrootmode=\"open\" shadowrootserializable=\"\"><i>x</i></template>"));
  EXPECT_EQ(getHTML(*sr, GetHTMLOptions()), String("<i>x</i>"));
}

TEST(Serializer, DeepTreesDoNotExhaustTheStack) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> root = doc->createElement(AtomicString("div"), es), cur = root;
  for (int i = 0; i < 20000; ++i) {
    RefPtr<dom::Element> n = doc->createElement(AtomicString("b"), es);
    cur->appendChild(n, es);
    cur = n;
  }
  String html = outerHTML(*root);
  EXPECT_EQ(html.length(), size_t(5 + 6) + 20000 * 7u - 0);  // <div></div> plus 20000 x <b></b>
  // The XML serializer is recursive: past its depth limit it throws instead of crashing.
  ExceptionState xes;
  String xml = serializeXML(*root, false, xes);
  EXPECT_TRUE(xes.hadException());
  EXPECT_EQ(xml.length(), 0u);
}

TEST(Serializer, RequireWellFormed) {
  RefPtr<dom::Document> doc = newXMLDocument();
  ExceptionState es;
  auto el = [&](const char* q) { return doc->createElementNS(AtomicString::null(), AtomicString(q), es); };
  auto fails = [&](dom::Node& n) {
    ExceptionState e;
    String s = serializeXML(n, true, e);
    return e.hadException() && e.code() == DOMExceptionCode::InvalidStateError && s.isEmpty();
  };
  auto ok = [&](dom::Node& n) {
    ExceptionState e;
    serializeXML(n, true, e);
    return !e.hadException();
  };
  RefPtr<dom::Element> a = el("a");
  EXPECT_TRUE(ok(*a));
  a->appendChild(doc->createTextNode("bad\x01"), es);
  EXPECT_FALSE(ok(*a));
  EXPECT_TRUE(fails(*a));
  RefPtr<dom::Element> b = el("b");
  b->appendChild(doc->createComment("x--y"), es);
  EXPECT_TRUE(fails(*b));
  RefPtr<dom::Element> c = el("c");
  c->appendChild(doc->createComment("trailing-"), es);
  EXPECT_TRUE(fails(*c));
  RefPtr<dom::Element> d = el("d");
  d->appendChild(doc->createProcessingInstruction("xml", "x", es), es);
  EXPECT_TRUE(fails(*d));
  RefPtr<dom::Element> e2 = el("e");
  e2->appendChild(doc->createCDATASection("a]]b", es), es);
  EXPECT_TRUE(ok(*e2));
  RefPtr<dom::Document> empty = newXMLDocument();
  EXPECT_TRUE(fails(*empty));
  RefPtr<dom::Element> attrs = el("f");
  attrs->setAttributeNS(AtomicString::null(), AtomicString("a"), AtomicString("v\x02"), es);
  EXPECT_TRUE(fails(*attrs));
  // Without the flag the same nodes serialize.
  ExceptionState lax;
  EXPECT_EQ(serializeXML(*a, false, lax), String("<a>bad\x01</a>"));
  EXPECT_FALSE(lax.hadException());
}

TEST(Serializer, ParseHTMLUnsafeAndContextualFragment) {
  RefPtr<dom::Document> base = dom::Document::createHTML();
  RefPtr<dom::Document> doc = parseHTMLUnsafe(*base, "<!DOCTYPE html><div id=h><template shadowrootmode=open shadowrootserializable>s</template></div>");
  dom::Element* h = doc->getElementById(AtomicString("h"));
  ASSERT_TRUE(h != nullptr);
  ASSERT_TRUE(h->shadowRoot() != nullptr);
  EXPECT_TRUE(doc->isHTMLDocument());

  ExceptionState es;
  RefPtr<dom::Range> r = dom::Range::create(*doc);
  RefPtr<dom::Text> t = doc->createTextNode("t");
  h->appendChild(t, es);
  r->setStart(*t, 0, es);
  RefPtr<dom::DocumentFragment> frag = createContextualFragment(*r, "<td>x</td><p>y</p>", es);
  ASSERT_TRUE(frag != nullptr);
  EXPECT_EQ(serializeFragment(*frag), String("x<p>y</p>"));  // a div context drops the stray td
}

TEST(Serializer, InsertAdjacentErrors) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> lone = doc->createElement(AtomicString("div"), es);
  insertAdjacentHTML(*lone, "afterEnd", "x", es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(es.code(), DOMExceptionCode::NoModificationAllowedError);
  es.clear();
  insertAdjacentHTML(*lone, "middle", "x", es);
  EXPECT_EQ(es.code(), DOMExceptionCode::SyntaxError);
  es.clear();
  insertAdjacentHTML(*lone, "BEFOREEND", "<i>1</i>", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(innerHTML(*lone), String("<i>1</i>"));
}

TEST(Serializer, XMLDocumentFragmentSetter) {
  RefPtr<dom::Document> doc = newXMLDocument();
  ExceptionState es;
  RefPtr<dom::Element> root = doc->createElementNS(AtomicString::null(), AtomicString("r"), es);
  doc->appendChild(root, es);
  setInnerHTML(*root, "<a x='1'>t</a><b/>", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(innerHTML(*root), String("<a x=\"1\">t</a><b/>"));
  setInnerHTML(*root, "<a>", es);  // not well-formed
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(es.code(), DOMExceptionCode::SyntaxError);
  EXPECT_EQ(innerHTML(*root), String("<a x=\"1\">t</a><b/>"));  // unchanged
}

TEST(Serializer, HostileNamespaceDeclarationsFailCleanly) {
  RefPtr<dom::Document> doc = newXMLDocument();
  ExceptionState es;
  RefPtr<dom::Element> root = doc->createElementNS(AtomicString::null(), AtomicString("r"), es);
  for (int i = 0; i < 12000; ++i) {
    String n = String::number(i);
    root->setAttributeNS(ns_names::kXMLNS, AtomicString(String("xmlns:p") + n), AtomicString(String("urn:") + n), es);
  }
  ExceptionState xes;
  String out = serializeXML(*root, false, xes);  // quadratic prefix bookkeeping is bounded by a work budget
  EXPECT_TRUE(xes.hadException());
  EXPECT_EQ(xes.code(), DOMExceptionCode::InvalidStateError);
  EXPECT_EQ(out.length(), 0u);
  // A thousand declarations are fine.
  RefPtr<dom::Element> ok = doc->createElementNS(AtomicString::null(), AtomicString("r"), es);
  for (int i = 0; i < 1000; ++i) {
    String n = String::number(i);
    ok->setAttributeNS(ns_names::kXMLNS, AtomicString(String("xmlns:p") + n), AtomicString(String("urn:") + n), es);
  }
  ExceptionState oes;
  EXPECT_GT(serializeXML(*ok, false, oes).length(), 20000u);
  EXPECT_FALSE(oes.hadException());
}

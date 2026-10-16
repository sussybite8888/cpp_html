#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {
RefPtr<Element> make(Document& doc, const char* tag) {
  IgnoredExceptionState es;
  return doc.createElement(AtomicString(tag), es);
}
}  // namespace

TEST(Dom, TreeMutationAndTraversal) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> body = make(*doc, "body");
  RefPtr<Element> div = make(*doc, "div");
  RefPtr<Text> text = doc->createTextNode("hello");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(body, es);
  body->appendChild(div, es);
  div->appendChild(text, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(text->isConnected());
  EXPECT_EQ(doc->documentElement(), html.get());
  EXPECT_EQ(doc->body(), body.get());
  EXPECT_EQ(div->textContent(), String("hello"));
  EXPECT_EQ(body->childCount(), 1u);
  EXPECT_EQ(div->tagName(), String("DIV"));
  EXPECT_EQ(div->nodeName(), String("DIV"));
  EXPECT_EQ(text->parentElement(), div.get());

  // HierarchyRequestError: inserting an ancestor into its descendant.
  div->appendChild(body, es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(static_cast<int>(es.code()), static_cast<int>(DOMExceptionCode::HierarchyRequestError));
  es.clear();

  RefPtr<Element> span = make(*doc, "span");
  div->insertBefore(span, text.get(), es);
  EXPECT_EQ(div->firstChild(), span.get());
  EXPECT_EQ(span->nextSibling(), text.get());
  EXPECT_EQ(NodeTraversal::index(*text), 1u);
  div->removeChild(*span, es);
  EXPECT_FALSE(span->isConnected());
  EXPECT_TRUE(span->parentNode() == nullptr);
  EXPECT_EQ(div->firstChild(), text.get());

  div->setTextContent("replaced", es);
  EXPECT_EQ(div->childCount(), 1u);
  EXPECT_EQ(div->textContent(), String("replaced"));
  EXPECT_TRUE(text->parentNode() == nullptr);  // old text detached
  EXPECT_GT(doc->domTreeVersion(), 0u);
}

TEST(Dom, AttributesAndIds) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> div = make(*doc, "div");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(div, es);
  div->setAttribute(AtomicString("ID"), AtomicString("main"), es);  // lowercased for HTML
  EXPECT_TRUE(div->hasAttribute(AtomicString("id")));
  EXPECT_EQ(div->idAttribute(), AtomicString("main"));
  EXPECT_EQ(doc->getElementById(AtomicString("main")), div.get());
  div->setClassName("a b  a");
  ASSERT_EQ(div->classNames().size(), 2u);
  EXPECT_EQ(div->classList()->length(), 2u);
  EXPECT_TRUE(div->classList()->contains("b"));
  div->classList()->toggle("c", std::nullopt, es);
  EXPECT_EQ(div->className(), String("a b c"));
  div->removeAttribute(AtomicString("id"));
  EXPECT_TRUE(doc->getElementById(AtomicString("main")) == nullptr);
  div->setAttribute(AtomicString("1bad"), AtomicString("x"), es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  Attr* attr = div->getAttributeNode(AtomicString("class"));
  ASSERT_TRUE(attr != nullptr);
  EXPECT_EQ(attr->value(), AtomicString("a b c"));
  attr->setValue(AtomicString("z"));
  EXPECT_EQ(div->className(), String("z"));
  RefPtr<Node> clone = div->cloneNode(false, es);
  EXPECT_EQ(static_cast<Element*>(clone.get())->className(), String("z"));
  EXPECT_TRUE(div->isEqualNode(clone.get()));
}

TEST(Dom, CollectionsAreLive) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  ExceptionState es;
  doc->appendChild(html, es);
  RefPtr<HTMLCollection> divs = doc->getElementsByTagName(AtomicString("div"));
  EXPECT_EQ(divs->length(), 0u);
  html->appendChild(make(*doc, "div"), es);
  html->appendChild(make(*doc, "DIV"), es);
  html->appendChild(make(*doc, "span"), es);
  EXPECT_EQ(divs->length(), 2u);
  RefPtr<HTMLCollection> byClass = doc->getElementsByClassName("x");
  static_cast<Element*>(html->firstChild())->setClassName("x y");
  EXPECT_EQ(byClass->length(), 1u);
  EXPECT_EQ(html->childNodes()->length(), 3u);
  EXPECT_EQ(html->children()->length(), 3u);
}

TEST(Dom, EventDispatchOrder) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> body = make(*doc, "body");
  RefPtr<Element> div = make(*doc, "div");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(body, es);
  body->appendChild(div, es);
  std::vector<std::string> log;
  auto listener = [&](const char* name) {
    return makeRef<NativeEventListener>([&log, name](Event& e) { log.push_back(std::string(name) + ":" + std::to_string(e.eventPhase())); });
  };
  body->addEventListener(AtomicString("click"), listener("body-capture"), true);
  body->addEventListener(AtomicString("click"), listener("body-bubble"), false);
  div->addEventListener(AtomicString("click"), listener("div-bubble"), false);
  div->addEventListener(AtomicString("click"), listener("div-capture"), true);
  AddEventListenerOptions once;
  once.once = true;
  div->addEventListener(AtomicString("click"), listener("div-once"), once);
  RefPtr<Event> click = Event::create(AtomicString("click"), true, true);
  div->dispatchEvent(*click);
  ASSERT_EQ(log.size(), 5u);
  EXPECT_EQ(log[0], std::string("body-capture:1"));
  EXPECT_EQ(log[1], std::string("div-capture:2"));
  EXPECT_EQ(log[2], std::string("div-bubble:2"));
  EXPECT_EQ(log[3], std::string("div-once:2"));
  EXPECT_EQ(log[4], std::string("body-bubble:3"));
  log.clear();
  div->dispatchEvent(*Event::create(AtomicString("click"), true, true));
  EXPECT_EQ(log.size(), 4u);  // once listener gone
  EXPECT_TRUE(click->target() == div.get());
  EXPECT_TRUE(click->currentTarget() == nullptr);
  // preventDefault result.
  div->addEventListener(AtomicString("click"), makeRef<NativeEventListener>([](Event& e) { e.preventDefault(); }), false);
  EXPECT_FALSE(div->dispatchEvent(*Event::create(AtomicString("click"), true, true)));
  EXPECT_TRUE(div->dispatchEvent(*Event::create(AtomicString("click"), true, false)));
}

TEST(Dom, RangesFollowMutations) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  ExceptionState es;
  doc->appendChild(html, es);
  RefPtr<Text> t = doc->createTextNode("abcdef");
  html->appendChild(t, es);
  RefPtr<Range> r = doc->createRange();
  r->setStart(*t, 2, es);
  r->setEnd(*t, 5, es);
  EXPECT_EQ(r->toString(), String("cde"));
  t->insertData(0, "XY", es);
  EXPECT_EQ(r->startOffset(), 4u);
  EXPECT_EQ(r->toString(), String("cde"));
  RefPtr<Text> second = t->splitText(5, es);
  EXPECT_EQ(r->endContainer(), second.get());
  EXPECT_EQ(r->endOffset(), 2u);
}

TEST(Dom, ShadowRootAndFlatTree) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> host = make(*doc, "div");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(host, es);
  RefPtr<ShadowRoot> root = host->attachShadow(ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  EXPECT_EQ(host->shadowRoot(), root.get());
  RefPtr<Element> inner = make(*doc, "span");
  root->appendChild(inner, es);
  EXPECT_TRUE(inner->isConnected());
  EXPECT_TRUE(inner->isInShadowTree());
  EXPECT_EQ(inner->getRootNode(), root.get());
  EXPECT_EQ(inner->getRootNode(GetRootNodeOptions{true}), doc.get());
  auto children = FlatTreeTraversal::children(*host);
  ASSERT_EQ(children.size(), 1u);
  EXPECT_EQ(children[0], inner.get());
  EXPECT_EQ(FlatTreeTraversal::parentElement(*inner), host.get());
  host->attachShadow(ShadowRootInit{}, es);
  EXPECT_TRUE(es.hadException());
}

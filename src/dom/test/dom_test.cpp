// DOM core tests and hand-ported WPT files (WPT is not vendored). Each
// TEST(Wpt..., ...) ports the assertions of one upstream file that the C++
// API can express; WebIDL conversion assertions (TypeError for null or
// non-Node arguments) belong to bindings-dom and are not ported.
// Upstream: https://github.com/web-platform-tests/wpt at commit
// 02f5da61b96a03debc12e3c6d37614ac504fd2d2:
//   dom/nodes/Node-appendChild.html
//   dom/nodes/Node-insertBefore.html (+ pre-insertion-validation-hierarchy.js, -notfound.js)
//   dom/nodes/Node-removeChild.html
//   dom/nodes/Node-replaceChild.html
//   dom/nodes/Node-isEqualNode.html
//   dom/nodes/Node-normalize.html
//   dom/nodes/Node-textContent.html
//   dom/nodes/Node-lookupNamespaceURI.html
//   dom/nodes/Node-isConnected.html
//   dom/nodes/Node-cloneNode.html
//   dom/nodes/name-validation.html
//   dom/nodes/Document-createElementNS.js
//   dom/nodes/Element-classlist.html
//   dom/nodes/ParentNode-append.html, ParentNode-prepend.html, ParentNode-replaceChildren.html
//   dom/nodes/ChildNode-before.html, ChildNode-after.html, ChildNode-replaceWith.html
//   dom/nodes/Text-splitText.html
//   dom/nodes/CharacterData-deleteData.html, CharacterData-replaceData.html, CharacterData-substringData.html
//   dom/nodes/Document-adoptNode.html, Document-importNode.html
//   dom/nodes/DOMImplementation-createDocument.html, DOMImplementation-createDocumentType.html
//   dom/nodes/attributes.html, attributes-namednodemap.html
//   dom/nodes/Element-getElementsByClassName.html, Document-getElementsByTagName.html
//   dom/events/Event-dispatch-handlers-changed.html
//   dom/events/Event-dispatch-reenter.html
//   dom/events/EventTarget-dispatchEvent.html
//   dom/events/Event-initEvent.html
//   dom/events/AddEventListenerOptions-once.any.js, AddEventListenerOptions-passive.any.js, AddEventListenerOptions-signal.any.js
//   dom/events/Event-dispatch-target-moved.html
//   dom/events/webkit-animation-end-event.html
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/event_loop.h"
#include "dom/abort_controller.h"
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
#include "loader/resource_loader.h"

using namespace web;
using namespace web::dom;

#define EXPECT_DOM_THROW(CODE, STMT)                                                                         \
  do {                                                                                                       \
    ExceptionState es_;                                                                                      \
    STMT;                                                                                                    \
    EXPECT_TRUE(es_.hadException() && es_.code() == DOMExceptionCode::CODE) << #CODE << " from: " << #STMT; \
  } while (0)
#define EXPECT_NO_DOM_THROW(STMT)                       \
  do {                                                  \
    ExceptionState es_;                                 \
    STMT;                                               \
    EXPECT_FALSE(es_.hadException()) << "from: " #STMT; \
  } while (0)

namespace {
IgnoredExceptionState ignored;
RefPtr<Element> make(Document& doc, const char* tag) { return doc.createElement(AtomicString(tag), ignored); }
// document.implementation.createHTMLDocument("title")
RefPtr<Document> htmlDoc(const char* title = "title") { return Document::createHTML()->implementation().createHTMLDocument(title); }
std::vector<Node*> kids(const Node& n) {
  std::vector<Node*> out;
  for (Node* c = n.firstChild(); c; c = c->nextSibling()) out.push_back(c);
  return out;
}
std::vector<Node*> nodes(std::initializer_list<Node*> l) { return std::vector<Node*>(l); }
RefPtr<DocumentType> doctype(Document& d) { return d.implementation().createDocumentType("html", "", "", ignored); }
RefPtr<Document> xmlDoc() { return Document::createHTML()->implementation().createDocument(AtomicString::null(), "", nullptr, ignored); }

// A Window stand-in so event paths reach a global object.
class TestWindow final : public EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  bool isWindow() const override { return true; }
};
class TestHost final : public DocumentHost {
 public:
  EventLoop loop;
  loader::ResourceFetcher fetcherObj{loop};
  RefPtr<TestWindow> window = makeRef<TestWindow>();
  EventLoop& eventLoop() override { return loop; }
  loader::ResourceFetcher& fetcher() override { return fetcherObj; }
  EventTarget* windowEventTarget() override { return window.get(); }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }
};

struct Logger {
  std::vector<std::string> log;
  RefPtr<EventListener> listener(std::string name) {
    return makeRef<NativeEventListener>([this, name](Event&) { log.push_back(name); });
  }
};
}  // namespace

// --- pre-existing coverage ---------------------------------------------------------------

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
  EXPECT_EQ(div->tagName(), String("DIV"));
  div->appendChild(body, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::HierarchyRequestError);
  es.clear();
  RefPtr<Element> span = make(*doc, "span");
  div->insertBefore(span, text.get(), es);
  EXPECT_EQ(div->firstChild(), span.get());
  EXPECT_EQ(NodeTraversal::index(*text), 1u);
  div->removeChild(*span, es);
  EXPECT_FALSE(span->isConnected());
  div->setTextContent("replaced", es);
  EXPECT_EQ(div->childCount(), 1u);
  EXPECT_TRUE(text->parentNode() == nullptr);
}

TEST(Dom, AttributesAndIds) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> div = make(*doc, "div");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(div, es);
  div->setAttribute(AtomicString("ID"), AtomicString("main"), es);  // lowercased for HTML
  EXPECT_EQ(doc->getElementById(AtomicString("main")), div.get());
  div->setClassName("a b  a");
  ASSERT_EQ(div->classNames().size(), 2u);
  div->classList()->toggle("c", std::nullopt, es);
  EXPECT_EQ(div->className(), String("a b c"));
  div->removeAttribute(AtomicString("id"));
  EXPECT_TRUE(doc->getElementById(AtomicString("main")) == nullptr);
  div->setAttribute(AtomicString("a b"), AtomicString("x"), es);  // whitespace is invalid (DOM §1.4)
  EXPECT_TRUE(es.hadException());
  es.clear();
  Attr* attr = div->getAttributeNode(AtomicString("class"));
  ASSERT_TRUE(attr != nullptr);
  attr->setValue(AtomicString("z"));
  EXPECT_EQ(div->className(), String("z"));
  RefPtr<Node> clone = div->cloneNode(false, es);
  EXPECT_TRUE(div->isEqualNode(clone.get()));
}

TEST(Dom, CollectionsAreLiveAndCached) {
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
  EXPECT_EQ(byClass->length(), 1u);  // attribute changes invalidate the cache
  EXPECT_EQ(html->childNodes()->length(), 3u);
  EXPECT_EQ(html->children()->length(), 3u);
  // Chrome identity (behaviors.chrome.json "identity").
  EXPECT_TRUE(doc->getElementsByTagName(AtomicString("div")) == divs);
  EXPECT_FALSE(doc->getElementsByTagName(AtomicString("DIV")) == divs);
  EXPECT_TRUE(doc->getElementsByClassName("x") == byClass);
  EXPECT_TRUE(doc->getElementsByName(AtomicString("n")) == doc->getElementsByName(AtomicString("n")));
  EXPECT_TRUE(doc->images() == doc->images());
  static_cast<Element*>(html->lastChild())->setAttribute(AtomicString("name"), AtomicString("n"), es);
  EXPECT_EQ(doc->getElementsByName(AtomicString("n"))->length(), 1u);
  // namedItem: first element by id or name, in one pass.
  static_cast<Element*>(html->firstChild())->setAttribute(AtomicString("name"), AtomicString("k"), es);
  static_cast<Element*>(html->childNodes()->item(1))->setId(AtomicString("k"));
  EXPECT_EQ(html->children()->namedItem(AtomicString("k")), html->firstChild());
}

TEST(Dom, EventDispatchOrder) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> body = make(*doc, "body"), div = make(*doc, "div");
  ExceptionState es;
  doc->appendChild(body, es);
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
  EXPECT_EQ(log.size(), 4u);
  EXPECT_TRUE(click->target() == div.get());
  EXPECT_TRUE(click->currentTarget() == nullptr);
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
  t->insertData(0, "XY", es);
  EXPECT_EQ(r->startOffset(), 4u);
  RefPtr<Text> second = t->splitText(5, es);
  EXPECT_EQ(r->endContainer(), second.get());
  EXPECT_EQ(r->endOffset(), 2u);
  // normalize() moves boundary points into the merged node (DOM §4.4).
  html->normalize();
  EXPECT_EQ(r->endContainer(), t.get());
  EXPECT_EQ(r->endOffset(), 7u);
}

// A node moved within its parent is removed before the range insert steps, as in Chrome (probe: [6,6]).
TEST(Dom, RangesFollowMoveWithinParent) {
  RefPtr<Document> doc = Document::createHTML();
  ExceptionState es;
  RefPtr<Element> p = make(*doc, "div");
  std::vector<RefPtr<Element>> c;
  for (int i = 0; i < 6; ++i) p->appendChild(c.emplace_back(make(*doc, "i")), es);
  RefPtr<Range> r = doc->createRange();
  r->setStart(*p, 5, es);
  r->setEnd(*p, 5, es);
  p->insertBefore(c[5], c[2].get(), es);
  EXPECT_EQ(r->startOffset(), 6u);
  EXPECT_EQ(r->endOffset(), 6u);
  p->appendChild(c[0], es);  // c1 c5 c2 c3 c4 c0: removing c0 shifts the point down to sit before c0
  EXPECT_EQ(r->startOffset(), 5u);
  p->insertBefore(c[4], c[5].get(), es);  // c1 c4 c5 c2 c3 c0: the point (p,5) sits before c0
  EXPECT_EQ(r->endOffset(), 5u);
}

// Ranges whose boundary nodes were adopted into another document keep following mutations there (probe: [0,0]).
TEST(Dom, RangesFollowAdoptedParentlessSubtree) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Document> other = Document::createHTML();
  ExceptionState es;
  RefPtr<Element> container = make(*doc, "div");
  RefPtr<Element> child = make(*doc, "span");
  RefPtr<Text> text = doc->createTextNode("abcdef");
  container->appendChild(child, es);
  container->appendChild(text, es);
  RefPtr<Range> r = doc->createRange();
  r->selectNode(*child, es);
  RefPtr<Range> t = doc->createRange();
  t->setStart(*text, 4, es);
  t->setEnd(*text, 6, es);
  other->appendChild(container, es);
  container->removeChild(*child, es);
  EXPECT_EQ(r->startOffset(), 0u);
  EXPECT_EQ(r->endOffset(), 0u);
  text->deleteData(0, 3, es);  // replace data
  EXPECT_EQ(t->startOffset(), 1u);
  EXPECT_EQ(t->endOffset(), 3u);
  RefPtr<Text> tail = text->splitText(2, es);
  EXPECT_EQ(t->endContainer(), tail.get());
  EXPECT_EQ(t->endOffset(), 1u);
}

TEST(Dom, DeepTreesDoNotRecurse) {
  // 200k nested elements: destruction and cloning iterate (ARCHITECTURE.md §2.4).
  RefPtr<Document> doc = Document::createHTML();
  size_t baseline = doc->nodeCount();
  RefPtr<Element> root = make(*doc, "div");
  Element* cur = root.get();
  for (int i = 0; i < 200000; ++i) {
    RefPtr<Element> e = make(*doc, "b");
    cur->appendChildInternal(e);
    cur = e.get();
  }
  RefPtr<Node> copy = root->cloneNode(true);
  ASSERT_TRUE(copy);
  EXPECT_TRUE(NodeTraversal::lastWithin(*copy) != nullptr);
  copy = nullptr;
  root = nullptr;
  EXPECT_EQ(doc->nodeCount(), baseline);
}

TEST(Dom, ExecutionContextDestroyedWhenHostCleared) {
  TestHost host;
  Document::Init init;
  init.host = &host;
  RefPtr<Document> doc = Document::create(init);
  struct Observer : ContextDestroyedObserver {
    int calls = 0;
    void contextDestroyed(ExecutionContext&) override { ++calls; }
  } observer;
  doc->addContextDestroyedObserver(&observer);
  EXPECT_FALSE(doc->isContextDestroyed());
  doc->setHost(nullptr);
  EXPECT_TRUE(doc->isContextDestroyed());
  EXPECT_EQ(observer.calls, 1);
}

// --- dom/nodes ports ---------------------------------------------------------------------

TEST(WptNodes, NodeAppendChild) {
  RefPtr<Document> doc = htmlDoc();
  EXPECT_DOM_THROW(HierarchyRequestError, doc->createTextNode("Foo")->appendChild(doc->createTextNode("fail"), es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->createComment("Foo")->appendChild(doc->createTextNode("fail"), es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->doctype()->appendChild(doc->createTextNode("fail"), es_));
  RefPtr<Document> frameDoc = htmlDoc();
  EXPECT_DOM_THROW(HierarchyRequestError, doc->body()->appendChild(frameDoc, es_));
  RefPtr<Element> s = make(*frameDoc, "a");
  EXPECT_TRUE(s->ownerDocument() == frameDoc.get());
  doc->body()->appendChild(s, ignored);
  EXPECT_TRUE(s->ownerDocument() == doc.get());  // "Adopting an orphan"
  RefPtr<Element> b = make(*frameDoc, "b");
  frameDoc->body()->appendChild(b, ignored);
  doc->body()->appendChild(b, ignored);
  EXPECT_TRUE(b->ownerDocument() == doc.get());  // "Adopting a non-orphan"
  EXPECT_TRUE(frameDoc->body()->firstChild() == nullptr);
}

TEST(WptNodes, NodeInsertBefore) {
  RefPtr<Document> doc = htmlDoc(), x = xmlDoc();
  // Leaf nodes.
  for (RefPtr<Node> leaf : {RefPtr<Node>(doc->doctype()), RefPtr<Node>(doc->createTextNode("Foo")), RefPtr<Node>(doc->createComment("Foo")),
                            RefPtr<Node>(x->createProcessingInstruction("foo", "bar", ignored))}) {
    EXPECT_DOM_THROW(HierarchyRequestError, leaf->insertBefore(doc->createTextNode("fail"), nullptr, es_));
    EXPECT_DOM_THROW(HierarchyRequestError, leaf->insertBefore(leaf, nullptr, es_));
    EXPECT_DOM_THROW(HierarchyRequestError, leaf->insertBefore(leaf, doc->createTextNode("child").get(), es_));
  }
  // Steps 2-3: inclusive ancestor; reference child of another parent.
  RefPtr<Element> log = make(*doc, "div");
  doc->body()->appendChild(log, ignored);
  EXPECT_DOM_THROW(HierarchyRequestError, doc->body()->insertBefore(doc->body(), log.get(), es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->body()->insertBefore(doc->documentElement(), log.get(), es_));
  RefPtr<Element> a = make(*doc, "div"), b = make(*doc, "div"), c = make(*doc, "div");
  EXPECT_DOM_THROW(NotFoundError, a->insertBefore(b, c.get(), es_));
  // pre-insertion-validation-notfound.js: NotFound is checked before node-type rules.
  EXPECT_DOM_THROW(NotFoundError, a->insertBefore(doctype(*doc), c.get(), es_));
  EXPECT_DOM_THROW(NotFoundError, doc->insertBefore(doc->createTextNode("t"), c.get(), es_));
  // Step 4.1-4.2: documents and text into documents; fragments.
  RefPtr<Document> doc2 = htmlDoc("title2");
  EXPECT_DOM_THROW(HierarchyRequestError, doc->insertBefore(doc2, doc->documentElement(), es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->insertBefore(doc->createTextNode("text"), doc->documentElement(), es_));
  {
    RefPtr<Document> d = htmlDoc();
    d->removeChild(*d->documentElement(), ignored);
    RefPtr<DocumentFragment> df = d->createDocumentFragment();
    df->appendChild(make(*d, "a"), ignored);
    df->appendChild(make(*d, "b"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, d->firstChild(), es_));
    df = d->createDocumentFragment();
    df->appendChild(d->createTextNode("text"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, d->firstChild(), es_));
    df = d->createDocumentFragment();
    df->appendChild(d->createComment("comment"), ignored);
    df->appendChild(d->createTextNode("text"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, d->firstChild(), es_));
  }
  {
    RefPtr<Document> d = htmlDoc();
    RefPtr<Node> comment = d->appendChild(d->createComment("foo"), ignored);
    EXPECT_TRUE(kids(*d) == nodes({d->doctype(), d->documentElement(), comment.get()}));
    RefPtr<DocumentFragment> df = d->createDocumentFragment();
    df->appendChild(make(*d, "a"), ignored);
    RefPtr<Element> el = make(*d, "a");
    for (Node* ref : {static_cast<Node*>(d->doctype()), static_cast<Node*>(d->documentElement()), comment.get(), static_cast<Node*>(nullptr)}) {
      EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, ref, es_));
      EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(el, ref, es_));
    }
  }
  {
    RefPtr<Document> d = htmlDoc();
    RefPtr<Node> comment = d->insertBefore(d->createComment("foo"), d->firstChild(), ignored);
    d->removeChild(*d->documentElement(), ignored);
    EXPECT_TRUE(kids(*d) == nodes({comment.get(), d->doctype()}));
    RefPtr<DocumentFragment> df = d->createDocumentFragment();
    df->appendChild(make(*d, "a"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, d->doctype(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(df, comment.get(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(make(*d, "a"), d->doctype(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(make(*d, "a"), comment.get(), es_));
  }
  {
    // Step 4.4: doctypes.
    RefPtr<Document> d = htmlDoc();
    RefPtr<Node> comment = d->insertBefore(d->createComment("foo"), d->firstChild(), ignored);
    RefPtr<DocumentType> dt = doctype(*doc);
    for (Node* ref : {comment.get(), static_cast<Node*>(d->doctype()), static_cast<Node*>(d->documentElement()), static_cast<Node*>(nullptr)})
      EXPECT_DOM_THROW(HierarchyRequestError, d->insertBefore(dt, ref, es_));
    RefPtr<Document> e = htmlDoc();
    RefPtr<Node> c2 = e->appendChild(e->createComment("foo"), ignored);
    e->removeChild(*e->doctype(), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, e->insertBefore(dt, c2.get(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, e->insertBefore(dt, nullptr, es_));
  }
  // Step 5: documents or doctypes into fragments and elements.
  for (RefPtr<ContainerNode> parent : {RefPtr<ContainerNode>(doc->createDocumentFragment()), RefPtr<ContainerNode>(make(*doc, "div"))}) {
    RefPtr<Node> child = parent->appendChild(make(*doc, "a"), ignored);
    for (Node* ref : {child.get(), static_cast<Node*>(nullptr)}) {
      EXPECT_DOM_THROW(HierarchyRequestError, parent->insertBefore(htmlDoc(), ref, es_));
      EXPECT_DOM_THROW(HierarchyRequestError, parent->insertBefore(doctype(*doc), ref, es_));
    }
  }
  // Step 7: inserting a node before itself does not move it.
  a->appendChild(b, ignored);
  a->appendChild(c, ignored);
  EXPECT_TRUE(a->insertBefore(b, b.get(), ignored) == b);
  EXPECT_TRUE(kids(*a) == nodes({b.get(), c.get()}));
  EXPECT_TRUE(a->insertBefore(c, c.get(), ignored) == c);
  EXPECT_TRUE(kids(*a) == nodes({b.get(), c.get()}));
}

TEST(WptNodes, NodeRemoveChild) {
  RefPtr<Document> doc = htmlDoc();
  // removeChild with a node that is not a child: NotFoundError, also for a
  // node from another document and for leaf parents.
  RefPtr<Document> other = htmlDoc();
  for (RefPtr<Node> node : {RefPtr<Node>(make(*doc, "div")), RefPtr<Node>(doc->createTextNode("t")), RefPtr<Node>(make(*other, "div"))}) {
    EXPECT_DOM_THROW(NotFoundError, doc->body()->removeChild(*node, es_));
    EXPECT_DOM_THROW(NotFoundError, doc->createTextNode("leaf")->removeChild(*node, es_));
  }
  RefPtr<Element> s = make(*doc, "a");
  doc->body()->appendChild(s, ignored);
  EXPECT_TRUE(doc->body()->removeChild(*s, ignored) == s);
  EXPECT_TRUE(s->parentNode() == nullptr);
  EXPECT_TRUE(s->ownerDocument() == doc.get());
  EXPECT_DOM_THROW(NotFoundError, doc->body()->removeChild(*s, es_));
}

TEST(WptNodes, NodeReplaceChild) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> a = make(*doc, "div"), b = make(*doc, "div"), c = make(*doc, "div"), d = make(*doc, "div");
  EXPECT_DOM_THROW(NotFoundError, a->replaceChild(b, *c, es_));
  d->appendChild(b, ignored);
  EXPECT_DOM_THROW(NotFoundError, a->replaceChild(b, *c, es_));
  EXPECT_DOM_THROW(NotFoundError, a->replaceChild(b, *a, es_));
  for (RefPtr<Node> leaf : {RefPtr<Node>(doc->doctype()), RefPtr<Node>(doc->createTextNode("t")), RefPtr<Node>(doc->createComment("c"))})
    EXPECT_DOM_THROW(HierarchyRequestError, leaf->replaceChild(a, *b, es_));
  RefPtr<Element> x = make(*doc, "div"), y = make(*doc, "div");
  EXPECT_DOM_THROW(HierarchyRequestError, x->replaceChild(x, *x, es_));
  x->appendChild(y, ignored);
  EXPECT_DOM_THROW(HierarchyRequestError, x->replaceChild(x, *y, es_));
  RefPtr<Element> z = make(*doc, "div");
  z->appendChild(x, ignored);
  EXPECT_DOM_THROW(HierarchyRequestError, x->replaceChild(z, *y, es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->replaceChild(htmlDoc("title2"), *doc->documentElement(), es_));
  EXPECT_DOM_THROW(HierarchyRequestError, doc->replaceChild(doc->createTextNode("text"), *doc->documentElement(), es_));
  {
    RefPtr<DocumentFragment> df = doc->createDocumentFragment();
    df->appendChild(make(*doc, "a"), ignored);
    df->appendChild(make(*doc, "b"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, doc->replaceChild(df, *doc->documentElement(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, doc->replaceChild(df, *doc->doctype(), es_));
  }
  {
    RefPtr<Document> dd = htmlDoc();
    RefPtr<Node> comment = dd->appendChild(dd->createComment("foo"), ignored);
    RefPtr<DocumentFragment> df = dd->createDocumentFragment();
    df->appendChild(make(*dd, "a"), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, dd->replaceChild(df, *comment, es_));
    EXPECT_DOM_THROW(HierarchyRequestError, dd->replaceChild(df, *dd->doctype(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, dd->replaceChild(make(*dd, "a"), *comment, es_));
    EXPECT_DOM_THROW(HierarchyRequestError, dd->replaceChild(make(*dd, "a"), *dd->doctype(), es_));
    // Replacing the document element with one element is fine.
    EXPECT_NO_DOM_THROW(dd->replaceChild(make(*dd, "a"), *dd->documentElement(), es_));
    // A doctype may replace the doctype, not a node after the element.
    EXPECT_NO_DOM_THROW(dd->replaceChild(doctype(*dd), *dd->doctype(), es_));
    EXPECT_DOM_THROW(HierarchyRequestError, dd->replaceChild(doctype(*dd), *comment, es_));
  }
  // Replacing a node with itself and with a following sibling.
  RefPtr<Element> p = make(*doc, "div"), p1 = make(*doc, "a"), p2 = make(*doc, "b");
  p->appendChild(p1, ignored);
  p->appendChild(p2, ignored);
  EXPECT_TRUE(p->replaceChild(p1, *p1, ignored) == p1);
  EXPECT_TRUE(kids(*p) == nodes({p1.get(), p2.get()}));
  EXPECT_TRUE(p->replaceChild(p2, *p1, ignored) == p1);
  EXPECT_TRUE(kids(*p) == nodes({p2.get()}));
  EXPECT_TRUE(p1->parentNode() == nullptr);
  // A fragment's children replace the child in order.
  RefPtr<DocumentFragment> df = doc->createDocumentFragment();
  RefPtr<Node> f1 = df->appendChild(make(*doc, "i"), ignored), f2 = df->appendChild(doc->createTextNode("t"), ignored);
  p->replaceChild(df, *p2, ignored);
  EXPECT_TRUE(kids(*p) == nodes({f1.get(), f2.get()}));
  EXPECT_FALSE(df->hasChildNodes());
}

TEST(WptNodes, NodeIsEqualNode) {
  RefPtr<Document> doc = htmlDoc();
  auto dt = [&](const char* n, const char* p, const char* s) { return doc->implementation().createDocumentType(n, p, s, ignored); };
  EXPECT_TRUE(dt("qualifiedName", "publicId", "systemId")->isEqualNode(dt("qualifiedName", "publicId", "systemId").get()));
  EXPECT_FALSE(dt("qualifiedName", "publicId", "systemId")->isEqualNode(dt("qualifiedName2", "publicId", "systemId").get()));
  EXPECT_FALSE(dt("qualifiedName", "publicId", "systemId")->isEqualNode(dt("qualifiedName", "publicId2", "systemId").get()));
  EXPECT_FALSE(dt("qualifiedName", "publicId", "systemId")->isEqualNode(dt("qualifiedName", "publicId", "systemId2").get()));
  auto ns = [&](const char* uri, const char* q) { return doc->createElementNS(AtomicString(uri), AtomicString(q), ignored); };
  RefPtr<Element> e1 = ns("namespace", "prefix:localName");
  EXPECT_TRUE(e1->isEqualNode(ns("namespace", "prefix:localName").get()));
  EXPECT_FALSE(e1->isEqualNode(ns("namespace2", "prefix:localName").get()));
  EXPECT_FALSE(e1->isEqualNode(ns("namespace", "prefix2:localName").get()));
  EXPECT_FALSE(e1->isEqualNode(ns("namespace", "prefix:localName2").get()));
  RefPtr<Element> a1 = make(*doc, "div"), a2 = make(*doc, "div");
  a1->setAttribute(AtomicString("a"), AtomicString("1"), ignored);
  a1->setAttribute(AtomicString("b"), AtomicString("2"), ignored);
  a2->setAttribute(AtomicString("b"), AtomicString("2"), ignored);
  a2->setAttribute(AtomicString("a"), AtomicString("1"), ignored);
  EXPECT_TRUE(a1->isEqualNode(a2.get()));  // attribute order does not matter
  a2->setAttribute(AtomicString("a"), AtomicString("2"), ignored);
  EXPECT_FALSE(a1->isEqualNode(a2.get()));
  RefPtr<Document> x = xmlDoc();
  EXPECT_TRUE(x->createProcessingInstruction("target", "data", ignored)->isEqualNode(x->createProcessingInstruction("target", "data", ignored).get()));
  EXPECT_FALSE(x->createProcessingInstruction("target", "data", ignored)->isEqualNode(x->createProcessingInstruction("target2", "data", ignored).get()));
  EXPECT_FALSE(x->createProcessingInstruction("target", "data", ignored)->isEqualNode(x->createProcessingInstruction("target", "data2", ignored).get()));
  EXPECT_TRUE(doc->createTextNode("data")->isEqualNode(doc->createTextNode("data").get()));
  EXPECT_FALSE(doc->createTextNode("data")->isEqualNode(doc->createTextNode("data2").get()));
  EXPECT_FALSE(doc->createTextNode("data")->isEqualNode(doc->createComment("data").get()));
  EXPECT_TRUE(doc->createComment("data")->isEqualNode(doc->createComment("data").get()));
  EXPECT_TRUE(doc->createDocumentFragment()->isEqualNode(doc->createDocumentFragment().get()));
  EXPECT_TRUE(htmlDoc()->isEqualNode(htmlDoc().get()));
  // Descendants must be equal too.
  RefPtr<Element> d1 = make(*doc, "div"), d2 = make(*doc, "div");
  d1->appendChild(make(*doc, "span"), ignored);
  EXPECT_FALSE(d1->isEqualNode(d2.get()));
  d2->appendChild(make(*doc, "span"), ignored);
  EXPECT_TRUE(d1->isEqualNode(d2.get()));
}

TEST(WptNodes, NodeNormalize) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<DocumentFragment> df = doc->createDocumentFragment();
  RefPtr<Text> t1 = doc->createTextNode("1"), t2 = doc->createTextNode("2"), t3 = doc->createTextNode("3"), t4 = doc->createTextNode("4");
  df->appendChild(t1, ignored);
  df->appendChild(t2, ignored);
  EXPECT_EQ(df->textContent(), String("12"));
  RefPtr<Element> el = make(*doc, "x");
  df->appendChild(el, ignored);
  el->appendChild(t3, ignored);
  el->appendChild(t4, ignored);
  doc->normalize();
  EXPECT_EQ(el->childCount(), 2u);
  EXPECT_EQ(df->childCount(), 3u);
  df->normalize();
  EXPECT_EQ(df->childCount(), 2u);
  EXPECT_TRUE(df->firstChild() == t1.get());
  EXPECT_EQ(t1->data(), String("12"));
  EXPECT_EQ(t2->data(), String("2"));
  EXPECT_TRUE(el->firstChild() == t3.get());
  EXPECT_EQ(t3->data(), String("34"));
  EXPECT_EQ(t4->data(), String("4"));
  RefPtr<Element> div = make(*doc, "div");
  RefPtr<Node> e1 = div->appendChild(doc->createTextNode(""), ignored), e2 = div->appendChild(doc->createTextNode("a"), ignored);
  div->appendChild(doc->createTextNode(""), ignored);
  div->normalize();
  EXPECT_TRUE(kids(*div) == nodes({e2.get()}));
  RefPtr<Element> div2 = make(*doc, "div");
  div2->appendChild(doc->createTextNode(""), ignored);
  div2->appendChild(doc->createTextNode(""), ignored);
  div2->normalize();
  EXPECT_FALSE(div2->hasChildNodes());
  // Only exclusive Text nodes are touched (CDATA, PI, comment stay).
  RefPtr<Document> x = xmlDoc();
  RefPtr<Element> root = x->createElementNS(AtomicString::null(), AtomicString("div"), ignored);
  std::vector<RefPtr<Node>> expected = {x->createTextNode("a"), x->createProcessingInstruction("pi", "", ignored), x->createTextNode("b"),
                                        x->createCDATASection("", ignored), x->createTextNode("c"), x->createComment(""),
                                        x->createTextNode("d"), x->createElementNS(AtomicString::null(), AtomicString("el"), ignored), x->createTextNode("e")};
  for (auto& n : expected) root->appendChild(n, ignored);
  root->normalize();
  std::vector<Node*> exp;
  for (auto& n : expected) exp.push_back(n.get());
  EXPECT_TRUE(kids(*root) == exp);
}

TEST(WptNodes, NodeTextContent) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> el = make(*doc, "div");
  EXPECT_EQ(el->textContent(), String(""));
  el->appendChild(doc->createComment(" abc "), ignored);
  EXPECT_EQ(el->textContent(), String(""));
  el->appendChild(doc->createTextNode("\tDEF\t"), ignored);
  EXPECT_EQ(el->textContent(), String("\tDEF\t"));
  RefPtr<Element> child = make(*doc, "div");
  child->appendChild(doc->createTextNode(" ghi "), ignored);
  el->appendChild(child, ignored);
  RefPtr<Document> x = xmlDoc();
  EXPECT_EQ(el->textContent(), String("\tDEF\t ghi "));
  EXPECT_TRUE(doc->textContent().isNull());
  EXPECT_TRUE(doc->doctype()->textContent().isNull());
  EXPECT_EQ(doc->createTextNode("abc")->textContent(), String("abc"));
  EXPECT_EQ(x->createProcessingInstruction("x", "abc", ignored)->textContent(), String("abc"));
  // Setting: children replaced by one Text node, or none for "" / null.
  for (const char* v : {static_cast<const char*>(""), static_cast<const char*>(nullptr)}) {
    RefPtr<Element> e = make(*doc, "div");
    e->appendChild(make(*doc, "span"), ignored);
    e->setTextContent(v ? String(v) : String(), ignored);
    EXPECT_FALSE(e->hasChildNodes());
  }
  RefPtr<Element> e = make(*doc, "div");
  RefPtr<Node> old = e->appendChild(make(*doc, "span"), ignored);
  e->setTextContent("abc", ignored);
  ASSERT_EQ(e->childCount(), 1u);
  EXPECT_TRUE(e->firstChild()->isTextNode());
  EXPECT_EQ(e->firstChild()->textContent(), String("abc"));
  EXPECT_TRUE(old->parentNode() == nullptr);
  RefPtr<DocumentType> dt = doc->doctype();
  dt->setTextContent("x", ignored);
  EXPECT_FALSE(dt->hasChildNodes());
  doc->setTextContent("x", ignored);
  EXPECT_TRUE(doc->documentElement() != nullptr);  // setting on a document does nothing
  RefPtr<Attr> attr = doc->createAttribute(AtomicString("a"), ignored);
  attr->setTextContent("v", ignored);
  EXPECT_EQ(attr->value(), AtomicString("v"));
}

TEST(WptNodes, NodeLookupNamespaceURI) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<DocumentFragment> frag = doc->createDocumentFragment();
  EXPECT_TRUE(frag->lookupNamespaceURI(AtomicString::null()).isNull());
  EXPECT_TRUE(frag->lookupNamespaceURI(AtomicString("xml")).isNull());
  EXPECT_TRUE(frag->isDefaultNamespace(AtomicString::null()));
  EXPECT_TRUE(doc->doctype()->lookupNamespaceURI(AtomicString("xml")).isNull());
  RefPtr<Element> fooElem = doc->createElementNS(AtomicString("fooNamespace"), AtomicString("prefix:elem"), ignored);
  fooElem->setAttribute(AtomicString("bar"), AtomicString("value"), ignored);
  EXPECT_TRUE(fooElem->lookupNamespaceURI(AtomicString::null()).isNull());
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString("prefix")), AtomicString("fooNamespace"));
  EXPECT_TRUE(fooElem->lookupNamespaceURI(AtomicString("xmlnsPrefix")).isNull());
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString("xml")), ns_names::kXML);
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString("xmlns")), ns_names::kXMLNS);
  EXPECT_TRUE(fooElem->isDefaultNamespace(AtomicString::null()));
  EXPECT_FALSE(fooElem->isDefaultNamespace(AtomicString("fooNamespace")));
  fooElem->setAttributeNS(ns_names::kXMLNS, AtomicString("xmlns:bar"), AtomicString("barURI"), ignored);
  fooElem->setAttributeNS(ns_names::kXMLNS, AtomicString("xmlns"), AtomicString("bazURI"), ignored);
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString::null()), AtomicString("bazURI"));
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString("")), AtomicString("bazURI"));
  EXPECT_EQ(fooElem->lookupNamespaceURI(AtomicString("bar")), AtomicString("barURI"));
  EXPECT_TRUE(fooElem->isDefaultNamespace(AtomicString("bazURI")));
  EXPECT_EQ(fooElem->lookupPrefix(AtomicString("barURI")), String("bar"));
  EXPECT_EQ(fooElem->lookupPrefix(AtomicString("fooNamespace")), String("prefix"));
  RefPtr<Element> child = doc->createElementNS(AtomicString("childNamespace"), AtomicString("childElem"), ignored);
  fooElem->appendChild(child, ignored);
  RefPtr<Text> text = doc->createTextNode("t");
  child->appendChild(text, ignored);
  EXPECT_EQ(child->lookupNamespaceURI(AtomicString("prefix")), AtomicString("fooNamespace"));
  EXPECT_EQ(child->lookupNamespaceURI(AtomicString::null()), AtomicString("childNamespace"));
  EXPECT_EQ(text->lookupNamespaceURI(AtomicString("bar")), AtomicString("barURI"));
  child->setAttributeNS(ns_names::kXMLNS, AtomicString("xmlns"), AtomicString(""), ignored);
  EXPECT_EQ(child->lookupNamespaceURI(AtomicString::null()), AtomicString("childNamespace"));
  RefPtr<Element> plain = doc->createElementNS(AtomicString::null(), AtomicString("plain"), ignored);
  child->appendChild(plain, ignored);
  EXPECT_EQ(plain->lookupNamespaceURI(AtomicString::null()), AtomicString("childNamespace"));  // the parent's namespace wins over its xmlns=""
  EXPECT_EQ(doc->lookupNamespaceURI(AtomicString::null()), ns_names::kHTML);  // through the document element
  RefPtr<Attr> attr = fooElem->getAttributeNode(AtomicString("bar"));
  EXPECT_EQ(attr->lookupNamespaceURI(AtomicString("prefix")), AtomicString("fooNamespace"));
}

TEST(WptNodes, NodeIsConnected) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> n0 = make(*doc, "div"), n1 = make(*doc, "div"), n2 = make(*doc, "div");
  auto check = [&](std::initializer_list<Element*> connected, std::initializer_list<Element*> disconnected) {
    for (Element* e : connected) EXPECT_TRUE(e->isConnected());
    for (Element* e : disconnected) EXPECT_FALSE(e->isConnected());
  };
  check({}, {n0.get(), n1.get(), n2.get()});
  doc->body()->appendChild(n0, ignored);
  check({n0.get()}, {n1.get(), n2.get()});
  n1->appendChild(n2, ignored);
  check({n0.get()}, {n1.get(), n2.get()});
  n0->appendChild(n1, ignored);
  check({n0.get(), n1.get(), n2.get()}, {});
  n2->remove();
  check({n0.get(), n1.get()}, {n2.get()});
  n0->remove();
  check({}, {n0.get(), n1.get(), n2.get()});
  // Nodes in a shadow tree are connected iff the host is.
  RefPtr<Element> host = make(*doc, "div");
  RefPtr<ShadowRoot> root = host->attachShadow(ShadowRootInit{}, ignored);
  RefPtr<Element> inner = make(*doc, "span");
  root->appendChild(inner, ignored);
  check({}, {host.get(), inner.get()});
  doc->body()->appendChild(host, ignored);
  check({host.get(), inner.get()}, {});
  EXPECT_TRUE(root->isConnected());
  host->remove();
  check({}, {host.get(), inner.get()});
}

TEST(WptNodes, NodeCloneNode) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> el = make(*doc, "div");
  el->setAttribute(AtomicString("id"), AtomicString("foo"), ignored);
  el->setAttribute(AtomicString("class"), AtomicString("bar"), ignored);
  el->appendChild(make(*doc, "span"), ignored);
  RefPtr<Node> shallow = el->cloneNode(false);
  EXPECT_FALSE(shallow->hasChildNodes());
  EXPECT_EQ(static_cast<Element&>(*shallow).getAttribute(AtomicString("id")), AtomicString("foo"));
  EXPECT_TRUE(shallow->ownerDocument() == doc.get());
  RefPtr<Node> deep = el->cloneNode(true);
  ASSERT_EQ(deep->childCount(), 1u);
  EXPECT_FALSE(deep->firstChild() == el->firstChild());
  EXPECT_TRUE(deep->isEqualNode(el.get()));
  // Attr nodes are not shared with the clone.
  EXPECT_FALSE(static_cast<Element&>(*deep).getAttributeNode(AtomicString("id")) == el->getAttributeNode(AtomicString("id")));
  RefPtr<Document> x = xmlDoc();
  RefPtr<Node> pi = x->createProcessingInstruction("target", "data", ignored)->cloneNode(false);
  EXPECT_EQ(pi->nodeName(), String("target"));
  EXPECT_EQ(pi->nodeValue(), String("data"));
  RefPtr<Node> dt = doc->implementation().createDocumentType("html", "p", "s", ignored)->cloneNode(false);
  EXPECT_EQ(static_cast<DocumentType&>(*dt).publicId(), String("p"));
  RefPtr<Attr> attr = doc->createAttributeNS(AtomicString("http://x"), AtomicString("p:a"), ignored);
  attr->setValue(AtomicString("v"));
  RefPtr<Node> attrCopy = attr->cloneNode(false);
  EXPECT_TRUE(attrCopy->isEqualNode(attr.get()));
  EXPECT_EQ(static_cast<Attr&>(*attrCopy).prefix(), AtomicString("p"));
  RefPtr<Node> docCopy = doc->cloneNode(true);
  EXPECT_TRUE(docCopy->isEqualNode(doc.get()));
  EXPECT_TRUE(static_cast<Document&>(*docCopy).documentElement()->ownerDocument() == docCopy.get());
  EXPECT_EQ(static_cast<Document&>(*docCopy).contentType(), doc->contentType());
}

TEST(WptNodes, NameValidation) {
  // name-validation.html (2025 rules) as Chrome 155 and 156 ship them.
  RefPtr<Document> doc = htmlDoc();
  for (const char* ok : {"div", "a=b", "\xc3\xa4", ":a", "_a", "a:b", "a#x", "a@b", "\xc2\xb7" "a"})
    EXPECT_NO_DOM_THROW(doc->createElement(AtomicString::fromUtf8(ok), es_));
  for (const char* bad : {"1a", "a b", "a/b", "a>b", "-a", ".a", "#x", ""})
    EXPECT_DOM_THROW(InvalidCharacterError, doc->createElement(AtomicString(bad), es_));
  EXPECT_DOM_THROW(InvalidCharacterError, doc->createElement(AtomicString(StringView(u"a\0", 2)), es_));
  RefPtr<Element> e = make(*doc, "div");
  for (const char* ok : {"1a", "-a", ".a", "#x", ":a", "a:b:c"}) EXPECT_NO_DOM_THROW(e->setAttribute(AtomicString(ok), AtomicString("v"), es_));
  for (const char* bad : {"a b", "a/b", "a>b", "a=b", ""}) {
    EXPECT_DOM_THROW(InvalidCharacterError, e->setAttribute(AtomicString(bad), AtomicString("v"), es_));
    EXPECT_DOM_THROW(InvalidCharacterError, e->toggleAttribute(AtomicString(bad), std::nullopt, es_));
    EXPECT_DOM_THROW(InvalidCharacterError, doc->createAttribute(AtomicString(bad), es_));
  }
  for (const char* ok : {"html", "1a", ""}) EXPECT_NO_DOM_THROW(doc->implementation().createDocumentType(ok, "", "", es_));
  for (const char* bad : {"a b", "a>b"}) EXPECT_DOM_THROW(InvalidCharacterError, doc->implementation().createDocumentType(bad, "", "", es_));
  RefPtr<Document> x = xmlDoc();
  EXPECT_NO_DOM_THROW(x->createProcessingInstruction("xml-stylesheet", "d", es_));
  EXPECT_DOM_THROW(InvalidCharacterError, x->createProcessingInstruction("1a", "d", es_));
  EXPECT_DOM_THROW(InvalidCharacterError, x->createProcessingInstruction("a", "?>", es_));
  EXPECT_DOM_THROW(NotSupportedError, doc->createCDATASection("x", es_));
  EXPECT_DOM_THROW(InvalidCharacterError, x->createCDATASection("]]>", es_));
}

TEST(WptNodes, DocumentCreateElementNS) {
  // Document-createElementNS.js table rows (namespace, qualifiedName, expected).
  RefPtr<Document> doc = htmlDoc();
  struct Row {
    const char* ns;
    const char* qname;
    int expect;  // 0 ok, 1 InvalidCharacterError, 2 NamespaceError
  };
  const Row rows[] = {
      {nullptr, "", 1},        {nullptr, "1foo", 1},        {nullptr, "f1oo", 0},          {nullptr, "foo1", 0},
      {nullptr, ":foo", 1},    {nullptr, "f:oo", 2},        {nullptr, "foo:", 1},          {nullptr, "xml", 0},
      {nullptr, "xmlns", 2},   {nullptr, "xmlfoo", 0},      {nullptr, "xml:foo", 2},       {nullptr, "xmlns:foo", 2},
      {"", "f:oo", 2},         {"", "foo", 0},              {"http://example.com/", "fo o", 1}, {"http://example.com/", "f:oo", 0},
      {"http://example.com/", "a:b:c", 0},                  {"http://example.com/", "xmlns", 2},
      {"http://example.com/", "xmlns:foo", 2},              {"http://example.com/", "xml:foo", 2},
      {"http://www.w3.org/XML/1998/namespace", "xml:foo", 0}, {"http://www.w3.org/2000/xmlns/", "xmlns", 0},
      {"http://www.w3.org/2000/xmlns/", "xmlns:foo", 0},     {"http://www.w3.org/2000/xmlns/", "foo:xmlns", 2},
      {"http://www.w3.org/2000/xmlns/", "foo", 2},           {"http://www.w3.org/1999/xhtml", "foo:bar", 0},
  };
  for (const Row& r : rows) {
    ExceptionState es;
    RefPtr<Element> e = doc->createElementNS(r.ns ? AtomicString(r.ns) : AtomicString::null(), AtomicString(r.qname), es);
    if (r.expect == 0) {
      EXPECT_TRUE(e && !es.hadException()) << r.qname;
    } else {
      EXPECT_TRUE(!e && es.code() == (r.expect == 1 ? DOMExceptionCode::InvalidCharacterError : DOMExceptionCode::NamespaceError)) << r.qname;
    }
  }
  RefPtr<Element> e = doc->createElementNS(AtomicString("http://example.com/"), AtomicString("a:b:c"), ignored);
  EXPECT_EQ(e->prefix(), AtomicString("a"));  // behaviors.chrome.json
  EXPECT_EQ(e->localName(), AtomicString("b"));
  RefPtr<Element> h = doc->createElementNS(ns_names::kHTML, AtomicString("p:SPAN"), ignored);
  EXPECT_EQ(h->tagName(), String("P:SPAN"));
  EXPECT_EQ(h->localName(), AtomicString("SPAN"));
}

TEST(WptNodes, ElementClassList) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> e = make(*doc, "div");
  DOMTokenList* list = e->classList();
  EXPECT_TRUE(list == e->classList());  // [SameObject]
  EXPECT_EQ(list->length(), 0u);
  EXPECT_EQ(list->value(), String(""));
  list->remove({"a"}, ignored);
  EXPECT_FALSE(e->hasAttribute(AtomicString("class")));  // update steps create no attribute
  list->toggle("a", false, ignored);
  EXPECT_FALSE(e->hasAttribute(AtomicString("class")));
  e->setAttribute(AtomicString("class"), AtomicString(" a  a b "), ignored);
  EXPECT_EQ(list->length(), 2u);
  EXPECT_EQ(list->item(0), String("a"));
  EXPECT_TRUE(list->item(5).isNull());
  list->remove({"c"}, ignored);
  EXPECT_EQ(e->getAttribute(AtomicString("class")), AtomicString("a b"));  // serialized by remove()
  EXPECT_TRUE(list->replace("a", "b", ignored));
  EXPECT_EQ(e->getAttribute(AtomicString("class")), AtomicString("b"));
  EXPECT_FALSE(list->replace("x", "y", ignored));
  EXPECT_DOM_THROW(SyntaxError, list->add({""}, es_));
  EXPECT_DOM_THROW(InvalidCharacterError, list->add({"a b"}, es_));
  EXPECT_DOM_THROW(SyntaxError, list->replace("", "a b", es_));
  EXPECT_DOM_THROW(InvalidCharacterError, list->replace("a b", "c", es_));
  EXPECT_DOM_THROW(SyntaxError, list->toggle("", std::nullopt, es_));
  EXPECT_TRUE(list->toggle("c", std::nullopt, ignored));
  EXPECT_TRUE(list->toggle("c", true, ignored));
  EXPECT_FALSE(list->toggle("c", std::nullopt, ignored));
  list->add({"x", "y", "x"}, ignored);
  EXPECT_EQ(list->value(), String("b x y"));
  list->setValue("q");
  EXPECT_EQ(e->className(), String("q"));
  ExceptionState es;
  list->supports("a", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);  // classList has no supported tokens
}

TEST(WptNodes, ParentNodeAppendPrependReplaceChildren) {
  RefPtr<Document> doc = htmlDoc();
  for (int which = 0; which < 2; ++which) {
    auto call = [&](ContainerNode& p, std::vector<NodeOrString> v, ExceptionState& es) {
      if (which == 0)
        p.append(std::move(v), es);
      else
        p.prepend(std::move(v), es);
    };
    RefPtr<Element> parent = make(*doc, "div");
    RefPtr<Element> existing = make(*doc, "p");
    parent->appendChild(existing, ignored);
    call(*parent, {}, ignored);
    EXPECT_EQ(parent->childCount(), 1u);
    RefPtr<Element> x = make(*doc, "x");
    call(*parent, {RefPtr<Node>(x), String("text")}, ignored);
    ASSERT_EQ(parent->childCount(), 3u);
    Node* first = which == 0 ? parent->childNodes()->item(1) : parent->firstChild();
    EXPECT_TRUE(first == x.get());
    EXPECT_EQ(first->nextSibling()->textContent(), String("text"));
    EXPECT_DOM_THROW(HierarchyRequestError, call(*parent, {RefPtr<Node>(parent)}, es_));
    // A document parent: two elements is a HierarchyRequestError.
    RefPtr<Document> d = htmlDoc();
    d->removeChild(*d->documentElement(), ignored);
    EXPECT_DOM_THROW(HierarchyRequestError, call(*d, {RefPtr<Node>(make(*d, "a")), RefPtr<Node>(make(*d, "b"))}, es_));
    EXPECT_DOM_THROW(HierarchyRequestError, call(*d, {String("text")}, es_));
  }
  RefPtr<Element> parent = make(*doc, "div");
  RefPtr<Element> child = make(*doc, "p");
  parent->appendChild(child, ignored);
  parent->replaceChildren(std::vector<NodeOrString>{}, ignored);
  EXPECT_FALSE(parent->hasChildNodes());
  parent->appendChild(child, ignored);
  RefPtr<Element> x = make(*doc, "x");
  parent->replaceChildren(std::vector<NodeOrString>{RefPtr<Node>(x), String("t")}, ignored);
  EXPECT_EQ(parent->childCount(), 2u);
  EXPECT_TRUE(parent->firstChild() == x.get());
  EXPECT_TRUE(child->parentNode() == nullptr);
  // A failing replaceChildren changes nothing.
  EXPECT_DOM_THROW(HierarchyRequestError, parent->replaceChildren(std::vector<NodeOrString>{RefPtr<Node>(parent)}, es_));
  EXPECT_EQ(parent->childCount(), 2u);
  // One mutation record for the whole replacement.
  struct Cb : MutationCallback {
    std::vector<RefPtr<MutationRecord>> records;
    void call(const std::vector<RefPtr<MutationRecord>>& r, MutationObserver&) override { records.insert(records.end(), r.begin(), r.end()); }
  };
  auto cb = makeRef<Cb>();
  auto mo = makeRef<MutationObserver>(cb);
  MutationObserverInit init;
  init.childList = true;
  mo->observe(*parent, init, ignored);
  parent->replaceChildren(std::vector<NodeOrString>{String("only")}, ignored);
  auto records = mo->takeRecords();
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0]->removedNodes.size(), 2u);
  EXPECT_EQ(records[0]->addedNodes.size(), 1u);
  // Drain the observer's pending delivery before it dies (its pending list
  // holds a raw pointer: reported to dom-observers-traversal).
  doc->eventLoop().performMicrotaskCheckpoint();
}

TEST(WptNodes, ChildNodeBeforeAfterReplaceWith) {
  RefPtr<Document> doc = htmlDoc();
  auto setup = [&](RefPtr<Element>& parent, RefPtr<Element>& child) {
    parent = make(*doc, "div");
    child = make(*doc, "test");
    parent->appendChild(child, ignored);
  };
  RefPtr<Element> parent, child, x = make(*doc, "x");
  // Without a parent nothing happens.
  RefPtr<Element> orphan = make(*doc, "o");
  orphan->before({RefPtr<Node>(x)}, ignored);
  orphan->after({RefPtr<Node>(x)}, ignored);
  orphan->replaceWith({RefPtr<Node>(x)}, ignored);
  EXPECT_TRUE(x->parentNode() == nullptr);
  setup(parent, child);
  child->before({String("text"), RefPtr<Node>(x)}, ignored);
  ASSERT_EQ(parent->childCount(), 3u);
  EXPECT_EQ(parent->firstChild()->textContent(), String("text"));
  EXPECT_TRUE(parent->childNodes()->item(1) == x.get());
  // before() with a context-object sibling in the arguments (viable previous sibling).
  setup(parent, child);
  RefPtr<Element> y = make(*doc, "y");
  parent->insertBefore(x, child.get(), ignored);
  parent->insertBefore(y, child.get(), ignored);
  child->before({RefPtr<Node>(y), RefPtr<Node>(x)}, ignored);
  EXPECT_TRUE(kids(*parent) == nodes({y.get(), x.get(), child.get()}));
  setup(parent, child);
  child->after({RefPtr<Node>(x), String("text")}, ignored);
  EXPECT_TRUE(parent->childNodes()->item(1) == x.get());
  EXPECT_EQ(parent->lastChild()->textContent(), String("text"));
  setup(parent, child);
  parent->appendChild(x, ignored);
  parent->appendChild(y, ignored);
  child->after({RefPtr<Node>(y), RefPtr<Node>(x)}, ignored);
  EXPECT_TRUE(kids(*parent) == nodes({child.get(), y.get(), x.get()}));
  setup(parent, child);
  child->replaceWith({RefPtr<Node>(x), String("t")}, ignored);
  EXPECT_TRUE(child->parentNode() == nullptr);
  EXPECT_TRUE(parent->firstChild() == x.get());
  setup(parent, child);
  child->replaceWith({RefPtr<Node>(child)}, ignored);  // replacing with itself keeps it
  EXPECT_TRUE(kids(*parent) == nodes({child.get()}));
  setup(parent, child);
  parent->appendChild(x, ignored);
  child->replaceWith({RefPtr<Node>(x), RefPtr<Node>(child)}, ignored);
  EXPECT_TRUE(kids(*parent) == nodes({x.get(), child.get()}));
  setup(parent, child);
  EXPECT_DOM_THROW(HierarchyRequestError, child->replaceWith({RefPtr<Node>(parent)}, es_));
  // ChildNode-remove.js
  child->remove();
  EXPECT_TRUE(child->parentNode() == nullptr);
  child->remove();
}

TEST(WptNodes, TextSplitText) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Text> text = doc->createTextNode("camembert");
  EXPECT_DOM_THROW(IndexSizeError, text->splitText(10, es_));
  RefPtr<Text> newText = text->splitText(9, ignored);
  EXPECT_EQ(text->data(), String("camembert"));
  EXPECT_EQ(newText->data(), String(""));
  RefPtr<Text> t2 = doc->createTextNode("camembert");
  RefPtr<Text> n2 = t2->splitText(0, ignored);
  EXPECT_EQ(t2->data(), String(""));
  EXPECT_EQ(n2->data(), String("camembert"));
  RefPtr<Element> parent = make(*doc, "div");
  RefPtr<Text> t3 = doc->createTextNode("camembert");
  parent->appendChild(t3, ignored);
  RefPtr<Text> n3 = t3->splitText(3, ignored);
  EXPECT_EQ(t3->data(), String("cam"));
  EXPECT_EQ(n3->data(), String("embert"));
  EXPECT_TRUE(n3->parentNode() == parent.get());
  EXPECT_TRUE(t3->nextSibling() == n3.get());
  RefPtr<Document> x = xmlDoc();
  RefPtr<CDATASection> cdata = x->createCDATASection("abcd", ignored);
  EXPECT_TRUE(cdata->splitText(2, ignored)->nodeType() == NodeType::CDATASection);  // Chrome keeps the interface
}

TEST(WptNodes, CharacterDataEdits) {
  RefPtr<Document> doc = htmlDoc();
  for (RefPtr<CharacterData> node : {RefPtr<CharacterData>(doc->createTextNode("test")), RefPtr<CharacterData>(doc->createComment("test"))}) {
    EXPECT_DOM_THROW(IndexSizeError, node->deleteData(5, 10, es_));
    EXPECT_DOM_THROW(IndexSizeError, node->replaceData(5, 10, "x", es_));
    EXPECT_DOM_THROW(IndexSizeError, node->substringData(5, 0, es_));
    EXPECT_EQ(node->substringData(0, 10, ignored), String("test"));
    EXPECT_EQ(node->substringData(1, 4294967295u, ignored), String("est"));
    EXPECT_EQ(node->substringData(4, 1, ignored), String(""));
    node->deleteData(4, 10, ignored);
    EXPECT_EQ(node->data(), String("test"));
    node->deleteData(1, 1, ignored);
    EXPECT_EQ(node->data(), String("tst"));
    node->deleteData(1, 4294967295u, ignored);
    EXPECT_EQ(node->data(), String("t"));
    node->setData("test");
    node->replaceData(1, 2, "yy", ignored);
    EXPECT_EQ(node->data(), String("tyyt"));
    node->replaceData(0, 0, "Y", ignored);
    EXPECT_EQ(node->data(), String("Ytyyt"));
    node->replaceData(5, 0, "!", ignored);
    EXPECT_EQ(node->data(), String("Ytyyt!"));
    node->replaceData(1, 100, "", ignored);
    EXPECT_EQ(node->data(), String("Y"));
    node->insertData(1, "ab", ignored);
    EXPECT_EQ(node->data(), String("Yab"));
    EXPECT_DOM_THROW(IndexSizeError, node->insertData(4, "x", es_));
    node->appendData("cd");
    EXPECT_EQ(node->data(), String("Yabcd"));
    node->setData(String());
    EXPECT_EQ(node->data(), String(""));
  }
}

TEST(WptNodes, DocumentAdoptAndImportNode) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Document> other = htmlDoc();
  RefPtr<Element> y = make(*other, "y");
  RefPtr<Element> child = make(*other, "c");
  y->appendChild(child, ignored);
  other->body()->appendChild(y, ignored);
  EXPECT_TRUE(doc->adoptNode(*y, ignored) == y);
  EXPECT_TRUE(y->ownerDocument() == doc.get());
  EXPECT_TRUE(child->ownerDocument() == doc.get());
  EXPECT_TRUE(y->parentNode() == nullptr);
  EXPECT_DOM_THROW(NotSupportedError, doc->adoptNode(*other, es_));
  RefPtr<Element> host = make(*doc, "div");
  RefPtr<ShadowRoot> root = host->attachShadow(ShadowRootInit{}, ignored);
  EXPECT_DOM_THROW(HierarchyRequestError, doc->adoptNode(*root, es_));
  // Adopting moves the shadow tree too.
  RefPtr<Element> inner = make(*doc, "span");
  root->appendChild(inner, ignored);
  other->adoptNode(*host, ignored);
  EXPECT_TRUE(&inner->document() == other.get());
  EXPECT_TRUE(&root->document() == other.get());
  RefPtr<Attr> attr = host->getAttributeNode(AtomicString("x"));
  EXPECT_TRUE(attr == nullptr);
  host->setAttribute(AtomicString("x"), AtomicString("1"), ignored);
  doc->adoptNode(*host, ignored);
  EXPECT_TRUE(host->getAttributeNode(AtomicString("x"))->ownerDocument() == doc.get());
  // importNode clones into this document.
  RefPtr<Element> div = make(*other, "div");
  div->appendChild(make(*other, "b"), ignored);
  RefPtr<Node> shallow = doc->importNode(*div, false, ignored);
  EXPECT_TRUE(shallow->ownerDocument() == doc.get());
  EXPECT_FALSE(shallow->hasChildNodes());
  RefPtr<Node> deep = doc->importNode(*div, true, ignored);
  EXPECT_TRUE(deep->firstChild()->ownerDocument() == doc.get());
  EXPECT_TRUE(div->ownerDocument() == other.get());
  EXPECT_DOM_THROW(NotSupportedError, doc->importNode(*other, true, es_));
  EXPECT_DOM_THROW(NotSupportedError, doc->importNode(*root, true, es_));
}

TEST(WptNodes, DOMImplementationCreateDocument) {
  RefPtr<Document> doc = htmlDoc();
  DOMImplementation& impl = doc->implementation();
  RefPtr<Document> d = impl.createDocument(AtomicString("http://example.com/"), "foo:bar", nullptr, ignored);
  ASSERT_TRUE(d);
  EXPECT_TRUE(d->isXMLDocument());
  EXPECT_EQ(d->documentElement()->prefix(), AtomicString("foo"));
  EXPECT_EQ(d->contentType(), std::string("application/xml"));
  EXPECT_EQ(impl.createDocument(ns_names::kHTML, "", nullptr, ignored)->contentType(), std::string("application/xhtml+xml"));
  EXPECT_EQ(impl.createDocument(ns_names::kSVG, "", nullptr, ignored)->contentType(), std::string("image/svg+xml"));
  EXPECT_TRUE(impl.createDocument(AtomicString::null(), "", nullptr, ignored)->documentElement() == nullptr);
  EXPECT_DOM_THROW(NamespaceError, impl.createDocument(AtomicString::null(), "foo:bar", nullptr, es_));
  EXPECT_DOM_THROW(InvalidCharacterError, impl.createDocument(AtomicString::null(), "1foo", nullptr, es_));
  RefPtr<DocumentType> dt = impl.createDocumentType("foo", "", "", ignored);
  RefPtr<Document> withDoctype = impl.createDocument(AtomicString::null(), "foo", dt.get(), ignored);
  EXPECT_TRUE(withDoctype->doctype() == dt.get());
  EXPECT_TRUE(dt->ownerDocument() == withDoctype.get());
  EXPECT_TRUE(withDoctype->firstChild() == dt.get());
  // An invalid name throws before the doctype is touched.
  RefPtr<DocumentType> dt2 = impl.createDocumentType("foo", "", "", ignored);
  EXPECT_DOM_THROW(InvalidCharacterError, impl.createDocument(AtomicString::null(), "1foo", dt2.get(), es_));
  EXPECT_TRUE(dt2->ownerDocument() == doc.get());
  RefPtr<Document> h = impl.createHTMLDocument("t");
  EXPECT_EQ(h->title(), String("t"));
  EXPECT_EQ(h->URL(), String("about:blank"));
  EXPECT_TRUE(impl.createHTMLDocument(String())->titleElement() == nullptr);
}

TEST(WptNodes, AttributesAndNamedNodeMap) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> el = make(*doc, "div");
  // toggleAttribute.
  EXPECT_TRUE(el->toggleAttribute(AtomicString("Foo"), std::nullopt, ignored));
  EXPECT_TRUE(el->hasAttribute(AtomicString("foo")));
  EXPECT_TRUE(el->toggleAttribute(AtomicString("foo"), true, ignored));
  EXPECT_FALSE(el->toggleAttribute(AtomicString("foo"), std::nullopt, ignored));
  EXPECT_FALSE(el->toggleAttribute(AtomicString("foo"), false, ignored));
  EXPECT_FALSE(el->hasAttributes());
  // setAttribute lowercases in HTML documents; setAttributeNS keeps case.
  el->setAttribute(AtomicString("ALIGN"), AtomicString("left"), ignored);
  EXPECT_EQ(el->getAttributeNames()[0], String("align"));
  el->setAttributeNS(AtomicString::null(), AtomicString("ALIGN"), AtomicString("right"), ignored);
  EXPECT_EQ(el->attributeCount(), 2u);
  EXPECT_EQ(el->getAttribute(AtomicString("ALIGN")), AtomicString("left"));  // lowercased lookup
  EXPECT_EQ(el->getAttributeNS(AtomicString::null(), AtomicString("ALIGN")), AtomicString("right"));
  // NamedNodeMap names omit uppercase names for HTML elements.
  std::vector<String> names = el->attributesMap()->supportedPropertyNames();
  EXPECT_EQ(names.size(), 1u);
  el->removeAttributeNS(AtomicString::null(), AtomicString("ALIGN"));
  // Attr identity and live values.
  Attr* a = el->getAttributeNode(AtomicString("align"));
  EXPECT_TRUE(a == el->attributesMap()->item(0));
  EXPECT_TRUE(a->ownerElement() == el.get());
  el->setAttribute(AtomicString("align"), AtomicString("center"), ignored);
  EXPECT_EQ(a->value(), AtomicString("center"));
  RefPtr<Attr> keep(a);
  el->removeAttribute(AtomicString("align"));
  EXPECT_TRUE(keep->ownerElement() == nullptr);
  EXPECT_EQ(keep->value(), AtomicString("center"));
  // setAttributeNode replaces in place and returns the old Attr.
  el->setAttribute(AtomicString("a"), AtomicString("1"), ignored);
  el->setAttribute(AtomicString("b"), AtomicString("2"), ignored);
  RefPtr<Attr> old = el->getAttributeNode(AtomicString("a"));
  RefPtr<Attr> fresh = doc->createAttribute(AtomicString("a"), ignored);
  fresh->setValue(AtomicString("3"));
  EXPECT_TRUE(el->setAttributeNode(*fresh, ignored) == old);
  EXPECT_EQ(el->getAttributeNames()[0], String("a"));
  EXPECT_EQ(el->getAttribute(AtomicString("a")), AtomicString("3"));
  EXPECT_TRUE(old->ownerElement() == nullptr);
  EXPECT_EQ(old->value(), AtomicString("1"));
  EXPECT_TRUE(el->setAttributeNode(*fresh, ignored) == fresh);  // same node: no-op
  RefPtr<Element> other = make(*doc, "div");
  EXPECT_DOM_THROW(InUseAttributeError, other->setAttributeNode(*fresh, es_));
  EXPECT_DOM_THROW(NotFoundError, other->removeAttributeNode(*fresh, es_));
  EXPECT_DOM_THROW(NotFoundError, other->attributesMap()->removeNamedItem(AtomicString("zz"), es_));
  EXPECT_TRUE(el->removeAttributeNode(*fresh, ignored) == fresh);
  EXPECT_FALSE(el->hasAttribute(AtomicString("a")));
  // Attributes with the same qualified name in different namespaces.
  el->setAttributeNS(AtomicString("ns1"), AtomicString("p:x"), AtomicString("1"), ignored);
  el->setAttributeNS(AtomicString("ns2"), AtomicString("p:x"), AtomicString("2"), ignored);
  EXPECT_EQ(el->getAttribute(AtomicString("p:x")), AtomicString("1"));
  EXPECT_EQ(el->attributesMap()->item(2)->value(), AtomicString("2"));
}

TEST(WptNodes, GetElementsByClassNameAndTagName) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> a = make(*doc, "a"), b = make(*doc, "b");
  a->setClassName("foo");
  b->setClassName("foo bar");
  doc->body()->appendChild(a, ignored);
  a->appendChild(b, ignored);
  EXPECT_EQ(doc->getElementsByClassName("foo")->length(), 2u);
  EXPECT_EQ(doc->getElementsByClassName(" bar  foo ")->length(), 1u);
  EXPECT_EQ(doc->getElementsByClassName("")->length(), 0u);
  EXPECT_EQ(a->getElementsByClassName("foo")->length(), 1u);  // descendants only
  b->setClassName("bar");
  EXPECT_EQ(doc->getElementsByClassName("foo")->length(), 1u);
  RefPtr<Element> svg = doc->createElementNS(ns_names::kSVG, AtomicString("DIV"), ignored);
  doc->body()->appendChild(svg, ignored);
  RefPtr<HTMLCollection> divs = doc->getElementsByTagName(AtomicString("DIV"));
  EXPECT_EQ(divs->length(), 1u);  // HTML elements match lowercased; others exactly
  EXPECT_TRUE(divs->item(0) == svg.get());
  EXPECT_EQ(doc->getElementsByTagName(AtomicString("*"))->length(), doc->getElementsByTagNameNS(AtomicString("*"), AtomicString("*"))->length());
  EXPECT_EQ(doc->getElementsByTagNameNS(ns_names::kSVG, AtomicString("*"))->length(), 1u);
  EXPECT_EQ(doc->getElementsByTagNameNS(AtomicString("*"), AtomicString("a"))->length(), 1u);
}

// --- dom/events ports --------------------------------------------------------------------

TEST(WptEvents, DispatchHandlersChangedAndReenter) {
  TestHost host;
  Document::Init init;
  init.host = &host;
  RefPtr<Document> doc = Document::create(init);
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body"), table = make(*doc, "table"), tbody = make(*doc, "tbody"),
                  parent = make(*doc, "tr"), target = make(*doc, "td");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  body->appendChild(table, ignored);
  table->appendChild(tbody, ignored);
  tbody->appendChild(parent, ignored);
  parent->appendChild(target, ignored);
  std::vector<EventTarget*> targets = {host.window.get(), doc.get(), html.get(), body.get(), table.get(), tbody.get(), parent.get(), target.get()};
  // Event-dispatch-handlers-changed.html
  std::vector<std::pair<EventTarget*, int>> actual;
  std::vector<RefPtr<EventListener>> handlers(4);
  std::map<EventTarget*, int> foo;
  for (int i = 0; i < 4; ++i)
    handlers[i] = makeRef<NativeEventListener>([&, i](Event& e) {
      EventTarget* t = e.currentTarget();
      actual.push_back({t, i});
      if (e.eventPhase() != Event::kBubblingPhase && foo[t] != 1) {
        t->removeEventListener(AtomicString("bar"), *handlers[0], true);
        t->addEventListener(AtomicString("bar"), handlers[2], true);
        foo[t] = 1;
      }
      if (e.eventPhase() != Event::kCapturingPhase && foo[t] != 3) {
        t->removeEventListener(AtomicString("bar"), *handlers[0], false);
        t->addEventListener(AtomicString("bar"), handlers[3], false);
        foo[t] = 3;
      }
    });
  for (EventTarget* t : targets) {
    t->addEventListener(AtomicString("bar"), handlers[0], true);
    t->addEventListener(AtomicString("bar"), handlers[1], false);
  }
  RefPtr<Event> evt = doc->createEvent("Event", ignored);
  evt->initEvent(AtomicString("bar"), true, true);
  target->dispatchEvent(*evt, ignored);
  std::vector<EventTarget*> expectedTargets = {targets[0], targets[1], targets[2], targets[3], targets[4], targets[5], targets[6], targets[7], targets[7],
                                               targets[7], targets[6], targets[5], targets[4], targets[3], targets[2], targets[1], targets[0]};
  std::vector<int> expectedListeners = {0, 0, 0, 0, 0, 0, 0, 0, 1, 3, 1, 1, 1, 1, 1, 1, 1};
  ASSERT_EQ(actual.size(), expectedTargets.size());
  for (size_t i = 0; i < actual.size(); ++i) {
    EXPECT_TRUE(actual[i].first == expectedTargets[i]) << i;
    EXPECT_EQ(actual[i].second, expectedListeners[i]) << i;
  }
  // Event-dispatch-reenter.html
  std::vector<std::pair<EventTarget*, std::string>> seen;
  RefPtr<EventListener> test = makeRef<NativeEventListener>([&](Event& e) {
    seen.push_back({e.currentTarget(), e.type().toUtf8()});
    if (e.currentTarget() == table.get() && e.type() == "foo") {
      RefPtr<Event> inner = doc->createEvent("Event", ignored);
      inner->initEvent(AtomicString("bar2"), true, true);
      target->dispatchEvent(*inner, ignored);
    }
  });
  for (EventTarget* t : targets) {
    t->addEventListener(AtomicString("foo"), test, true);
    t->addEventListener(AtomicString("bar2"), test, false);
  }
  RefPtr<Event> foo2 = doc->createEvent("Event", ignored);
  foo2->initEvent(AtomicString("foo"), false, true);
  target->dispatchEvent(*foo2, ignored);
  std::vector<EventTarget*> exp = {targets[0], targets[1], targets[2], targets[3], targets[4], targets[7], targets[6], targets[5],
                                   targets[4], targets[3], targets[2], targets[1], targets[0], targets[5], targets[6], targets[7]};
  ASSERT_EQ(seen.size(), exp.size());
  for (size_t i = 0; i < exp.size(); ++i) {
    EXPECT_TRUE(seen[i].first == exp[i]) << i;
    EXPECT_EQ(seen[i].second, std::string(i >= 5 && i < 13 ? "bar2" : "foo")) << i;
  }
}

TEST(WptEvents, DispatchEventAndInitEvent) {
  RefPtr<Document> doc = htmlDoc();
  // EventTarget-dispatchEvent.html: uninitialized events and re-dispatch.
  RefPtr<Event> e = doc->createEvent("Event", ignored);
  EXPECT_EQ(e->type(), AtomicString(""));
  EXPECT_FALSE(e->isTrusted());
  EXPECT_DOM_THROW(InvalidStateError, doc->dispatchEvent(*e, es_));  // behaviors.chrome.json "dispatchUninit"
  e->initEvent(AtomicString("type"), false, false);
  EXPECT_NO_DOM_THROW(doc->dispatchEvent(*e, es_));
  RefPtr<Element> target = make(*doc, "div");
  bool inner = false;
  target->addEventListener(AtomicString("type"), makeRef<NativeEventListener>([&](Event& ev) {
                             ExceptionState es;
                             target->dispatchEvent(ev, es);
                             inner = es.code() == DOMExceptionCode::InvalidStateError;
                           }));
  target->dispatchEvent(*e, ignored);
  EXPECT_TRUE(inner);
  EXPECT_TRUE(e->eventPhase() == Event::kNone);
  // Event-initEvent.html
  for (bool bubbles : {true, false})
    for (bool cancelable : {true, false}) {
      RefPtr<Event> ev = doc->createEvent("Event", ignored);
      ev->initEvent(AtomicString("e"), bubbles, cancelable);
      EXPECT_EQ(ev->bubbles(), bubbles);
      EXPECT_EQ(ev->cancelable(), cancelable);
    }
  RefPtr<Event> ev = Event::create(AtomicString("x"), true, true);
  ev->preventDefault();
  ev->stopPropagation();
  ev->initEvent(AtomicString("y"), false, false);
  EXPECT_FALSE(ev->defaultPrevented());  // initEvent resets the flags
  EXPECT_FALSE(ev->cancelBubble());
  EXPECT_EQ(ev->type(), AtomicString("y"));
  bool reinitSeen = false;
  target->addEventListener(AtomicString("y"), makeRef<NativeEventListener>([&](Event& inside) {
                             inside.initEvent(AtomicString("z"), false, false);  // ignored while dispatching
                             reinitSeen = inside.type() == "y";
                           }));
  RefPtr<Event> y = doc->createEvent("Event", ignored);
  y->initEvent(AtomicString("y"), false, false);
  target->dispatchEvent(*y, ignored);
  EXPECT_TRUE(reinitSeen);
  // Event-cancelBubble / returnValue / defaultPrevented.
  RefPtr<Event> c = Event::create(AtomicString("c"), false, true);
  c->setCancelBubble(true);
  c->setCancelBubble(false);  // false does nothing
  EXPECT_TRUE(c->cancelBubble());
  c->setReturnValue(false);
  EXPECT_TRUE(c->defaultPrevented());
  c->setReturnValue(true);
  EXPECT_TRUE(c->defaultPrevented());
  RefPtr<Event> nc = Event::create(AtomicString("c"), false, false);
  nc->preventDefault();
  EXPECT_FALSE(nc->defaultPrevented());
}

TEST(WptEvents, AddEventListenerOptions) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> t = make(*doc, "div");
  Logger log;
  // once: removed before the callback runs; a second add while dispatching works.
  AddEventListenerOptions once;
  once.once = true;
  RefPtr<EventListener> l = log.listener("once");
  t->addEventListener(AtomicString("x"), l, once);
  t->addEventListener(AtomicString("x"), l, once);  // duplicate ignored
  t->dispatchSimpleEvent(AtomicString("x"));
  t->dispatchSimpleEvent(AtomicString("x"));
  EXPECT_EQ(log.log.size(), 1u);
  // once with a capture and a non-capture registration of the same callback.
  log.log.clear();
  AddEventListenerOptions onceCapture = once;
  onceCapture.capture = true;
  t->addEventListener(AtomicString("y"), l, once);
  t->addEventListener(AtomicString("y"), l, onceCapture);
  t->dispatchSimpleEvent(AtomicString("y"));
  t->dispatchSimpleEvent(AtomicString("y"));
  EXPECT_EQ(log.log.size(), 2u);
  // passive: preventDefault is ignored.
  AddEventListenerOptions passive;
  passive.passive = passive.passiveSpecified = true;
  bool prevented = true;
  t->addEventListener(AtomicString("p"), makeRef<NativeEventListener>([&](Event& e) {
                        e.preventDefault();
                        prevented = e.defaultPrevented();
                      }),
                      passive);
  EXPECT_TRUE(t->dispatchEvent(*Event::create(AtomicString("p"), false, true)));
  EXPECT_FALSE(prevented);
  // Default passive value for wheel/touch on document, root and body only.
  EXPECT_TRUE(doc->defaultPassiveValue(AtomicString("wheel")));
  EXPECT_TRUE(doc->body()->defaultPassiveValue(AtomicString("touchstart")));
  EXPECT_FALSE(t->defaultPassiveValue(AtomicString("wheel")));
  EXPECT_FALSE(doc->defaultPassiveValue(AtomicString("click")));
  // signal: abort removes the listener; an aborted signal adds nothing.
  log.log.clear();
  RefPtr<AbortController> controller = AbortController::create(*doc);
  AddEventListenerOptions withSignal;
  withSignal.signal = &controller->signal();
  t->addEventListener(AtomicString("s"), log.listener("s"), withSignal);
  t->dispatchSimpleEvent(AtomicString("s"));
  controller->abort(JSValueSlot());
  t->dispatchSimpleEvent(AtomicString("s"));
  t->addEventListener(AtomicString("s"), log.listener("s2"), withSignal);
  t->dispatchSimpleEvent(AtomicString("s"));
  EXPECT_EQ(log.log, std::vector<std::string>({"s"}));
  // Removing the listener first and dropping the target is safe.
  RefPtr<AbortController> c2 = AbortController::create(*doc);
  {
    RefPtr<Element> gone = make(*doc, "div");
    AddEventListenerOptions o;
    o.signal = &c2->signal();
    gone->addEventListener(AtomicString("s"), log.listener("gone"), o);
  }
  c2->abort(JSValueSlot());
  // A listener removed and re-added during dispatch does not run twice.
  log.log.clear();
  RefPtr<EventListener> second = log.listener("second");
  t->addEventListener(AtomicString("r"), makeRef<NativeEventListener>([&](Event&) {
                        t->removeEventListener(AtomicString("r"), *second, false);
                        t->addEventListener(AtomicString("r"), second, false);
                      }));
  t->addEventListener(AtomicString("r"), second);
  t->dispatchSimpleEvent(AtomicString("r"));
  t->dispatchSimpleEvent(AtomicString("r"));
  EXPECT_TRUE(log.log.empty());  // the clone holds the removed registration only
}

TEST(WptEvents, DispatchTargetMovedAndLegacyTypes) {
  RefPtr<Document> doc = htmlDoc();
  RefPtr<Element> parent = make(*doc, "div"), target = make(*doc, "span"), other = make(*doc, "p");
  doc->body()->appendChild(parent, ignored);
  doc->body()->appendChild(other, ignored);
  parent->appendChild(target, ignored);
  // Event-dispatch-target-moved.html: the path is fixed at dispatch time.
  std::vector<EventTarget*> seen;
  for (EventTarget* t : std::vector<EventTarget*>{doc.get(), doc->body(), parent.get(), target.get(), other.get()})
    t->addEventListener(AtomicString("foo"), makeRef<NativeEventListener>([&](Event& e) {
                          seen.push_back(e.currentTarget());
                          if (e.currentTarget() == target.get()) other->appendChild(target, ignored);
                        }));
  target->dispatchEvent(*Event::create(AtomicString("foo"), true, false));
  EXPECT_TRUE(seen == std::vector<EventTarget*>({target.get(), parent.get(), doc->body(), doc.get()}));
  // webkit-animation-end-event.html: trusted animationend reaches
  // webkitAnimationEnd listeners when no animationend listener exists.
  Logger log;
  target->addEventListener(AtomicString("webkitAnimationEnd"), log.listener("prefixed"));
  RefPtr<Event> trusted = Event::create(AtomicString("animationend"), true, false);
  target->dispatchEvent(*trusted);
  EXPECT_EQ(log.log.size(), 1u);
  EXPECT_EQ(trusted->type(), AtomicString("animationend"));
  RefPtr<Event> untrusted = Event::create(AtomicString("animationend"), true, false);
  target->dispatchEvent(*untrusted, ignored);
  EXPECT_EQ(log.log.size(), 1u);
  target->addEventListener(AtomicString("animationend"), log.listener("unprefixed"));
  target->dispatchEvent(*Event::create(AtomicString("animationend"), true, false));
  EXPECT_EQ(log.log, std::vector<std::string>({"prefixed", "unprefixed"}));
}

TEST(DomCore, NodesKeepTheirDocumentAlive) {
  // ARCHITECTURE.md §6.1: a node outliving every other reference to its
  // document keeps the document alive (torn down: its children removed).
  RefPtr<Element> kept, detached;
  RefPtr<DocumentType> dt;
  {
    RefPtr<Document> doc = htmlDoc();
    DOMImplementation& impl = doc->implementation();
    dt = impl.createDocumentType("foo", "", "", ignored);
    RefPtr<Document> xml = impl.createDocument(AtomicString::null(), "foo", dt.get(), ignored);
    kept = doc->createElement(AtomicString("p"), ignored);
    doc->body()->appendChild(kept, ignored);
    detached = doc->createElement(AtomicString("q"), ignored);
  }
  Document& owner = kept->document();
  EXPECT_TRUE(&detached->document() == &owner);
  EXPECT_TRUE(kept->parentNode() == nullptr);
  EXPECT_FALSE(kept->isConnected());
  EXPECT_TRUE(owner.firstChild() == nullptr);
  EXPECT_EQ(owner.nodeCount(), size_t(2));  // kept, detached
  // A new reference to the kept-alive document, dropped again.
  { RefPtr<Document> again(&owner); again->appendChild(again->createElement(AtomicString("r"), ignored), ignored); }
  EXPECT_EQ(owner.nodeCount(), size_t(2));
  detached = nullptr;
  EXPECT_EQ(owner.nodeCount(), size_t(1));
  kept = nullptr;  // the last node: the document goes with it
  EXPECT_TRUE(dt->ownerDocument() != nullptr);
  EXPECT_TRUE(dt->parentNode() == nullptr);
  dt = nullptr;
}

TEST(Dom, UntypedLastReleaseStillKeepsDocumentForLiveNodes) {
  // Every release path reaches Document::removedLastRef: here the last
  // reference goes through a RefCountedBase*, as a JS wrapper's finalizer
  // releases it (src/js/wrapper.h). The verifier's ASan repro.
  size_t before = Document::liveDocumentCount();
  {
    RefPtr<Document> d = Document::createHTML();
    RefPtr<Element> e = d->createElement(AtomicString("div"), ignored);
    RefCountedBase* b = d.get();
    b->ref();
    d = nullptr;
    b->deref();
    EXPECT_EQ(e->document().nodeCount(), size_t(1));  // alive while e is
    EXPECT_EQ(Document::liveDocumentCount(), before + 1);
  }
  EXPECT_EQ(Document::liveDocumentCount(), before);  // no leak once both counts are 0
}

TEST(Dom, WrapperFinalizerReleaseTearsDownAndDefersDeletion) {
  // A wrapper holds one strong reference as RefCountedBase* and its
  // finalizer drops it (wrapper.h steps 4-5); the document was the only
  // other holder. The tree tears down, the referenced element survives.
  size_t before = Document::liveDocumentCount();
  struct FakeWrapper {
    RefCountedBase* ref;
    void finalize() { std::exchange(ref, nullptr)->deref(); }
  };
  RefPtr<Element> e;
  auto token = std::make_shared<char>();
  {
    RefPtr<Document> doc = htmlDoc();
    e = doc->createElement(AtomicString("div"), ignored);
    doc->body()->appendChild(e, ignored);
    doc->eventLoop().queueMicrotask([token] {});
    FakeWrapper wrapper{doc.get()};
    doc->ref();
    doc = nullptr;
    wrapper.finalize();
  }
  EXPECT_TRUE(e->parentNode() == nullptr);  // torn down, still alive
  EXPECT_EQ(e->document().nodeCount(), size_t(1));
  EXPECT_EQ(Document::liveDocumentCount(), before + 1);
  // Its own loop's queue went with the teardown (the mutation observer's
  // queued flag relies on that).
  EXPECT_EQ(token.use_count(), 1);
  {
    // A reference taken and dropped again (resurrection) tears down again
    // and does not delete while e lives.
    RefPtr<Document> again(&e->document());
    again->appendChild(again->createElement(AtomicString("r"), ignored), ignored);
  }
  EXPECT_EQ(Document::liveDocumentCount(), before + 1);
  e = nullptr;  // the last node: the document goes with it (ASan checks)
  EXPECT_EQ(Document::liveDocumentCount(), before);
}

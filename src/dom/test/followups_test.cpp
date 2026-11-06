// w2-followups: Node::isInclusiveAncestorOf, TreeScope id ordering at scale, the document's Selection owner, the
// live-range hook shortcut and the created-event initialized flag.
#include <functional>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "framework/test.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::dom;

namespace {
IgnoredExceptionState ignored;
RefPtr<Element> make(Document& doc, const char* tag, const char* id = nullptr) {
  RefPtr<Element> e = doc.createElement(AtomicString(tag), ignored);
  if (id) e->setAttribute(AtomicString("id"), AtomicString(id), ignored);
  return e;
}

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
}  // namespace

TEST(FollowupsNode, IsInclusiveAncestorOf) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body"), div = make(*doc, "div"), span = make(*doc, "span"),
                  other = make(*doc, "p");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  body->appendChild(div, ignored);
  div->appendChild(span, ignored);
  body->appendChild(other, ignored);
  EXPECT_TRUE(html->isInclusiveAncestorOf(*span));
  EXPECT_TRUE(div->isInclusiveAncestorOf(*span));
  EXPECT_TRUE(span->isInclusiveAncestorOf(*span));
  EXPECT_TRUE(doc->isInclusiveAncestorOf(*span));
  EXPECT_FALSE(span->isInclusiveAncestorOf(*div));  // a descendant is not an ancestor
  EXPECT_FALSE(other->isInclusiveAncestorOf(*span));
  EXPECT_FALSE(div->isInclusiveAncestorOf(*other));
  RefPtr<Element> detached = make(*doc, "i");
  EXPECT_FALSE(detached->isInclusiveAncestorOf(*span));
  EXPECT_FALSE(html->isInclusiveAncestorOf(*detached));
}

TEST(FollowupsTreeScope, DuplicateIdsStayInTreeOrder) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  // Build [a0 ... a49] in order, then add elements out of order, nested and moved, and compare with tree order.
  std::vector<RefPtr<Element>> list;
  for (int i = 0; i < 50; ++i) {
    list.push_back(make(*doc, "div", "dup"));
    body->appendChild(list.back(), ignored);
  }
  EXPECT_EQ(doc->getElementById(AtomicString("dup")), list[0].get());
  RefPtr<Element> first = make(*doc, "section", "dup");
  body->insertBefore(first, list[0].get(), ignored);  // new first
  EXPECT_EQ(doc->getElementById(AtomicString("dup")), first.get());
  RefPtr<Element> middle = make(*doc, "section", "dup");
  body->insertBefore(middle, list[25].get(), ignored);
  RefPtr<Element> nested = make(*doc, "section");  // a subtree whose descendant has the id, inserted before list[10]
  RefPtr<Element> inner = make(*doc, "b", "dup");
  nested->appendChild(inner, ignored);
  body->insertBefore(nested, list[10].get(), ignored);
  RefPtr<Element> last = make(*doc, "section", "dup");
  html->appendChild(last, ignored);  // after body: last in the document
  const std::vector<Element*>* ids = doc->elementsById(AtomicString("dup"));
  ASSERT_OR_RETURN(ids);
  EXPECT_EQ(ids->size(), 54u);
  for (size_t i = 1; i < ids->size(); ++i) EXPECT_TRUE(NodeTraversal::precedes(*(*ids)[i - 1], *(*ids)[i])) << i;
  EXPECT_EQ(ids->front(), first.get());
  EXPECT_EQ(ids->back(), last.get());
  // Moving an element re-registers it at its new place; removing the first promotes the next.
  body->insertBefore(list[40], first.get(), ignored);
  EXPECT_EQ(doc->getElementById(AtomicString("dup")), list[40].get());
  body->removeChild(*list[40], ignored);
  EXPECT_EQ(doc->getElementById(AtomicString("dup")), first.get());
  ids = doc->elementsById(AtomicString("dup"));
  ASSERT_OR_RETURN(ids);
  EXPECT_EQ(ids->size(), 53u);
  for (size_t i = 1; i < ids->size(); ++i) EXPECT_TRUE(NodeTraversal::precedes(*(*ids)[i - 1], *(*ids)[i])) << i;
  EXPECT_TRUE(doc->containsMultipleElementsWithId(AtomicString("dup")));
}

TEST(FollowupsTreeScope, ManySiblingsWithOneIdAppendInOrder) {
  // The parser's pattern: thousands of siblings sharing an id. Appending is one comparison with the previous entry.
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  Element* firstElement = nullptr;
  for (int i = 0; i < 5000; ++i) {
    RefPtr<Element> e = make(*doc, "li", "item");
    if (!firstElement) firstElement = e.get();
    body->appendChild(e, ignored);
  }
  ASSERT_OR_RETURN(doc->elementsById(AtomicString("item")));
  EXPECT_EQ(doc->elementsById(AtomicString("item"))->size(), 5000u);
  EXPECT_EQ(doc->getElementById(AtomicString("item")), firstElement);
}

TEST(FollowupsSelection, DocumentWithoutBrowsingContextHasNoSelection) {
  size_t before = Document::liveDocumentCount();
  {
    RefPtr<Document> doc = Document::createHTML();
    RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
    doc->appendChild(html, ignored);
    html->appendChild(body, ignored);
    EXPECT_TRUE(doc->getSelection() == nullptr);  // Selection API: null without a browsing context (and no leak)
    EXPECT_TRUE(doc->selectionIfCreated() == nullptr);
  }
  EXPECT_EQ(Document::liveDocumentCount(), before);
}

TEST(FollowupsSelection, DocumentOwnsOneSelection) {
  size_t before = Document::liveDocumentCount();
  {
    TestHost host;  // destroyed last: its loop keeps cancelled tasks (and what they captured) until then
    RefPtr<Document> doc = Document::createHTML();
    doc->setHost(&host);
    RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
    doc->appendChild(html, ignored);
    html->appendChild(body, ignored);
    EXPECT_TRUE(doc->selectionIfCreated() == nullptr);
    RefPtr<Selection> sel = doc->getSelection();
    ASSERT_OR_RETURN(sel);
    EXPECT_TRUE(sel.get() == doc->getSelection().get());  // one per document
    EXPECT_TRUE(doc->selectionIfCreated() == sel.get());
    EXPECT_EQ(sel->rangeCount(), 0u);
    EXPECT_EQ(sel->type(), String("None"));
    sel->collapse(body.get(), 0, ignored);
    EXPECT_EQ(sel->type(), String("Caret"));
    EXPECT_EQ(sel->anchorNode(), body.get());
    // The selection follows DOM mutations like any live range.
    RefPtr<Element> a = make(*doc, "a"), b = make(*doc, "b");
    body->appendChild(a, ignored);
    body->appendChild(b, ignored);
    sel->collapse(body.get(), 2, ignored);
    body->removeChild(*a, ignored);
    EXPECT_EQ(sel->focusOffset(), 1u);
    // Document -> Selection -> Range -> Document is a cycle while the selection has a range: emptying it (what a frame
    // detach does through Document::setHost(nullptr), and tearDown) releases the document.
    sel->removeAllRanges();
    doc->eventLoop().runReadyTasks();  // the queued selectionchange task holds the document until it runs
    doc->setHost(nullptr);
  }
  EXPECT_EQ(Document::liveDocumentCount(), before);
}

TEST(FollowupsSelection, DetachingFromTheFrameReleasesTheSelectionCycle) {
  size_t before = Document::liveDocumentCount();
  {
    TestHost host;  // destroyed last: its loop keeps cancelled tasks (and what they captured) until then
    RefPtr<Document> doc = Document::createHTML();
    doc->setHost(&host);
    RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
    doc->appendChild(html, ignored);
    html->appendChild(body, ignored);
    {
      RefPtr<Selection> sel = doc->getSelection();
      sel->selectAllChildren(*body, ignored);
      EXPECT_EQ(sel->rangeCount(), 1u);
    }
    EXPECT_TRUE(doc->selectionIfCreated() != nullptr);
    doc->setHost(nullptr);  // Frame::detach: the document lets go of its selection (and with it the cycle)
    EXPECT_TRUE(doc->selectionIfCreated() == nullptr);
    EXPECT_TRUE(doc->getSelection() == nullptr);  // no browsing context any more: null
    doc->setHost(&host);
    doc->getSelection()->removeAllRanges();
    doc->setHost(nullptr);
  }
  EXPECT_EQ(Document::liveDocumentCount(), before);
}

TEST(FollowupsRange, UnaffectedRangesSkipTheIndexComputation) {
  // A removal elsewhere leaves unrelated ranges alone (and does not scan their siblings).
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body"), x = make(*doc, "x"), y = make(*doc, "y"), z = make(*doc, "z");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  body->appendChild(x, ignored);
  body->appendChild(y, ignored);
  html->appendChild(z, ignored);
  RefPtr<Range> inZ = doc->createRange();
  inZ->setStart(*z, 0, ignored);
  inZ->setEnd(*z, 0, ignored);
  RefPtr<Range> afterY = doc->createRange();
  afterY->setStart(*body, 2, ignored);
  afterY->setEnd(*body, 2, ignored);
  RefPtr<Range> insideX = doc->createRange();
  insideX->setStart(*x, 0, ignored);
  insideX->setEnd(*x, 0, ignored);
  body->removeChild(*x, ignored);
  EXPECT_EQ(inZ->startContainer(), z.get());
  EXPECT_EQ(afterY->startOffset(), 1u);
  EXPECT_EQ(insideX->startContainer(), body.get());
  EXPECT_EQ(insideX->startOffset(), 0u);
}

TEST(FollowupsEvent, CreatedEventsStartUninitialized) {
  RefPtr<Document> doc = Document::createHTML();
  ExceptionState es;
  RefPtr<Event> e = doc->createEvent("Event", es);
  ASSERT_OR_RETURN(e);
  EXPECT_FALSE(e->initializedFlag());  // DOM §4.5 createEvent step 6
  e->initEvent(AtomicString("x"), false, false);
  EXPECT_TRUE(e->initializedFlag());
  EXPECT_TRUE(Event::create(AtomicString("y"))->initializedFlag());
}

// --- proto-followups ---------------------------------------------------------------------------------------------

namespace {
// Records the class lists of classAttributeChanged.
class ClassHost final : public RenderingHost {
 public:
  std::vector<std::vector<AtomicString>> olds, news;
  void nodeWillBeDestroyed(Node&) override {}
  void nodeWillBeRemoved(Node&) override {}
  void subtreeRemoved(Node&) override {}
  void childrenChanged(ContainerNode&, const ChildChange&) override {}
  void styleInvalidated(Node&, StyleChangeType) override {}
  void attributeChanged(Element&, const QualifiedName&) override {}
  void classAttributeChanged(Element&, const std::vector<AtomicString>& o, const std::vector<AtomicString>& n) override {
    olds.push_back(o);
    news.push_back(n);
  }
  void idChanged(Element&, const AtomicString&, const AtomicString&) override {}
  void pseudoStateChanged(Element&, PseudoState) override {}
  void textChanged(CharacterData&) override {}
  void styleSheetsChanged(Document&) override {}
};

std::vector<std::string> strings(const std::vector<AtomicString>& v) {
  std::vector<std::string> out;
  for (const AtomicString& a : v) out.push_back(a.string().toUtf8());
  return out;
}

int gHookCalls = 0;
std::string gHookLast;
void inlineStyleProbe(Element&, const AtomicString& value) {
  ++gHookCalls;
  gHookLast = value.isNull() ? "<null>" : value.string().toUtf8();
}

class CountingEngine final : public SelectorEngine {
 public:
  int compiles = 0;
  RefPtr<Compiled> compile(const String&, Document&, ExceptionState&) override {
    ++compiles;
    return nullptr;
  }
  bool matches(const Compiled&, Element&, const Node*) override { return false; }
  void queryAll(const Compiled&, ContainerNode&, std::vector<Element*>&, bool) override {}
};
}  // namespace

// Item 0b: an observer removed (and destroyed) by an earlier observer's callback is not called.
TEST(ProtoFollowups, ContextDestroyedToleratesAnObserverRemovedByAnEarlierCallback) {
  RefPtr<Document> doc = Document::createHTML();
  struct Observer : ContextDestroyedObserver {
    int calls = 0;
    std::function<void()> onCall;
    void contextDestroyed(ExecutionContext&) override {
      ++calls;
      if (onCall) onCall();
    }
  };
  Observer first, victim, last;
  first.onCall = [&] { doc->removeContextDestroyedObserver(&victim); };  // e.g. the keep-alive release that frees it
  doc->addContextDestroyedObserver(&first);
  doc->addContextDestroyedObserver(&victim);
  doc->addContextDestroyedObserver(&last);
  doc->notifyContextDestroyed();
  EXPECT_EQ(first.calls, 1);
  EXPECT_EQ(victim.calls, 0);
  EXPECT_EQ(last.calls, 1);
  doc->notifyContextDestroyed();  // runs once
  EXPECT_EQ(first.calls, 1);
  // An observer that removes itself while it is being called, and one added during the notification, are both fine.
  RefPtr<Document> doc2 = Document::createHTML();
  Observer self, late;
  self.onCall = [&] {
    doc2->removeContextDestroyedObserver(&self);
    doc2->addContextDestroyedObserver(&late);  // refused: the context is destroyed
  };
  doc2->addContextDestroyedObserver(&self);
  doc2->notifyContextDestroyed();
  EXPECT_EQ(self.calls, 1);
  EXPECT_EQ(late.calls, 0);
}

// Item 1: a document with no engine of its own uses the process-wide default.
TEST(ProtoFollowups, DocumentsWithoutAnEngineUseTheDefaultSelectorEngine) {
  RefPtr<Document> doc = Document::createHTML();
  SelectorEngine* saved = Document::defaultSelectorEngine();
  Document::setDefaultSelectorEngine(nullptr);
  EXPECT_TRUE(doc->selectorEngine() == nullptr);
  RefPtr<Element> html = make(*doc, "html");
  doc->appendChild(html, ignored);
  ExceptionState es;
  EXPECT_TRUE(html->querySelector("p", es) == nullptr);
  EXPECT_TRUE(es.hadException());  // no engine at all: NotSupportedError, not a crash
  CountingEngine fallback, own;
  Document::setDefaultSelectorEngine(&fallback);
  EXPECT_TRUE(doc->selectorEngine() == &fallback);
  ExceptionState es2;
  html->querySelector("p", es2);
  EXPECT_EQ(fallback.compiles, 1);
  doc->setSelectorEngine(&own);
  html->querySelector("p", es2);
  EXPECT_EQ(own.compiles, 1);
  EXPECT_EQ(fallback.compiles, 1);
  doc->setSelectorEngine(nullptr);
  Document::setDefaultSelectorEngine(saved);
}

// Item 17: the old class list handed to the rendering host comes from the old attribute value.
TEST(ProtoFollowups, ClassAttributeChangeReportsTheOldListFromTheOldValue) {
  RefPtr<Document> doc = Document::createHTML();
  ClassHost host;
  doc->setRenderingHost(&host);
  RefPtr<Element> e = make(*doc, "div");
  e->setAttribute(AtomicString("class"), AtomicString("a b"), ignored);  // nothing asked for classNames() before
  ASSERT_EQ(host.olds.size(), 1u);
  EXPECT_TRUE(strings(host.olds[0]).empty());
  EXPECT_EQ(strings(host.news[0]), (std::vector<std::string>{"a", "b"}));
  e->setAttribute(AtomicString("class"), AtomicString("b  c b"), ignored);
  EXPECT_EQ(strings(host.olds[1]), (std::vector<std::string>{"a", "b"}));
  EXPECT_EQ(strings(host.news[1]), (std::vector<std::string>{"b", "c"}));
  e->removeAttribute(AtomicString("class"));
  EXPECT_EQ(strings(host.olds[2]), (std::vector<std::string>{"b", "c"}));
  EXPECT_TRUE(strings(host.news[2]).empty());
  doc->setRenderingHost(nullptr);
}

// Item 19: the style attribute reaches an existing inline block with no rendering host (css/om installs the hook).
TEST(ProtoFollowups, InlineStyleAttributeHookRunsWithoutARenderingHost) {
  gHookCalls = 0;
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> e = make(*doc, "div");
  Element::setInlineStyleAttributeHook(&inlineStyleProbe);
  e->setAttribute(AtomicString("style"), AtomicString("color: red"), ignored);
  EXPECT_EQ(gHookCalls, 0);  // no inline block exists yet: nothing to refresh
  struct Block : RefCounted<Block> {};
  e->setInlineStyleData(makeRef<Block>());
  e->setAttribute(AtomicString("style"), AtomicString("color: blue"), ignored);
  EXPECT_EQ(gHookCalls, 1);
  EXPECT_EQ(gHookLast, std::string("color: blue"));
  e->removeAttribute(AtomicString("style"));
  EXPECT_EQ(gHookCalls, 2);
  EXPECT_EQ(gHookLast, std::string("<null>"));
  Element::setInlineStyleAttributeHook(nullptr);
}

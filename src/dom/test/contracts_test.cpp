// Wave-0 dom contracts (ARCHITECTURE.md §3.9): RenderingHost mutation hooks,
// PseudoKey storage, DOMTimerManager clamping, ExecutionContext on Document,
// AbortSignal with JSValueSlot reasons.
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/abort_controller.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

RefPtr<Element> make(Document& doc, const char* tag) {
  IgnoredExceptionState es;
  return doc.createElement(AtomicString(tag), es);
}

// Records every RenderingHost call with what the tree looked like then.
class RecordingHost final : public RenderingHost {
 public:
  struct Removal {
    Node* child;
    Node* parentAtCall;
  };
  std::vector<Removal> removals;
  std::vector<std::pair<ContainerNode*, ChildChange>> changes;
  std::vector<std::pair<AtomicString, AtomicString>> ids;
  std::vector<PseudoState> pseudoStates;
  std::vector<std::string> order;

  void nodeWillBeDestroyed(Node&) override {}
  void nodeWillBeRemoved(Node& child) override {
    removals.push_back({&child, child.parentNode()});
    order.push_back("willRemove");
  }
  void subtreeRemoved(Node&) override { order.push_back("subtreeRemoved"); }
  void childrenChanged(ContainerNode& parent, const ChildChange& change) override {
    changes.emplace_back(&parent, change);
    order.push_back("childrenChanged");
  }
  void styleInvalidated(Node&, StyleChangeType) override {}
  void attributeChanged(Element&, const QualifiedName&) override {}
  void classAttributeChanged(Element&, const std::vector<AtomicString>&, const std::vector<AtomicString>&) override {}
  void idChanged(Element&, const AtomicString& oldId, const AtomicString& newId) override { ids.emplace_back(oldId, newId); }
  void pseudoStateChanged(Element&, PseudoState state) override { pseudoStates.push_back(state); }
  void textChanged(CharacterData&) override {}
  void styleSheetsChanged(Document&) override {}
};

}  // namespace

TEST(DomContracts, NodeWillBeRemovedRunsWithParentSet) {
  RefPtr<Document> doc = Document::createHTML();
  RecordingHost host;
  doc->setRenderingHost(&host);
  RefPtr<Element> html = make(*doc, "html");
  RefPtr<Element> a = make(*doc, "a");
  RefPtr<Element> b = make(*doc, "b");
  RefPtr<Element> c = make(*doc, "c");
  ExceptionState es;
  doc->appendChild(html, es);
  html->appendChild(a, es);
  html->appendChild(b, es);
  html->appendChild(c, es);
  host.changes.clear();
  host.order.clear();

  html->removeChild(*b, es);
  EXPECT_FALSE(es.hadException());
  ASSERT_EQ(host.removals.size(), 1u);
  EXPECT_TRUE(host.removals[0].child == b.get());
  EXPECT_TRUE(host.removals[0].parentAtCall == html.get());  // parent still set
  // DOM "remove": willRemove before detach, children changed last.
  ASSERT_EQ(host.order.size(), 3u);
  EXPECT_EQ(host.order[0], std::string("willRemove"));
  EXPECT_EQ(host.order[1], std::string("subtreeRemoved"));
  EXPECT_EQ(host.order[2], std::string("childrenChanged"));
  // childrenChanged reports both former siblings.
  ASSERT_EQ(host.changes.size(), 1u);
  EXPECT_TRUE(host.changes[0].first == html.get());
  const ChildChange& removed = host.changes[0].second;
  EXPECT_TRUE(removed.type == ChildChange::Type::Removed);
  EXPECT_TRUE(removed.previousSibling == a.get());
  EXPECT_TRUE(removed.nextSibling == c.get());
  EXPECT_TRUE(removed.changed == b.get());

  // Insertion between a and c reports both siblings too.
  host.changes.clear();
  html->insertBefore(b, c.get(), es);
  ASSERT_EQ(host.changes.size(), 1u);
  const ChildChange& inserted = host.changes[0].second;
  EXPECT_TRUE(inserted.type == ChildChange::Type::Inserted);
  EXPECT_TRUE(inserted.previousSibling == a.get());
  EXPECT_TRUE(inserted.nextSibling == c.get());
  EXPECT_TRUE(inserted.changed == b.get());

  // Text data changes are reported to the parent as TextChanged.
  RefPtr<Text> text = doc->createTextNode("x");
  b->appendChild(text, es);
  host.changes.clear();
  text->appendData("y");
  ASSERT_EQ(host.changes.size(), 1u);
  EXPECT_TRUE(host.changes[0].first == b.get());
  EXPECT_TRUE(host.changes[0].second.type == ChildChange::Type::TextChanged);
  EXPECT_TRUE(host.changes[0].second.changed == text.get());
  doc->setRenderingHost(nullptr);
}

TEST(DomContracts, IdAndPseudoStateChanges) {
  RefPtr<Document> doc = Document::createHTML();
  RecordingHost host;
  doc->setRenderingHost(&host);
  RefPtr<Element> html = make(*doc, "html");
  ExceptionState es;
  doc->appendChild(html, es);
  html->setAttribute(AtomicString("id"), AtomicString("one"), es);
  html->setAttribute(AtomicString("id"), AtomicString("two"), es);
  html->setAttribute(AtomicString("id"), AtomicString("two"), es);  // unchanged: no call
  ASSERT_EQ(host.ids.size(), 2u);
  EXPECT_TRUE(host.ids[0].first.isNull() || host.ids[0].first.isEmpty());
  EXPECT_EQ(host.ids[0].second, AtomicString("one"));
  EXPECT_EQ(host.ids[1].first, AtomicString("one"));
  EXPECT_EQ(host.ids[1].second, AtomicString("two"));
  html->setHovered(true);
  ASSERT_EQ(host.pseudoStates.size(), 1u);
  EXPECT_TRUE(host.pseudoStates[0] == PseudoState::Hover);
  doc->setRenderingHost(nullptr);
}

TEST(DomContracts, PseudoKeyMapSeparatesArguments) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> div = make(*doc, "div");
  auto styleA = std::shared_ptr<const style::ComputedStyle>(reinterpret_cast<const style::ComputedStyle*>(new int(1)),
                                                            [](const style::ComputedStyle* p) { delete reinterpret_cast<const int*>(p); });
  auto styleB = std::shared_ptr<const style::ComputedStyle>(reinterpret_cast<const style::ComputedStyle*>(new int(2)),
                                                            [](const style::ComputedStyle* p) { delete reinterpret_cast<const int*>(p); });
  PseudoKey a(PseudoId::Highlight, AtomicString("a"));
  PseudoKey b(PseudoId::Highlight, AtomicString("b"));
  div->setPseudoElementStyle(a, styleA);
  div->setPseudoElementStyle(b, styleB);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoKey(PseudoId::Highlight, AtomicString("a"))) == styleA);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoKey(PseudoId::Highlight, AtomicString("b"))) == styleB);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoKey(PseudoId::Highlight, AtomicString("c"))) == nullptr);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoId::Before) == nullptr);

  // Nested pseudos are keyed by the whole chain: ::after::marker differs
  // from ::marker.
  PseudoKey after(PseudoId::After);
  PseudoKey afterMarker(PseudoId::Marker, AtomicString(), &after);
  div->setPseudoElementStyle(afterMarker, styleA);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoId::Marker) == nullptr);
  PseudoKey after2(PseudoId::After);
  EXPECT_TRUE(div->pseudoElementStyle(PseudoKey(PseudoId::Marker, AtomicString(), &after2)) == styleA);
  EXPECT_TRUE(afterMarker != PseudoKey(PseudoId::Marker));

  size_t count = 0;
  div->forEachPseudoElementData([&](const PseudoKey&, const std::shared_ptr<const style::ComputedStyle>&, layout::LayoutObject*) { ++count; });
  EXPECT_EQ(count, 3u);
  // Clearing both halves removes the entry.
  div->setPseudoElementStyle(a, nullptr);
  count = 0;
  div->forEachPseudoElementData([&](const PseudoKey&, const std::shared_ptr<const style::ComputedStyle>&, layout::LayoutObject*) { ++count; });
  EXPECT_EQ(count, 2u);
  EXPECT_TRUE(div->pseudoElementStyle(b) == styleB);

  div->setStyleAffectedFlags(0x5u);
  EXPECT_EQ(div->styleAffectedFlags(), 0x5u);
}

TEST(DomContracts, TimerManagerClampsAtNestingLevelSix) {
  RefPtr<Document> doc = Document::createHTML();
  doc->eventLoop().setVirtualTime(true);
  ExecutionContext& context = *doc;
  DOMTimerManager& timers = context.timers();
  // Each callback schedules the next 0 ms timeout. HTML §8.6 step 11: the
  // timer created from a task at nesting level > 5 is clamped to 4 ms.
  std::vector<int> levels;
  std::vector<double> timeouts;
  std::function<void()> step;
  step = [&] {
    levels.push_back(timers.currentNestingLevel());
    if (levels.size() < 8) {
      timers.setTimeout(NativeTimerHandler::create(step), 0);
      timeouts.push_back(timers.lastScheduledTimeoutMs());
    }
  };
  timers.setTimeout(NativeTimerHandler::create(step), 0);
  timeouts.push_back(timers.lastScheduledTimeoutMs());
  doc->eventLoop().runUntilIdle(10);
  ASSERT_EQ(levels.size(), 8u);
  for (size_t i = 0; i < levels.size(); ++i) EXPECT_EQ(levels[i], static_cast<int>(i + 1));
  ASSERT_EQ(timeouts.size(), 8u);
  // Timers created at levels 0..5 are not clamped (no 1 ms minimum);
  // the one created by the level-6 task is.
  for (size_t i = 0; i < 6; ++i) EXPECT_EQ(timeouts[i], 0.0);
  EXPECT_EQ(timeouts[6], 4.0);
  EXPECT_EQ(timeouts[7], 4.0);
  // A negative timeout behaves as 0 and an explicit 10 ms is untouched.
  timers.setTimeout(NativeTimerHandler::create([] {}), -5);
  EXPECT_EQ(timers.lastScheduledTimeoutMs(), 0.0);
  int id = timers.setInterval(NativeTimerHandler::create([] {}), 10);
  EXPECT_GT(id, 0);
  EXPECT_EQ(timers.lastScheduledTimeoutMs(), 10.0);
  timers.clearInterval(id);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(timers.activeTimerCount(), 0u);
}

TEST(DomContracts, IntervalRepeatsUntilCleared) {
  RefPtr<Document> doc = Document::createHTML();
  doc->eventLoop().setVirtualTime(true);
  DOMTimerManager& timers = doc->timers();
  int runs = 0;
  int id = 0;
  id = timers.setInterval(NativeTimerHandler::create([&] {
                            if (++runs == 3) timers.clearInterval(id);
                          }),
                          5);
  doc->eventLoop().runUntilIdle(10);
  EXPECT_EQ(runs, 3);
  EXPECT_EQ(timers.activeTimerCount(), 0u);
}

TEST(DomContracts, DocumentIsAnExecutionContext) {
  RefPtr<Document> file = Document::createHTML(url::URL::parse(std::string_view("file:///tmp/a.html")));
  RefPtr<Document> other = Document::createHTML(url::URL::parse(std::string_view("file:///var/b.html")));
  ExecutionContext& a = *file;
  EXPECT_EQ(a.storageKey(), std::string("file://"));
  EXPECT_EQ(static_cast<ExecutionContext&>(*other).storageKey(), std::string("file://"));
  EXPECT_TRUE(a.isWindowContext());
  EXPECT_TRUE(a.responsibleDocument() == file.get());
  RefPtr<Document> web = Document::createHTML(url::URL::parse(std::string_view("https://example.com/x")));
  EXPECT_EQ(static_cast<ExecutionContext&>(*web).origin(), std::string("https://example.com"));
  EXPECT_EQ(static_cast<ExecutionContext&>(*web).storageKey(), std::string("https://example.com"));
  EXPECT_TRUE(static_cast<ExecutionContext&>(*web).isSecureContext());

  // Tasks posted in the document's TaskGroup are dropped when it is cancelled.
  bool ran = false;
  a.eventLoop().postTask(TaskSource::DOMManipulation, [&] { ran = true; }, &a.taskGroup());
  a.taskGroup().cancelAll();
  a.eventLoop().runReadyTasks();
  EXPECT_FALSE(ran);
}

TEST(DomContracts, DocumentCountersAndCurrentScript) {
  RefPtr<Document> doc = Document::createHTML();
  EXPECT_EQ(doc->scriptBlockingStyleSheetCount(), 0);
  doc->addScriptBlockingStyleSheet();
  bool released = false;
  doc->whenScriptBlockingStyleSheetsLoaded([&] { released = true; });
  EXPECT_FALSE(released);
  doc->removeScriptBlockingStyleSheet();
  EXPECT_TRUE(released);
  doc->addRenderBlockingResource();
  EXPECT_EQ(doc->renderBlockingResourceCount(), 1);
  EXPECT_EQ(doc->scriptBlockingStyleSheetCount(), 0);
  doc->removeRenderBlockingResource();
  EXPECT_EQ(doc->renderBlockingResourceCount(), 0);
  doc->incrementIgnoreDestructiveWritesCounter();
  EXPECT_EQ(doc->ignoreDestructiveWritesCounter(), 1u);
  doc->decrementIgnoreDestructiveWritesCounter();
  doc->incrementThrowOnDynamicMarkupInsertionCounter();
  EXPECT_EQ(doc->throwOnDynamicMarkupInsertionCounter(), 1u);
  RefPtr<Element> script = make(*doc, "script");
  doc->setCurrentScript(script.get());
  EXPECT_TRUE(doc->currentScript() == script.get());
  doc->setCurrentScript(nullptr);
  ExceptionState es;
  EXPECT_TRUE(doc->createEvent("CustomEvent", es) != nullptr);
  EXPECT_TRUE(doc->createEvent("NoSuchEvent", es) == nullptr);
  EXPECT_TRUE(es.hadException());
}

TEST(DomContracts, AbortSignalTimeoutUsesContextTimers) {
  RefPtr<Document> doc = Document::createHTML();
  doc->eventLoop().setVirtualTime(true);
  RefPtr<AbortSignal> signal = AbortSignal::timeout(*doc, 50);
  int aborts = 0;
  signal->addAlgorithm([&] { ++aborts; });
  RefPtr<AbortSignal> any = AbortSignal::any(*doc, {signal});
  EXPECT_FALSE(signal->aborted());
  doc->eventLoop().runUntilIdle(1);
  EXPECT_TRUE(signal->aborted());
  EXPECT_TRUE(any->aborted());
  EXPECT_EQ(aborts, 1);
  EXPECT_TRUE(signal->reason().isEmpty());  // no JS: the bindings make the TimeoutError
  EXPECT_TRUE(signal->defaultReasonCode() == DOMExceptionCode::TimeoutError);
  ExceptionState es;
  signal->throwIfAborted(es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::TimeoutError);
  RefPtr<AbortSignal> already = AbortSignal::abort(*doc, JSValueSlot());
  EXPECT_TRUE(already->aborted());
  EXPECT_TRUE(already->defaultReasonCode() == DOMExceptionCode::AbortError);
}

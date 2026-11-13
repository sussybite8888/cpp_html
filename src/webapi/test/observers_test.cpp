// IntersectionObserver and ResizeObserver over real layout: geometry through the mapper, thresholds, scroll containers,
// explicit roots, the depth-limited resize loop (docs/design/webapi.md §1.1; Resize Observer §3.4; Intersection
// Observer §3.2). Expected numbers marked "Chrome" come from tests/probes/webapi-observers-perf/io.js.
#include <cmath>
#include <string>
#include <vector>

#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/style_engine.h"
#include "webapi/observers/observers.h"

using namespace web;
using namespace web::webapi;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  explicit Page(const std::string& body, int width = 300, int height = 200) {
    html::registerHTMLElements();
    const std::string markup = "<!doctype html><html><meta charset=utf-8><style>html,body{margin:0}body{font:16px/20px Helvetica}</style><body>" + body;
    const std::u16string wide(markup.begin(), markup.end());
    doc = html::parseHTMLString(String(StringView(wide)), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({layout::LayoutUnit(width), layout::LayoutUnit(height)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  void relayout() {
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
    view->layout();
  }
  void setStyle(const char* id, const char* value) {
    ExceptionState es;
    el(id).setAttribute(AtomicString("style"), String(value), es);
    relayout();
  }
  void tasks() { doc->eventLoop().runReadyTasks(); }
};

class IOCallback final : public IntersectionObserverCallback {
 public:
  void call(const std::vector<RefPtr<IntersectionObserverEntry>>& list, IntersectionObserver&) override {
    ++calls;
    for (const auto& e : list) entries.push_back(e);
  }
  int calls = 0;
  std::vector<RefPtr<IntersectionObserverEntry>> entries;
};

class ROCallback final : public ResizeObserverCallback {
 public:
  void call(const std::vector<RefPtr<ResizeObserverEntry>>& list, ResizeObserver& observer) override {
    ++calls;
    for (const auto& e : list) {
      sizes.push_back({e->contentBoxSize()[0]->inlineSize(), e->contentBoxSize()[0]->blockSize()});
      targets.push_back(e->target());
    }
    if (onCall) onCall(observer);
  }
  int calls = 0;
  std::vector<std::pair<double, double>> sizes;
  std::vector<dom::Element*> targets;
  std::function<void(ResizeObserver&)> onCall;
};

RefPtr<IntersectionObserver> makeIO(Page& page, RefPtr<IOCallback> cb, IntersectionObserverInit init = {}) {
  ExceptionState es;
  RefPtr<IntersectionObserver> o = IntersectionObserver::create(*page.doc, std::move(cb), init, es);
  EXPECT_FALSE(es.hadException());
  return o;
}

void update(Page& page, double t = 5) {
  IntersectionObserverController::of(*page.doc).updateObservations(*page.doc, t);
  page.tasks();
}

}  // namespace

TEST(IntersectionObserver, MarginParsing) {
  using M = IntersectionObserver::Margin;
  std::optional<M> m = IntersectionObserver::parseMargin("1px 2% 3px");
  ASSERT_TRUE(m.has_value());
  EXPECT_EQ(m->serialize(), String("1px 2% 3px 2%"));  // three values: top, horizontal, bottom
  EXPECT_EQ(IntersectionObserver::parseMargin("  -4px ")->serialize(), String("-4px -4px -4px -4px"));
  EXPECT_EQ(IntersectionObserver::parseMargin("1px 2px")->serialize(), String("1px 2px 1px 2px"));
  EXPECT_EQ(IntersectionObserver::parseMargin("1px 2px 3px 4px")->serialize(), String("1px 2px 3px 4px"));
  EXPECT_FALSE(IntersectionObserver::parseMargin("10").has_value());   // a length needs its unit
  EXPECT_FALSE(IntersectionObserver::parseMargin("0").has_value());    // not even zero (Chrome)
  EXPECT_FALSE(IntersectionObserver::parseMargin("1em").has_value());
  EXPECT_FALSE(IntersectionObserver::parseMargin("").has_value());
  bool tooMany = false;
  EXPECT_FALSE(IntersectionObserver::parseMargin("1px 2px 3px 4px 5px", &tooMany).has_value());
  EXPECT_TRUE(tooMany);
  gfx::DoubleRect grown = IntersectionObserver::parseMargin("10% 5px")->applyTo(gfx::DoubleRect(0, 0, 200, 100));
  EXPECT_NEAR(grown.y, -10, 1e-9);
  EXPECT_NEAR(grown.height, 120, 1e-9);
  EXPECT_NEAR(grown.x, -5, 1e-9);
  EXPECT_NEAR(grown.width, 210, 1e-9);
}

TEST(IntersectionObserver, ConstructorValidation) {
  Page page("<div id=a></div>");
  auto cb = makeRef<IOCallback>();
  {
    ExceptionState es;
    IntersectionObserverInit init;
    init.threshold = ThresholdValue(std::vector<double>{1, 0.5, 0});
    RefPtr<IntersectionObserver> o = IntersectionObserver::create(*page.doc, cb, init, es);
    ASSERT_TRUE(o);
    EXPECT_TRUE(o->thresholds() == (std::vector<double>{0, 0.5, 1}));  // sorted
    EXPECT_EQ(o->rootMargin(), String("0px 0px 0px 0px"));
  }
  {
    ExceptionState es;
    IntersectionObserverInit init;
    init.threshold = ThresholdValue(1.5);
    EXPECT_FALSE(IntersectionObserver::create(*page.doc, cb, init, es));
    EXPECT_TRUE(es.kind() == ExceptionState::Kind::RangeError);
  }
  {
    ExceptionState es;
    IntersectionObserverInit init;
    init.rootMargin = "bad";
    EXPECT_FALSE(IntersectionObserver::create(*page.doc, cb, init, es));
    EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  }
  {
    ExceptionState es;
    IntersectionObserverInit init;
    init.trackVisibility = true;
    EXPECT_FALSE(IntersectionObserver::create(*page.doc, cb, init, es));
    EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError);
    ExceptionState ok;
    init.delay = 100;
    EXPECT_TRUE(IntersectionObserver::create(*page.doc, cb, init, ok) != nullptr);
  }
}

TEST(IntersectionObserver, ViewportIntersectionAndThresholds) {
  Page page("<div id=above style='height:100px'></div><div id=a style='height:100px;width:50px'></div>"
            "<div id=tall style='height:1000px'></div><div id=far style='height:50px'></div><div id=z style='height:0'></div>",
            300, 150);
  auto cb = makeRef<IOCallback>();
  IntersectionObserverInit init;
  init.threshold = ThresholdValue(std::vector<double>{0, 0.5, 1});
  RefPtr<IntersectionObserver> o = makeIO(page, cb, init);
  o->observe(page.el("a"));
  o->observe(page.el("far"));
  o->observe(page.el("z"));
  update(page);
  // First update: every target is reported once (threshold index differs from the initial -1).
  ASSERT_EQ(cb->entries.size(), 3u);
  const auto find = [&](const char* id) -> IntersectionObserverEntry* {
    for (auto& e : cb->entries)
      if (e->target() == &page.el(id)) return e.get();
    return nullptr;
  };
  IntersectionObserverEntry* a = find("a");
  ASSERT_TRUE(a);
  EXPECT_TRUE(a->isIntersecting());
  EXPECT_NEAR(a->intersectionRatio(), 0.5, 1e-9);  // y 100..200 in a 150px viewport
  EXPECT_NEAR(a->boundingClientRect()->y(), 100, 1e-9);
  EXPECT_NEAR(a->intersectionRect()->height(), 50, 1e-9);
  EXPECT_NEAR(a->rootBounds()->width(), 300, 1e-9);
  EXPECT_NEAR(a->rootBounds()->height(), 150, 1e-9);
  EXPECT_NEAR(a->time(), 5, 1e-9);
  IntersectionObserverEntry* far = find("far");
  EXPECT_FALSE(far->isIntersecting());
  EXPECT_NEAR(far->intersectionRatio(), 0, 1e-9);
  EXPECT_NEAR(far->intersectionRect()->width(), 0, 1e-9);  // not intersecting: a zero rect
  EXPECT_NEAR(far->boundingClientRect()->y(), 1200, 1e-9);
  // A zero-area target touching the root counts (edge-inclusive), with ratio 1: z is at y=1250, outside.
  EXPECT_FALSE(find("z")->isIntersecting());
  // Nothing changed: no entry. Scrolling the viewport so that `a` is fully visible crosses 0.5 and 1.
  cb->entries.clear();
  update(page);
  EXPECT_TRUE(cb->entries.empty());
  page.view->viewportScroller().setScrollOffset({0, 60}, layout::ScrollType::Programmatic);
  update(page);
  ASSERT_EQ(cb->entries.size(), 1u);
  EXPECT_NEAR(cb->entries[0]->intersectionRatio(), 1, 1e-9);
  EXPECT_NEAR(cb->entries[0]->boundingClientRect()->y(), 40, 1e-9);  // client coordinates follow the scroll
  // takeRecords() drains the queue without running the callback.
  page.view->viewportScroller().setScrollOffset({0, 0}, layout::ScrollType::Programmatic);
  IntersectionObserverController::of(*page.doc).updateObservations(*page.doc, 9);
  EXPECT_EQ(o->takeRecords().size(), 1u);
  page.tasks();
  EXPECT_EQ(cb->entries.size(), 1u);
}

TEST(IntersectionObserver, EdgesCountAndZeroAreaTargets) {
  Page page("<div style='height:100px'></div><div id=edge style='height:30px'></div><div id=line style='height:0'></div>", 300, 100);
  auto cb = makeRef<IOCallback>();
  RefPtr<IntersectionObserver> o = makeIO(page, cb);
  o->observe(page.el("edge"));  // y 100..130 touches the viewport's bottom edge
  o->observe(page.el("line"));  // y 130
  update(page);
  ASSERT_EQ(cb->entries.size(), 2u);
  for (auto& e : cb->entries) {
    if (e->target() == &page.el("edge")) {
      EXPECT_TRUE(e->isIntersecting());  // edge-adjacent counts (§3.2.9 step 2.4)
      EXPECT_NEAR(e->intersectionRatio(), 0, 1e-9);
    } else {
      EXPECT_FALSE(e->isIntersecting());
    }
  }
  page.setStyle("line", "height:0;margin-top:-30px");  // moves the line onto the edge: a zero-area target is "fully" intersecting
  cb->entries.clear();
  update(page);
  ASSERT_EQ(cb->entries.size(), 1u);
  EXPECT_TRUE(cb->entries[0]->isIntersecting());
  EXPECT_NEAR(cb->entries[0]->intersectionRatio(), 1, 1e-9);
}

TEST(IntersectionObserver, ScrollContainersClipAndExplicitRootsUseTheirPaddingBox) {
  // Chrome: a1 in a 220px-high scroller with padding 7 and border 3 (tests/probes/webapi-observers-perf/io.html).
  Page page("<div id=s style='overflow:auto;height:100px;width:200px;border:3px solid;padding:7px;margin:10px 0 0 15px'>"
            "<div id=in style='height:60px'></div><div id=out style='height:60px;margin-top:100px'></div></div>",
            400, 300);
  auto cb = makeRef<IOCallback>();
  RefPtr<IntersectionObserver> implicitRoot = makeIO(page, cb);
  implicitRoot->observe(page.el("in"));
  implicitRoot->observe(page.el("out"));
  auto cb2 = makeRef<IOCallback>();
  IntersectionObserverInit init;
  init.root = RefPtr<dom::Element>(&page.el("s"));
  init.rootMargin = "10px";
  RefPtr<IntersectionObserver> explicitRoot = makeIO(page, cb2, init);
  explicitRoot->observe(page.el("in"));
  explicitRoot->observe(page.el("out"));
  update(page);
  ASSERT_EQ(cb->entries.size(), 2u);
  // `out` (y 190..250 inside the box) is in the viewport but clipped by the scroller: not intersecting.
  for (auto& e : cb->entries)
    if (e->target() == &page.el("out")) EXPECT_FALSE(e->isIntersecting());
    else EXPECT_TRUE(e->isIntersecting());
  ASSERT_EQ(cb2->entries.size(), 2u);
  const IntersectionObserverEntry* in = cb2->entries[0]->target() == &page.el("in") ? cb2->entries[0].get() : cb2->entries[1].get();
  // Root bounds: the scroller's padding box (x 15+3, y 10+3, 214x114) grown by the 10px margin.
  EXPECT_NEAR(in->rootBounds()->x(), 8, 1e-9);
  EXPECT_NEAR(in->rootBounds()->y(), 3, 1e-9);
  EXPECT_NEAR(in->rootBounds()->width(), 234, 1e-9);
  EXPECT_NEAR(in->rootBounds()->height(), 134, 1e-9);
  EXPECT_TRUE(in->isIntersecting());
  // Scrolling the scroller brings `out` in and takes `in` out; the viewport observer sees the same clipping.
  cb->entries.clear();
  cb2->entries.clear();
  page.el("s").layoutObject();  // (the scroller is a box)
  static_cast<layout::LayoutBox*>(page.el("s").layoutObject())->scrollableArea()->setScrollOffset({0, 160}, layout::ScrollType::Programmatic);
  update(page);
  bool outNowIntersecting = false;
  for (auto& e : cb->entries)
    if (e->target() == &page.el("out")) outNowIntersecting = e->isIntersecting();
  EXPECT_TRUE(outNowIntersecting);
  EXPECT_EQ(cb2->entries.size(), 2u);
}

TEST(IntersectionObserver, NoBoxAndUnobserve) {
  Page page("<div id=gone style='display:none'></div><div id=a style='height:20px'></div>");
  auto cb = makeRef<IOCallback>();
  RefPtr<IntersectionObserver> o = makeIO(page, cb);
  o->observe(page.el("gone"));
  o->observe(page.el("a"));
  o->observe(page.el("a"));  // observing twice changes nothing
  update(page);
  ASSERT_EQ(cb->entries.size(), 2u);
  for (auto& e : cb->entries)
    if (e->target() == &page.el("gone")) {
      EXPECT_FALSE(e->isIntersecting());
      EXPECT_NEAR(e->boundingClientRect()->width(), 0, 1e-9);
      EXPECT_NEAR(e->rootBounds()->width(), 0, 1e-9);  // Chrome: a zero root rect for a target without a box
    }
  cb->entries.clear();
  o->unobserve(page.el("a"));
  page.setStyle("gone", "height:30px");  // now displayed: reported as intersecting
  update(page);
  ASSERT_EQ(cb->entries.size(), 1u);
  EXPECT_TRUE(cb->entries[0]->isIntersecting());
  o->disconnect();
  EXPECT_FALSE(IntersectionObserverController::of(*page.doc).needsUpdate());
  page.setStyle("gone", "display:none");
  cb->entries.clear();
  update(page);
  EXPECT_TRUE(cb->entries.empty());
}

TEST(ResizeObserver, ReportsChangesAndSkipsZeroSizedTargets) {
  Page page("<div id=box style='width:30px;height:20px;padding:4px 5px;border:1px solid'></div><div id=zero style='width:0;height:0'></div>"
            "<div id=hidden style='display:none'></div>");
  auto cb = makeRef<ROCallback>();
  ExceptionState es;
  RefPtr<ResizeObserver> o = ResizeObserver::create(*page.doc, cb, es);
  ResizeObserverOptions content;
  ResizeObserverOptions border;
  border.box = ResizeObserverBoxOptions::BorderBox;
  o->observe(page.el("box"), content);
  o->observe(page.el("zero"), content);
  o->observe(page.el("hidden"), content);
  ResizeObserverController& ro = ResizeObserverController::of(*page.doc);
  ro.gatherActiveObservationsAtDepth(0);
  EXPECT_TRUE(ro.hasActiveObservations());
  EXPECT_FALSE(ro.hasSkippedObservations());
  EXPECT_EQ(ro.broadcastActiveObservations(), 4u);  // document > html > body > div: three ancestors, one more counted
  ASSERT_EQ(cb->calls, 1);
  ASSERT_EQ(cb->targets.size(), 1u);  // zero-sized and display: none targets start at their last reported size (0x0)
  EXPECT_TRUE(cb->targets[0] == &page.el("box"));
  EXPECT_NEAR(cb->sizes[0].first, 30, 1e-9);
  EXPECT_NEAR(cb->sizes[0].second, 20, 1e-9);
  ro.gatherActiveObservationsAtDepth(2);
  EXPECT_FALSE(ro.hasActiveObservations());
  // The entry carries all three boxes and the content rect relative to the padding box.
  RefPtr<ResizeObserverEntry> captured;
  struct Capture final : ResizeObserverCallback {
    RefPtr<ResizeObserverEntry>* out;
    explicit Capture(RefPtr<ResizeObserverEntry>* o) : out(o) {}
    void call(const std::vector<RefPtr<ResizeObserverEntry>>& entries, ResizeObserver&) override { *out = entries.at(0); }
  };
  RefPtr<ResizeObserver> second = ResizeObserver::create(*page.doc, makeRef<Capture>(&captured), es);
  second->observe(page.el("box"), border);
  ro.gatherActiveObservationsAtDepth(0);
  ro.broadcastActiveObservations();
  ASSERT_TRUE(captured);
  EXPECT_NEAR(captured->contentRect()->x(), 5, 1e-9);
  EXPECT_NEAR(captured->contentRect()->y(), 4, 1e-9);
  EXPECT_NEAR(captured->contentRect()->width(), 30, 1e-9);
  EXPECT_NEAR(captured->borderBoxSize()[0]->inlineSize(), 42, 1e-9);
  EXPECT_NEAR(captured->borderBoxSize()[0]->blockSize(), 30, 1e-9);
  EXPECT_NEAR(captured->contentBoxSize()[0]->inlineSize(), 30, 1e-9);
  EXPECT_NEAR(captured->devicePixelContentBoxSize()[0]->inlineSize(), 30, 1e-9);
  // Resizing the target reports again; observing again with the same box changes nothing, another box starts over.
  page.setStyle("box", "width:50px;height:20px;padding:4px 5px;border:1px solid");
  ro.gatherActiveObservationsAtDepth(0);
  EXPECT_TRUE(ro.hasActiveObservations());
  ro.broadcastActiveObservations();
  EXPECT_NEAR(cb->sizes.back().first, 50, 1e-9);
  o->observe(page.el("box"), content);
  ro.gatherActiveObservationsAtDepth(0);
  EXPECT_FALSE(ro.hasActiveObservations());
  o->observe(page.el("box"), border);
  ro.gatherActiveObservationsAtDepth(0);
  EXPECT_TRUE(ro.hasActiveObservations());
}

// Resize Observer §3.4: a callback that resizes a target shallower than the ones just reported is skipped, and the loop
// ends with the error notification (Chrome's text).
TEST(ResizeObserver, DepthLimitedLoop) {
  Page page("<div id=outer style='width:100px;height:50px'><div id=inner style='width:40px;height:20px'></div></div>");
  auto cb = makeRef<ROCallback>();
  ExceptionState es;
  RefPtr<ResizeObserver> o = ResizeObserver::create(*page.doc, cb, es);
  ResizeObserverOptions content;
  o->observe(page.el("outer"), content);
  o->observe(page.el("inner"), content);
  int round = 0;
  cb->onCall = [&](ResizeObserver&) {
    ++round;
    // Each round resizes the shallower target only: the inner one is deeper, so it is reported again at once; the outer
    // one is shallower than what was just reported and ends up skipped.
    page.setStyle("outer", ("width:" + std::to_string(100 + round * 10) + "px;height:50px").c_str());
  };
  ResizeObserverController& ro = ResizeObserverController::of(*page.doc);
  ro.gatherActiveObservationsAtDepth(0);
  ASSERT_TRUE(ro.hasActiveObservations());
  size_t depth = 0;
  int iterations = 0;
  while (ro.hasActiveObservations() && iterations++ < 10) {
    depth = ro.broadcastActiveObservations();
    ro.gatherActiveObservationsAtDepth(depth);
  }
  EXPECT_EQ(round, 1);
  EXPECT_FALSE(ro.hasActiveObservations());
  EXPECT_TRUE(ro.hasSkippedObservations());  // the outer target changed but is not deeper than the last depth
  std::vector<std::string> errors;
  struct Listener final : dom::EventListener {
    std::vector<std::string>* out;
    explicit Listener(std::vector<std::string>* o) : out(o) {}
    void handleEvent(dom::EventTarget&, dom::Event&) override {}
  };
  EXPECT_EQ(std::string(ResizeObserverController::loopLimitErrorMessage()), std::string("ResizeObserver loop completed with undelivered notifications."));
  ro.deliverLoopLimitError();
  EXPECT_FALSE(ro.hasSkippedObservations());
}

TEST(ResizeObserver, ObserversOutliveTheirTargetsAndDocuments) {
  RefPtr<ResizeObserver> o;
  RefPtr<IntersectionObserver> io;
  {
    Page page("<div id=a style='height:10px'></div>");
    ExceptionState es;
    o = ResizeObserver::create(*page.doc, makeRef<ROCallback>(), es);
    o->observe(page.el("a"), ResizeObserverOptions());
    io = makeIO(page, makeRef<IOCallback>());
    io->observe(page.el("a"));
  }
  // The targets keep their document alive; disconnecting afterwards must not touch freed controllers.
  o->disconnect();
  io->disconnect();
  o = nullptr;
  io = nullptr;
}

// browser-scrolling tests (docs/design/browser.md §7): Chrome's smooth-scroll curve, CSS Scroll Snap 1 position choice and
// re-snapping, CSS Scroll Anchoring 1 (selection, adjustment, suppression triggers), scroll and scrollend events, the
// fragment helper, wheel and keyboard scrolling with chaining and overscroll-behavior, and robustness. JS-level tests are
// in tests/bindings/scroll.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/json.h"
#include "browser/engine.h"
#include "browser/headless.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/page.h"
#include "browser/rendering.h"
#include "browser/scroll/scroll_anchor.h"
#include "browser/scroll/scroll_animation.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/scroll/scroll_snap.h"
#include "browser/scroll/scroll_util.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "framework/test.h"
#include "js/realm.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

#if CPP_HTML_HAVE_BINDINGS
#include "bindings/bindings.h"
#endif

using namespace web;
using namespace web::browser;

namespace {

url::URL blankURL() { return url::URL::parse(std::string_view("about:blank")); }

void runUntil(Page& page, const std::function<bool()>& done, int maxSteps = 200000) {
  EventLoop& loop = page.eventLoop();
  for (int i = 0; i < maxSteps && !done(); ++i) {
    if (loop.runOneTask()) continue;
    if (!loop.hasPendingWork() && page.isNetworkIdle()) return;
    loop.waitForWork(0.05);
  }
}

// n rendering opportunities (virtual time jumps to each).
void runFrames(Page& page, int n) {
  for (int i = 0; i < n; ++i) {
    const uint64_t before = page.renderingScheduler().frameCount();
    page.mainFrame().scheduleRenderingUpdate();
    runUntil(page, [&] { return page.renderingScheduler().frameCount() > before; });
  }
}

struct Doc {
  Page page;
  explicit Doc(const std::string& html, int w = 300, int h = 300, bool freeze = false) : page(settings(w, h, freeze), nullptr) {
    page.loadHTML(String::fromUtf8(html), blankURL());
    runUntil(page, [&] { return page.isLoadComplete(); });
    runFrames(page, 2);
  }
  static PageSettings settings(int w, int h, bool freeze) {
    PageSettings s;
    s.viewportWidth = w;
    s.viewportHeight = h;
    s.freezeAnimations = freeze;
    return s;
  }
  dom::Document& document() { return *page.mainFrame().document(); }
  dom::Element* byId(const char* id) { return document().getElementById(AtomicString(id)); }
  ScrollManager& manager() { return page.scrollManager(); }
  layout::ScrollableArea& viewport() {
    page.mainFrame().updateStyleAndLayout();
    return page.mainFrame().layoutView().viewportScroller();
  }
  layout::ScrollableArea& area(const char* id) {
    page.mainFrame().updateStyleAndLayout();
    dom::Element* e = byId(id);
    layout::ScrollableArea* a = e ? scroll::areaOf(*e) : nullptr;
    EXPECT_TRUE(a != nullptr) << id;
    static layout::ScrollableArea* dummy = nullptr;
    return a ? *a : *dummy;
  }
  void setStyle(const char* id, const char* css) {
    byId(id)->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString(css));
  }
  void setAttr(const char* id, const char* name, const char* value) {
    byId(id)->setAttribute(dom::QualifiedName::attribute(AtomicString(name)), AtomicString(value));
  }
};

// Counts of the events a target receives.
struct Counter {
  int scroll = 0, scrollend = 0;
  std::vector<std::string> order;
  void attach(dom::EventTarget& t) {
    t.addEventListener(AtomicString("scroll"), makeRef<dom::NativeEventListener>([this](dom::Event&) { ++scroll; order.push_back("scroll"); }));
    t.addEventListener(AtomicString("scrollend"), makeRef<dom::NativeEventListener>([this](dom::Event&) { ++scrollend; order.push_back("scrollend"); }));
  }
};

const char* kTall = "<!doctype html><style>html,body{margin:0}</style><div style='height:3000px;width:100px'></div>";

}  // namespace

// --- smooth scroll curve ----------------------------------------------------------------------------------------------------

TEST(ScrollAnimation, DurationsFollowChromesBehaviours) {
  EXPECT_NEAR(scrollSegmentDurationMs(100, DurationBehavior::DeltaBased), 10 * kScrollFrameMs, 1e-6);  // sqrt(100) frames
  EXPECT_NEAR(scrollSegmentDurationMs(1e7, DurationBehavior::DeltaBased), 1500, 1e-6);                 // capped at 1.5 s
  EXPECT_NEAR(scrollSegmentDurationMs(0, DurationBehavior::DeltaBased), 0, 1e-6);
  EXPECT_NEAR(scrollSegmentDurationMs(5000, DurationBehavior::Constant), 9 * kScrollFrameMs, 1e-6);
  EXPECT_NEAR(scrollSegmentDurationMs(60, DurationBehavior::InverseDelta), 12 * kScrollFrameMs, 1e-6);   // short: longest
  EXPECT_NEAR(scrollSegmentDurationMs(1000, DurationBehavior::InverseDelta), 6 * kScrollFrameMs, 1e-6);  // long: shortest
  EXPECT_NEAR(scrollSegmentDurationMs(300, DurationBehavior::InverseDelta), 9 * kScrollFrameMs, 1e-6);
  EXPECT_NEAR(scrollSegmentDurationMs(NAN, DurationBehavior::DeltaBased), 0, 1e-6);  // hostile input is a no-op distance
}

TEST(ScrollAnimation, EaseInOutBezier) {
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, 0), 0, 1e-9);
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, 1), 1, 1e-9);
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, 0.5), 0.5, 1e-4);
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, 0.25), 0.1291, 5e-3);  // CSS ease-in-out
  double last = -1;
  for (int i = 0; i <= 100; ++i) {
    const double v = cubicBezierValue(0.42, 0, 0.58, 1, i / 100.0);
    EXPECT_TRUE(v >= last - 1e-12);
    last = v;
  }
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, -3), 0, 1e-12);  // clamped
  EXPECT_NEAR(cubicBezierValue(0.42, 0, 0.58, 1, 7), 1, 1e-12);
  EXPECT_NEAR(cubicBezierSlope(0.42, 0, 0.58, 1, 0.5), 1.724, 0.01);
  EXPECT_NEAR(cubicBezierSlope(0.42, 0, 0.58, 1, 0.0), 0.0, 1e-6);
}

TEST(ScrollAnimation, SegmentValues) {
  ScrollOffsetAnimation a(gfx::Point(0, 0), gfx::Point(0, 1000), 100, DurationBehavior::DeltaBased);
  EXPECT_EQ(a.valueAt(50).y, 0.f);  // before the start
  EXPECT_NEAR(a.valueAt(100 + a.durationMs() / 2).y, 1000 * cubicBezierValue(0.4, 0, 0, 1, 0.5), 1.0);  // front-loaded, unlike ease-in-out
  EXPECT_TRUE(a.valueAt(100 + a.durationMs() / 2).y > 700);
  EXPECT_EQ(a.valueAt(100 + a.durationMs()).y, 1000.f);
  EXPECT_TRUE(a.finishedAt(100 + a.durationMs()));
  EXPECT_FALSE(a.finishedAt(100 + a.durationMs() - 1));
  float last = 0;
  for (double t = 100; t < 100 + a.durationMs(); t += 7) {
    EXPECT_TRUE(a.valueAt(t).y >= last);
    last = a.valueAt(t).y;
  }
  ScrollOffsetAnimation zero(gfx::Point(5, 5), gfx::Point(5, 5), 0, DurationBehavior::DeltaBased);
  EXPECT_TRUE(zero.finishedAt(0));
  EXPECT_EQ(zero.valueAt(0).x, 5.f);
}

TEST(ScrollAnimation, RetargetKeepsTheSpeed) {
  ScrollOffsetAnimation moving(gfx::Point(0, 0), gfx::Point(0, 2000), 0, DurationBehavior::DeltaBased);
  const double mid = moving.durationMs() / 2;
  const float at = moving.valueAt(mid).y;
  moving.retarget(mid, gfx::Point(0, 3000));  // same direction: starts at speed
  ScrollOffsetAnimation fresh(gfx::Point(0, at), gfx::Point(0, 3000), mid, DurationBehavior::DeltaBased);
  EXPECT_EQ(moving.start().y, at);
  EXPECT_TRUE(moving.valueAt(mid + 20).y > fresh.valueAt(mid + 20).y);
  EXPECT_EQ(moving.valueAt(mid + moving.durationMs()).y, 3000.f);
  moving.retarget(mid + 10, gfx::Point(0, 0));  // the other way: no inherited speed, the curve starts from rest
  EXPECT_EQ(moving.target().y, 0.f);
}

// --- snap position choice -----------------------------------------------------------------------------------------------------

namespace {
SnapContainer columnOfPages(int count, bool mandatory) {
  SnapContainer c;
  c.snapY = true;
  c.mandatory = mandatory;
  c.portWidth = c.portHeight = 300;
  c.maxOffset = gfx::Point(0, 300.f * (count - 1));
  for (int i = 0; i < count; ++i) {
    SnapArea a;
    a.x0 = 0;
    a.x1 = 300;
    a.y0 = 300.0 * i;
    a.y1 = 300.0 * (i + 1);
    a.alignY = scroll::Edge::Min;
    c.areas.push_back(a);
  }
  return c;
}
SnapRequest endAt(float y) {
  SnapRequest r;
  r.start = gfx::Point(0, 0);
  r.end = gfx::Point(0, y);
  return r;
}
}  // namespace

TEST(ScrollSnap, EndPositionChoosesTheClosest) {
  SnapContainer c = columnOfPages(4, true);
  auto at = [&](float y) { return findSnapPosition(c, endAt(y)); };
  EXPECT_EQ(at(140)->offset.y, 0.f);
  EXPECT_EQ(at(160)->offset.y, 300.f);
  EXPECT_EQ(at(700)->offset.y, 600.f);
  EXPECT_EQ(at(5000)->offset.y, 900.f);  // beyond the range: the last position
  EXPECT_TRUE(at(160)->snappedY);
  EXPECT_FALSE(at(160)->snappedX);
  EXPECT_EQ(at(160)->offset.x, 0.f);
  EXPECT_FALSE(findSnapPosition(SnapContainer(), endAt(10)).has_value());  // inactive container
}

TEST(ScrollSnap, ProximityOnlySnapsWhenNear) {
  SnapContainer c = columnOfPages(4, false);
  EXPECT_EQ(findSnapPosition(c, endAt(80))->offset.y, 0.f);  // within a third of the snapport (100)
  EXPECT_FALSE(findSnapPosition(c, endAt(140)).has_value());  // 140 from the nearest: stays where the scroll ended
  EXPECT_EQ(findSnapPosition(c, endAt(380))->offset.y, 300.f);
  EXPECT_FALSE(findSnapPosition(c, endAt(450)).has_value());
}

TEST(ScrollSnap, DirectionalStrategies) {
  SnapContainer c = columnOfPages(4, true);
  SnapRequest key;
  key.kind = SnapRequest::Kind::Direction;
  key.start = gfx::Point(0, 0);
  key.end = gfx::Point(0, 40);  // a line down: the next snap position, not the closest one
  EXPECT_EQ(findSnapPosition(c, key)->offset.y, 300.f);
  key.start = gfx::Point(0, 300);
  key.end = gfx::Point(0, 260);
  EXPECT_EQ(findSnapPosition(c, key)->offset.y, 0.f);
  key.start = key.end = gfx::Point(0, 300);  // no direction: nothing to choose
  EXPECT_FALSE(findSnapPosition(c, key).has_value());

  SnapRequest wheel;
  wheel.kind = SnapRequest::Kind::EndAndDirection;
  wheel.start = gfx::Point(0, 300);
  wheel.end = gfx::Point(0, 330);  // closest to the end among the positions past the start: 600, never 300 again
  EXPECT_EQ(findSnapPosition(c, wheel)->offset.y, 600.f);
  wheel.start = gfx::Point(0, 900);
  wheel.end = gfx::Point(0, 940);  // already at the last one: no position in that direction
  EXPECT_FALSE(findSnapPosition(c, wheel).has_value());
}

TEST(ScrollSnap, StopAlwaysCannotBeSkipped) {
  SnapContainer c = columnOfPages(4, true);
  c.areas[1].stopAlways = true;
  SnapRequest wheel;
  wheel.kind = SnapRequest::Kind::EndAndDirection;
  wheel.start = gfx::Point(0, 0);
  wheel.end = gfx::Point(0, 880);  // would end at 900, but the second page stops it
  EXPECT_EQ(findSnapPosition(c, wheel)->offset.y, 300.f);
  wheel.start = gfx::Point(0, 300);  // from the stop itself it can move on
  EXPECT_EQ(findSnapPosition(c, wheel)->offset.y, 900.f);
  // A programmatic scroll (end position) is not limited by stops.
  EXPECT_EQ(findSnapPosition(c, endAt(880))->offset.y, 900.f);
}

TEST(ScrollSnap, CoveringAreasSnapOverARange) {
  SnapContainer c;
  c.snapY = true;
  c.mandatory = true;
  c.portWidth = c.portHeight = 300;
  c.maxOffset = gfx::Point(0, 1300);
  SnapArea tall;  // 1000px tall: the snapport is covered for offsets 0..700
  tall.x1 = 300;
  tall.y0 = 0;
  tall.y1 = 1000;
  tall.alignY = scroll::Edge::Min;
  SnapArea next = tall;
  next.y0 = 1000;
  next.y1 = 1300;
  c.areas = {tall, next};
  EXPECT_EQ(findSnapPosition(c, endAt(400))->offset.y, 400.f);  // inside the covering range: stays
  EXPECT_EQ(findSnapPosition(c, endAt(720))->offset.y, 700.f);  // the range end is closer than the next area
  EXPECT_EQ(findSnapPosition(c, endAt(900))->offset.y, 1000.f);
}

TEST(ScrollSnap, AlignmentsAndScrollPadding) {
  SnapContainer c;
  c.snapX = true;
  c.mandatory = true;
  c.portWidth = 300;
  c.portHeight = 100;
  c.padLeft = 20;
  c.padRight = 40;
  c.maxOffset = gfx::Point(1000, 0);
  SnapArea a;
  a.x0 = 400;
  a.x1 = 500;  // 100 wide
  a.y1 = 100;
  c.areas = {a};
  SnapRequest r;
  r.end = gfx::Point(0, 0);
  a.alignX = scroll::Edge::Min;
  c.areas[0] = a;
  EXPECT_EQ(findSnapPosition(c, r)->offset.x, 380.f);  // left edge at the padded snapport's left (20)
  c.areas[0].alignX = scroll::Edge::Max;
  EXPECT_EQ(findSnapPosition(c, r)->offset.x, 500.f - 260.f);  // right edge at 300 - 40
  c.areas[0].alignX = scroll::Edge::Center;
  EXPECT_EQ(findSnapPosition(c, r)->offset.x, 450.f - 140.f);  // centre of [20, 260]
  c.areas[0].alignX = scroll::Edge::None;
  EXPECT_FALSE(findSnapPosition(c, r).has_value());
}

// --- snap containers from layout ----------------------------------------------------------------------------------------------

namespace {
const char* kSnapPage =
    "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:scroll;scroll-snap-type:y mandatory}"
    "#s div{height:300px;scroll-snap-align:start}</style>"
    "<div id=s><div id=a></div><div id=b></div><div id=c></div></div>";
}

TEST(ScrollSnapLayout, ProgrammaticScrollsLandOnSnapPositions) {
  Doc d(kSnapPage);
  layout::ScrollableArea& s = d.area("s");
  d.manager().scrollTo(s, gfx::Point(0, 140), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 0.f);
  d.manager().scrollTo(s, gfx::Point(0, 160), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 300.f);
  d.manager().scrollBy(s, gfx::Point(0, 100), ScrollBehavior::Instant);  // only the positions past 300 count: 600
  EXPECT_EQ(s.scrollOffset().y, 600.f);
  d.manager().scrollTo(s, gfx::Point(0, 9999), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 600.f);
  ASSERT_TRUE(s.snapData() != nullptr);  // published for others
  EXPECT_EQ(s.snapData()->areas.size(), 3u);
}

TEST(ScrollSnapLayout, ScrollPaddingAndMarginMoveThePositions) {
  Doc d(
      "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:scroll;scroll-snap-type:y mandatory}"
      "#s div{height:200px;scroll-snap-align:start}</style><div id=s><div id=a></div><div id=b></div><div id=c></div></div>");
  layout::ScrollableArea& s = d.area("s");
  d.setStyle("s", "scroll-padding-top:50px");
  d.setStyle("b", "scroll-margin-top:10px");
  d.page.mainFrame().updateStyleAndLayout();
  d.manager().scrollTo(s, gfx::Point(0, 160), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 140.f);  // b starts at 200, grown by its 10px margin, against the 50px padding: 200 - 10 - 50
  d.setStyle("s", "scroll-padding-top:10%");  // percentages are of the scrollport
  d.page.mainFrame().updateStyleAndLayout();
  d.manager().scrollTo(s, gfx::Point(0, 170), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 160.f);
}

TEST(ScrollSnapLayout, InitialSnapAndResnapAfterLayoutKeepTheSnappedElement) {
  Doc d(kSnapPage);
  layout::ScrollableArea& s = d.area("s");
  d.manager().scrollTo(s, gfx::Point(0, 300), ScrollBehavior::Instant);
  EXPECT_EQ(s.scrollOffset().y, 300.f);
  d.setStyle("a", "height:100px");  // b now starts at 100: the scroller follows it
  runFrames(d.page, 3);
  EXPECT_EQ(s.scrollOffset().y, 100.f);
  d.setStyle("a", "height:500px");
  runFrames(d.page, 3);
  EXPECT_EQ(s.scrollOffset().y, 500.f);
}

TEST(ScrollSnapLayout, InitialLayoutSnapsAContainerThatStartsOffPosition) {
  Doc d(
      "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:scroll;scroll-snap-type:y mandatory}"
      "#s div{height:300px;scroll-snap-align:start}</style><div id=s><div style='margin-top:120px'></div><div></div></div>");
  // The first area starts at 120 and is the only one near the origin: Chrome snaps the container to it at the first layout.
  EXPECT_EQ(d.area("s").scrollOffset().y, 120.f);
}

TEST(ScrollSnapLayout, ViewportSnapsByTheRootElementsType) {
  Doc d(
      "<!doctype html><style>html{scroll-snap-type:y mandatory} body{margin:0} section{height:300px;scroll-snap-align:start}"
      "</style><section></section><section></section><section></section>");
  layout::ScrollableArea& v = d.viewport();
  d.manager().scrollTo(v, gfx::Point(0, 200), ScrollBehavior::Instant);
  EXPECT_EQ(v.scrollOffset().y, 300.f);
  // body's own scroll-snap-type does not apply to the viewport.
  Doc e(
      "<!doctype html><style>body{margin:0;scroll-snap-type:y mandatory} section{height:300px;scroll-snap-align:start}"
      "</style><section></section><section></section>");
  e.manager().scrollTo(e.viewport(), gfx::Point(0, 200), ScrollBehavior::Instant);
  EXPECT_EQ(e.viewport().scrollOffset().y, 200.f);
}

TEST(ScrollSnapLayout, NestedContainersOwnTheirAreas) {
  Doc d(
      "<!doctype html><style>html,body{margin:0} #o{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}"
      "#i{height:300px;overflow:auto;scroll-snap-type:y mandatory;scroll-snap-align:start} .p{height:200px;scroll-snap-align:start}"
      "</style><div id=o><div id=i><div class=p></div><div class=p></div><div class=p></div></div><div style='height:300px'></div></div>");
  layout::ScrollableArea& i = d.area("i");
  d.manager().scrollTo(i, gfx::Point(0, 130), ScrollBehavior::Instant);
  EXPECT_EQ(i.scrollOffset().y, 200.f);  // the inner container snaps to its own areas
  layout::ScrollableArea& o = d.area("o");
  d.manager().scrollTo(o, gfx::Point(0, 160), ScrollBehavior::Instant);
  EXPECT_EQ(o.scrollOffset().y, 0.f);  // the outer one has one area (#i), at 0
}

// --- smooth scrolling ---------------------------------------------------------------------------------------------------------

namespace {
const char* kSmooth = "<!doctype html><style>html{scroll-behavior:smooth} html,body{margin:0}</style><div style='height:3000px'></div>";
}

TEST(ScrollSmooth, ScrollBehaviorSmoothAnimatesOverFrames) {
  Doc d(kSmooth);
  layout::ScrollableArea& v = d.viewport();
  Counter events;
  events.attach(d.document());
  d.manager().scrollTo(v, gfx::Point(0, 1000), ScrollBehavior::Auto);  // auto: html's scroll-behavior
  EXPECT_EQ(v.scrollOffset().y, 0.f);                                  // nothing moves synchronously
  EXPECT_TRUE(d.manager().isAnimating(v));
  std::vector<float> seen;
  for (int i = 0; i < 60 && d.manager().isAnimating(v); ++i) {
    runFrames(d.page, 1);
    seen.push_back(v.scrollOffset().y);
  }
  runFrames(d.page, 2);  // scrollend follows the last frame of the animation by one
  EXPECT_EQ(v.scrollOffset().y, 1000.f);
  EXPECT_FALSE(d.manager().isAnimating(v));
  ASSERT_TRUE(seen.size() > 15u);
  EXPECT_TRUE(seen.size() < 45u);  // sqrt(1000) = 31.6 frames
  for (size_t i = 1; i < seen.size(); ++i) EXPECT_TRUE(seen[i] >= seen[i - 1]);
  EXPECT_TRUE(seen[0] < 100);  // eases in
  EXPECT_TRUE(events.scroll > 10);
  EXPECT_EQ(events.scrollend, 1);
  EXPECT_EQ(events.order.back(), std::string("scrollend"));
}

TEST(ScrollSmooth, ExplicitBehaviourOverridesTheProperty) {
  Doc d(kSmooth);
  layout::ScrollableArea& v = d.viewport();
  d.manager().scrollTo(v, gfx::Point(0, 400), ScrollBehavior::Instant);
  EXPECT_EQ(v.scrollOffset().y, 400.f);
  Doc e(kTall);  // scroll-behavior auto -> instant, smooth asked for explicitly
  e.manager().scrollTo(e.viewport(), gfx::Point(0, 400), ScrollBehavior::Smooth);
  EXPECT_EQ(e.viewport().scrollOffset().y, 0.f);
  EXPECT_TRUE(e.manager().isAnimating(e.viewport()));
}

TEST(ScrollSmooth, FrozenAnimationsScrollAtOnce) {
  Doc d(kSmooth, 300, 300, true);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 1000), ScrollBehavior::Smooth);
  EXPECT_EQ(d.viewport().scrollOffset().y, 1000.f);
}

TEST(ScrollSmooth, InstantScrollInterruptsAndRetargetsContinue) {
  Doc d(kSmooth);
  layout::ScrollableArea& v = d.viewport();
  Counter events;
  events.attach(d.document());
  d.manager().scrollTo(v, gfx::Point(0, 1000), ScrollBehavior::Smooth);
  runFrames(d.page, 8);
  const float partway = v.scrollOffset().y;
  EXPECT_TRUE(partway > 0 && partway < 1000);
  d.manager().scrollTo(v, gfx::Point(0, 2000), ScrollBehavior::Smooth);  // retarget: keeps going
  runFrames(d.page, 4);
  EXPECT_TRUE(v.scrollOffset().y > partway);
  d.manager().scrollTo(v, gfx::Point(0, 50), ScrollBehavior::Instant);  // interrupts
  EXPECT_FALSE(d.manager().isAnimating(v));
  EXPECT_EQ(v.scrollOffset().y, 50.f);
  runFrames(d.page, 4);
  EXPECT_EQ(v.scrollOffset().y, 50.f);
  EXPECT_EQ(events.scrollend, 1);
}

TEST(ScrollSmooth, ElementsAnimateByTheirOwnScrollBehavior) {
  Doc d(
      "<!doctype html><style>html,body{margin:0}</style><div id=s style='width:100px;height:100px;overflow:auto;scroll-behavior:smooth'>"
      "<div style='height:1000px'></div></div>");
  layout::ScrollableArea& s = d.area("s");
  d.manager().scrollTo(s, gfx::Point(0, 500), ScrollBehavior::Auto);
  EXPECT_EQ(s.scrollOffset().y, 0.f);
  runFrames(d.page, 40);
  EXPECT_EQ(s.scrollOffset().y, 500.f);
}

TEST(ScrollSmooth, ScrollerRemovedWhileAnimatingIsDropped) {
  Doc d(
      "<!doctype html><style>html,body{margin:0}</style><div id=s style='width:100px;height:100px;overflow:auto;scroll-behavior:smooth'>"
      "<div style='height:1000px'></div></div>");
  d.manager().scrollTo(d.area("s"), gfx::Point(0, 500), ScrollBehavior::Auto);
  runFrames(d.page, 3);
  d.byId("s")->remove();
  runFrames(d.page, 5);  // must neither crash nor keep asking for frames
  EXPECT_FALSE(d.manager().hasPendingWork());
}

// --- events -------------------------------------------------------------------------------------------------------------------

TEST(ScrollEvents, OnePerTargetPerFrameAndViewportBubbles) {
  Doc d(
      "<!doctype html><style>html,body{margin:0}</style><div id=s style='width:100px;height:100px;overflow:auto'>"
      "<div style='height:1000px'></div></div><div style='height:3000px'></div>");
  Counter onDocument, onWindow, onElement;
  onDocument.attach(d.document());
  onWindow.attach(d.page.mainFrame().window());
  onElement.attach(*d.byId("s"));
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 10), ScrollBehavior::Instant);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 20), ScrollBehavior::Instant);  // same frame: one event
  d.manager().scrollTo(d.area("s"), gfx::Point(0, 30), ScrollBehavior::Instant);
  EXPECT_EQ(onDocument.scroll, 0);  // events wait for the rendering update
  runFrames(d.page, 2);
  EXPECT_EQ(onDocument.scroll, 1);
  EXPECT_EQ(onWindow.scroll, 1);  // the viewport's event bubbles from the document
  EXPECT_EQ(onElement.scroll, 1);
  EXPECT_EQ(onDocument.scrollend, 1);
  EXPECT_EQ(onWindow.scrollend, 1);
  EXPECT_EQ(onElement.scrollend, 1);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 20), ScrollBehavior::Instant);  // no change, no event
  runFrames(d.page, 2);
  EXPECT_EQ(onDocument.scroll, 1);
}

TEST(ScrollEvents, ElementEventsDoNotBubble) {
  Doc d(
      "<!doctype html><style>html,body{margin:0}</style><div id=s style='width:100px;height:100px;overflow:auto'>"
      "<div style='height:1000px'></div></div>");
  Counter onDocument;
  onDocument.attach(d.document());
  d.manager().scrollTo(d.area("s"), gfx::Point(0, 30), ScrollBehavior::Instant);
  runFrames(d.page, 2);
  EXPECT_EQ(onDocument.scroll, 0);
  EXPECT_EQ(onDocument.scrollend, 0);
}

// --- anchoring ----------------------------------------------------------------------------------------------------------------

namespace {
std::string blocks(int n) {
  std::string s = "<!doctype html><style>html,body{margin:0} .k{height:100px}</style><div id=top></div>";
  for (int i = 0; i < n; ++i) s += "<div class=k id=k" + std::to_string(i) + "></div>";
  return s;
}
}  // namespace

TEST(ScrollAnchoring, ContentInsertedAboveTheAnchorMovesTheScroller) {
  Doc d(blocks(30));
  layout::ScrollableArea& v = d.viewport();
  d.manager().scrollTo(v, gfx::Point(0, 500), ScrollBehavior::Instant);
  d.setStyle("top", "height:100px");
  runFrames(d.page, 3);
  EXPECT_EQ(v.scrollOffset().y, 600.f);
  d.setStyle("top", "height:30px");  // and removing keeps the anchor in place the other way
  runFrames(d.page, 3);
  EXPECT_EQ(v.scrollOffset().y, 530.f);
}

TEST(ScrollAnchoring, LayoutHooksAdjustAtOnce) {
  Doc d(blocks(30));
  layout::ScrollableArea& v = d.viewport();
  d.manager().scrollTo(v, gfx::Point(0, 500), ScrollBehavior::Instant);
  d.setStyle("top", "height:100px");
  d.manager().willLayout(d.page.mainFrame());
  d.page.mainFrame().updateStyleAndLayout();
  d.manager().didLayout(d.page.mainFrame());
  EXPECT_EQ(v.scrollOffset().y, 600.f);
}

TEST(ScrollAnchoring, NoAnchoringAtTheScrollOrigin) {
  Doc d(blocks(30));
  d.setStyle("top", "height:100px");
  runFrames(d.page, 3);
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
}

TEST(ScrollAnchoring, OverflowAnchorNoneExcludesSubtrees) {
  Doc d(blocks(30));
  d.setAttr("k5", "style", "overflow-anchor:none");  // the first candidate is excluded: the next block anchors instead
  runFrames(d.page, 2);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 500), ScrollBehavior::Instant);
  d.setStyle("top", "height:100px");
  runFrames(d.page, 3);
  EXPECT_EQ(d.viewport().scrollOffset().y, 600.f);

  Doc e(blocks(30));
  e.page.mainFrame().document()->documentElement()->setAttribute(dom::QualifiedName::attribute(AtomicString("style")),
                                                                  AtomicString("overflow-anchor:none"));
  runFrames(e.page, 2);
  e.manager().scrollTo(e.viewport(), gfx::Point(0, 500), ScrollBehavior::Instant);
  e.setStyle("top", "height:100px");
  runFrames(e.page, 3);
  EXPECT_EQ(e.viewport().scrollOffset().y, 500.f);  // nothing may anchor
}

TEST(ScrollAnchoring, SuppressionTriggersCancelTheAdjustment) {
  Doc d(blocks(30));
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 500), ScrollBehavior::Instant);
  // A change of the anchor's own size or offset properties is a trigger (§2.3): the shift is the page's doing.
  d.setAttr("k5", "style", "margin-top:7px");
  d.setStyle("top", "height:100px");
  runFrames(d.page, 3);
  EXPECT_EQ(d.viewport().scrollOffset().y, 500.f);
  // Afterwards a new anchor works again.
  d.setStyle("top", "height:150px");
  runFrames(d.page, 3);
  EXPECT_EQ(d.viewport().scrollOffset().y, 550.f);

  Doc e(blocks(30));
  e.manager().scrollTo(e.viewport(), gfx::Point(0, 500), ScrollBehavior::Instant);
  e.page.mainFrame().document()->body()->setAttribute(dom::QualifiedName::attribute(AtomicString("style")),
                                                      AtomicString("padding-top:40px"));  // an ancestor of the anchor
  runFrames(e.page, 3);
  EXPECT_EQ(e.viewport().scrollOffset().y, 500.f);
}

TEST(ScrollAnchoring, ElementScrollersAnchorToo) {
  Doc d(
      "<!doctype html><style>html,body{margin:0} #s{width:200px;height:200px;overflow:auto} .k{height:100px}</style>"
      "<div id=s><div id=top></div><div class=k></div><div class=k></div><div class=k></div><div class=k></div>"
      "<div class=k></div><div class=k></div></div>");
  layout::ScrollableArea& s = d.area("s");
  d.manager().scrollTo(s, gfx::Point(0, 250), ScrollBehavior::Instant);
  d.setStyle("top", "height:60px");
  runFrames(d.page, 3);
  EXPECT_EQ(s.scrollOffset().y, 310.f);
}

TEST(ScrollAnchoring, AnchorLeavingTheDocumentIsForgotten) {
  Doc d(blocks(30));
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 500), ScrollBehavior::Instant);
  d.byId("k5")->remove();  // the anchor itself goes: the others shift up, the scroller stays (no crash, no jump)
  runFrames(d.page, 3);
  EXPECT_EQ(d.viewport().scrollOffset().y, 500.f);
}

// --- fragment and scrollIntoView ----------------------------------------------------------------------------------------------

TEST(ScrollFragment, ScrollsTheIndicatedElementToTheStart) {
  Doc d(blocks(30) + "<style>#k20{scroll-margin-top:30px} #k22{display:none}</style>");
  d.manager().scrollToFragment(d.document(), d.byId("k10"));
  EXPECT_EQ(d.viewport().scrollOffset().y, 1000.f);
  d.manager().scrollToFragment(d.document(), nullptr);  // "top"
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
  d.manager().scrollToFragment(d.document(), d.byId("k20"));
  EXPECT_EQ(d.viewport().scrollOffset().y, 1970.f);
  d.manager().scrollToFragment(d.document(), d.byId("k22"));  // no box: nothing happens
  EXPECT_EQ(d.viewport().scrollOffset().y, 1970.f);
}

TEST(ScrollFragment, SmoothWhenTheDocumentAsks) {
  Doc d(
      "<!doctype html><style>html{scroll-behavior:smooth} html,body{margin:0} .k{height:100px}</style><div class=k></div>"
      "<div class=k></div><div class=k></div><div class=k></div><div class=k></div><div class=k></div><div class=k></div>"
      "<div class=k></div><div class=k></div><div class=k></div><div class=k></div><div class=k id=t></div><div class=k></div>"
      "<div class=k></div><div class=k></div><div class=k></div>");
  d.manager().scrollToFragment(d.document(), d.byId("t"), ScrollBehavior::Auto);
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
  runFrames(d.page, 40);
  EXPECT_EQ(d.viewport().scrollOffset().y, 1100.f);
}

TEST(ScrollIntoViewTest, RootScrollPaddingAndMargin) {
  Doc d(blocks(30) + "<style>html{scroll-padding-top:40px;scroll-padding-bottom:20px} #k5{scroll-margin-top:10px}</style>");
  ScrollIntoViewOptions options;
  options.behavior = ScrollBehavior::Instant;
  options.block = ScrollLogicalPosition::Start;
  d.manager().scrollIntoView(*d.byId("k5"), options);
  EXPECT_EQ(d.viewport().scrollOffset().y, 450.f);  // 500 - 10 (margin) - 40 (the root's scroll-padding applies to the viewport)
  options.block = ScrollLogicalPosition::End;
  d.manager().scrollIntoView(*d.byId("k9"), options);
  EXPECT_EQ(d.viewport().scrollOffset().y, 900 + 100 - (300 - 20) + 0.f);  // bottom edge against the padded bottom
  options.block = ScrollLogicalPosition::Center;
  d.manager().scrollIntoView(*d.byId("k12"), options);
  EXPECT_EQ(d.viewport().scrollOffset().y, 1250 - (40 + 280) / 2 + 0.f);
  options.block = ScrollLogicalPosition::Nearest;  // already in view: nothing
  const float before = d.viewport().scrollOffset().y;
  d.manager().scrollIntoView(*d.byId("k12"), options);
  EXPECT_EQ(d.viewport().scrollOffset().y, before);
}

TEST(ScrollIntoViewTest, NestedScrollersAreAllScrolled) {
  Doc d(
      "<!doctype html><style>html,body{margin:0} #o{width:200px;height:200px;overflow:auto} #i{width:150px;height:150px;overflow:auto;"
      "margin-top:300px} .k{height:100px}</style><div id=o><div id=i><div class=k></div><div class=k></div><div class=k></div>"
      "<div class=k id=t></div></div><div style='height:400px'></div></div>");
  ScrollIntoViewOptions options;
  options.behavior = ScrollBehavior::Instant;
  options.block = ScrollLogicalPosition::Start;
  d.manager().scrollIntoView(*d.byId("t"), options);
  EXPECT_EQ(d.area("i").scrollOffset().y, 250.f);  // clamped: 300 of content in a 150px box
  EXPECT_EQ(d.area("o").scrollOffset().y, 350.f);  // #t sits 50px below the top of #i once that is scrolled to its end
}

// --- wheel and keyboard -------------------------------------------------------------------------------------------------------

namespace {
const char* kNested =
    "<!doctype html><style>html,body{margin:0} #in{margin-top:50px;width:200px;height:150px;overflow:auto} .k{height:100px}"
    "</style><div id=in><div style='height:600px'></div></div><div style='height:3000px'></div>";
}

TEST(ScrollWheel, TheInnermostScrollerTakesTheDeltaAndChainsAtItsEdge) {
  Doc d(kNested);
  ScrollManager& m = d.manager();
  EXPECT_TRUE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 100, true, 0));
  EXPECT_EQ(d.area("in").scrollOffset().y, 100.f);
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
  EXPECT_TRUE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 1000, true, 0));
  EXPECT_EQ(d.area("in").scrollOffset().y, 450.f);  // its end
  EXPECT_TRUE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 80, true, 0));  // now the page moves
  EXPECT_EQ(d.viewport().scrollOffset().y, 80.f);
  EXPECT_TRUE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, -30, true, 0));  // and up chains back to the inner one? no: it can move up
  EXPECT_EQ(d.area("in").scrollOffset().y, 420.f);
  EXPECT_FALSE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 0, true, 0));
  EXPECT_FALSE(m.scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), NAN, 5, true, 0));
}

TEST(ScrollWheel, OverscrollBehaviorStopsChaining) {
  Doc d(kNested);
  d.setStyle("in", "overscroll-behavior:contain");
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 1000, true, 0);
  EXPECT_EQ(d.area("in").scrollOffset().y, 450.f);
  EXPECT_FALSE(d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 80, true, 0));
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
  // The horizontal axis has nothing to scroll in the inner box and contain does not matter for a box that cannot scroll it.
  d.setStyle("in", "overscroll-behavior-y:auto;overscroll-behavior-x:none");
  EXPECT_TRUE(d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 80, true, 0));
  EXPECT_EQ(d.viewport().scrollOffset().y, 80.f);
}

TEST(ScrollWheel, HiddenOverflowIsNotUserScrollable) {
  Doc d(kNested);
  d.setStyle("in", "overflow:hidden");
  EXPECT_TRUE(d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 100, true, 0));
  EXPECT_EQ(d.area("in").scrollOffset().y, 0.f);
  EXPECT_EQ(d.viewport().scrollOffset().y, 100.f);
  // The script can still scroll it.
  d.manager().scrollTo(d.area("in"), gfx::Point(0, 40), ScrollBehavior::Instant);
  EXPECT_EQ(d.area("in").scrollOffset().y, 40.f);
}

TEST(ScrollWheel, LinesAre40pxAndShiftDoesNotRotateTheWheel) {
  Doc d("<!doctype html><style>html,body{margin:0}</style><div style='width:3000px;height:3000px'></div>");
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(5, 5), 3, 0, false, 0);  // 3 lines to the right
  EXPECT_EQ(d.viewport().scrollOffset().x, 0.f);                                     // animated: not yet
  runFrames(d.page, 30);
  EXPECT_EQ(d.viewport().scrollOffset().x, 120.f);
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(5, 5), 0, 50, true, kModifierShift);  // macOS rotates before the page
  EXPECT_EQ(d.viewport().scrollOffset().y, 50.f);
  EXPECT_EQ(d.viewport().scrollOffset().x, 120.f);
}

TEST(ScrollWheel, PreciseDeltasApplyAtOnceUnlessTheContainerSnaps) {
  Doc d(kNested);
  Counter events;
  events.attach(*d.byId("in"));
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 100, true, 0);
  EXPECT_EQ(d.area("in").scrollOffset().y, 100.f);  // Chrome: a pixel wheel delta moves at once ...
  runFrames(d.page, 2);
  EXPECT_EQ(events.scroll, 1);
  EXPECT_EQ(events.scrollend, 1);  // ... with scrollend in the same rendering update
  EXPECT_EQ(events.order[0], std::string("scroll"));

  Doc e(kSnapPage);
  layout::ScrollableArea& s = e.area("s");
  Counter snapped;
  snapped.attach(*e.byId("s"));
  e.manager().scrollByWheel(e.page.mainFrame(), gfx::Point(20, 20), 0, 190, true, 0);
  EXPECT_EQ(s.scrollOffset().y, 0.f);  // a snapping container animates to the position the wheel is heading for
  runFrames(e.page, 40);
  EXPECT_EQ(s.scrollOffset().y, 300.f);
  EXPECT_EQ(snapped.scrollend, 1);
}

TEST(ScrollKeys, ArrowsAndPagesAnimateByChromesAmounts) {
  Doc d(kTall, 300, 400);
  layout::ScrollableArea& v = d.viewport();
  EXPECT_TRUE(d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::LineDown));
  runFrames(d.page, 30);
  EXPECT_EQ(v.scrollOffset().y, 40.f);
  d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::PageDown);
  runFrames(d.page, 30);
  EXPECT_EQ(v.scrollOffset().y, 40.f + 360.f);  // a page less 40px of overlap (87.5% of 400 is less)
  d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::End);
  runFrames(d.page, 60);
  EXPECT_EQ(v.scrollOffset().y, 2600.f);
  EXPECT_FALSE(d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::LineDown));  // at the end: nothing to do
  d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::Home);
  runFrames(d.page, 60);
  EXPECT_EQ(v.scrollOffset().y, 0.f);
  EXPECT_FALSE(d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::LineRight));  // nothing horizontal
}

TEST(ScrollKeys, HeldKeysAccumulateAndSnapPerPosition) {
  Doc d(kTall, 300, 400);
  for (int i = 0; i < 3; ++i) d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::LineDown);
  runFrames(d.page, 40);
  EXPECT_EQ(d.viewport().scrollOffset().y, 120.f);
  Doc s(kSnapPage);
  s.manager().scrollForKey(s.page.mainFrame(), s.byId("a"), KeyScroll::LineDown);
  runFrames(s.page, 40);
  EXPECT_EQ(s.area("s").scrollOffset().y, 300.f);  // one line moved to the next snap position
  s.manager().scrollForKey(s.page.mainFrame(), s.byId("b"), KeyScroll::PageUp);
  runFrames(s.page, 40);
  EXPECT_EQ(s.area("s").scrollOffset().y, 0.f);
}

TEST(ScrollKeys, ChainsFromAFocusedElementToTheViewport) {
  Doc d(kNested);
  d.setStyle("in", "overscroll-behavior:auto");
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 100), 0, 1000, true, 0);  // inner at its end
  runFrames(d.page, 20);
  EXPECT_TRUE(d.manager().scrollForKey(d.page.mainFrame(), d.byId("in"), KeyScroll::LineDown));
  runFrames(d.page, 30);
  EXPECT_EQ(d.viewport().scrollOffset().y, 40.f);
}

// --- robustness ---------------------------------------------------------------------------------------------------------------

TEST(ScrollRobustness, HostileValuesAreHarmless) {
  Doc d(kTall);
  layout::ScrollableArea& v = d.viewport();
  ScrollManager& m = d.manager();
  m.scrollTo(v, gfx::Point(NAN, INFINITY), ScrollBehavior::Instant);
  EXPECT_EQ(v.scrollOffset().x, 0.f);
  m.scrollTo(v, gfx::Point(-1e30f, 1e30f), ScrollBehavior::Smooth);
  runFrames(d.page, 60);
  EXPECT_EQ(v.scrollOffset().y, 2700.f);
  m.scrollBy(v, gfx::Point(INFINITY, -INFINITY), ScrollBehavior::Smooth);
  runFrames(d.page, 60);
  m.tickAnimations(-5);
  m.tickAnimations(1e300);
  m.scrollByWheel(d.page.mainFrame(), gfx::Point(-100000, 1e9f), 1e300, -1e300, true, 0);
  m.scrollByWheel(d.page.mainFrame(), gfx::Point(NAN, NAN), 1, 1, false, 0xffffffff);
  EXPECT_TRUE(v.scrollOffset().y >= 0);
}

TEST(ScrollRobustness, EmptyAndUnstyledDocuments) {
  Doc d("");
  layout::ScrollableArea& v = d.viewport();
  d.manager().scrollTo(v, gfx::Point(10, 10), ScrollBehavior::Smooth);
  d.manager().scrollIntoView(*d.document().documentElement(), ScrollIntoViewOptions());
  d.manager().scrollToFragment(d.document(), nullptr);
  EXPECT_FALSE(d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::PageDown));
  EXPECT_FALSE(d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(1, 1), 0, 50, true, 0));
  runFrames(d.page, 3);
}

TEST(ScrollRobustness, ManySnapAreasStayFast) {
  std::string html =
      "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:auto;scroll-snap-type:y proximity}"
      "#s div{height:30px;scroll-snap-align:center}</style><div id=s>";
  for (int i = 0; i < 2000; ++i) html += "<div></div>";
  html += "</div>";
  Doc d(html);
  d.manager().scrollTo(d.area("s"), gfx::Point(0, 12345), ScrollBehavior::Instant);
  const float y = d.area("s").scrollOffset().y;
  EXPECT_TRUE(y > 12000 && y < 12500);
  EXPECT_EQ(std::fmod(y + 150 - 15, 30.f), 0.f);  // snapped: an area centre at the snapport's centre
}

TEST(ScrollRobustness, DocumentReplacedWhileScrollingAndAnimating) {
  Doc d(kSmooth);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 1000), ScrollBehavior::Smooth);
  runFrames(d.page, 3);
  d.page.loadHTML(String::fromUtf8(kTall), blankURL());
  runUntil(d.page, [&] { return d.page.isLoadComplete(); });
  runFrames(d.page, 5);
  d.manager().scrollTo(d.viewport(), gfx::Point(0, 100), ScrollBehavior::Instant);
  EXPECT_EQ(d.viewport().scrollOffset().y, 100.f);
}

namespace {
struct Rng {
  uint64_t s;
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t below(uint32_t n) { return next() % n; }
  float value() {
    switch (below(10)) {
      case 0: return NAN;
      case 1: return INFINITY;
      case 2: return -1e30f;
      case 3: return 1e30f;
      case 4: return 0;
      default: return static_cast<float>(static_cast<int>(below(4000)) - 500);
    }
  }
};
}  // namespace

// Random scrolling, snapping, anchoring and DOM mutations on nested scrollers: nothing may crash or hang, whatever the order.
TEST(ScrollRobustness, RandomOperations) {
  const char* styles[] = {"display:none", "display:block", "overflow:hidden", "overflow:auto", "overflow:scroll", "height:20px", "height:900px",
                          "scroll-snap-type:y mandatory", "scroll-snap-type:both proximity", "scroll-snap-type:none", "scroll-snap-align:start",
                          "scroll-snap-align:center end", "scroll-snap-stop:always", "scroll-padding:30px", "scroll-margin:15px", "position:fixed",
                          "position:absolute", "position:sticky;top:0", "overflow-anchor:none", "overscroll-behavior:contain", "scroll-behavior:smooth",
                          "direction:rtl", "writing-mode:vertical-rl", "transform:translateY(40px)", "margin-top:70px", "width:0;height:0", ""};
  const char* ids[] = {"a", "b", "c", "d"};
  const uint64_t seeds = getenv("SCROLL_FUZZ_SEEDS") ? std::strtoull(getenv("SCROLL_FUZZ_SEEDS"), nullptr, 10) : 300;
  for (uint64_t seed = 1; seed <= seeds; ++seed) {
    Rng rng{seed * 0x9E3779B97F4A7C15ull};
    Doc d(
        "<!doctype html><style>html,body{margin:0} .s{width:200px;height:150px;overflow:auto} .i{height:300px;width:400px;scroll-snap-align:start}"
        "</style><div id=a class=s><div class=i id=a1></div><div class=i></div><div id=b class=s style='height:100px'><div class=i id=b1></div>"
        "<div class=i></div><div id=c class=s><div class=i></div><div class=i id=c1></div></div></div></div><div id=d class=s>"
        "<div class=i></div><div class=i></div></div><div style='height:2500px;width:2000px'></div>",
        320, 240);
    for (int step = 0; step < 40; ++step) {
      dom::Element* e = d.byId(ids[rng.below(4)]);
      switch (rng.below(10)) {
        case 0: {
          d.page.mainFrame().updateStyleAndLayout();
          layout::ScrollableArea* a = e ? scroll::areaOf(*e) : nullptr;
          if (!a) a = &d.viewport();
          d.manager().scrollTo(*a, gfx::Point(rng.value(), rng.value()), rng.below(2) ? ScrollBehavior::Smooth : ScrollBehavior::Instant);
          break;
        }
        case 1: {
          d.page.mainFrame().updateStyleAndLayout();
          layout::ScrollableArea* a = e ? scroll::areaOf(*e) : nullptr;
          if (!a) a = &d.viewport();
          d.manager().scrollBy(*a, gfx::Point(rng.value(), rng.value()), ScrollBehavior::Auto);
          break;
        }
        case 2:
          if (e) {
            ScrollIntoViewOptions o;
            o.behavior = rng.below(2) ? ScrollBehavior::Smooth : ScrollBehavior::Auto;
            o.block = static_cast<ScrollLogicalPosition>(rng.below(4));
            o.inlinePosition = static_cast<ScrollLogicalPosition>(rng.below(4));
            d.manager().scrollIntoView(*e, o);
          }
          break;
        case 3:
          d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(rng.value(), rng.value()), rng.value(), rng.value(), rng.below(2), rng.next());
          break;
        case 4: d.manager().scrollForKey(d.page.mainFrame(), e, static_cast<KeyScroll>(rng.below(8))); break;
        case 5:
        case 6:
          if (e) e->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString(styles[rng.below(std::size(styles))]));
          break;
        case 7:
          if (e && rng.below(4) == 0) {
            e->remove();
          }
          break;
        case 8: d.manager().applySnap(d.viewport()); break;
        case 9: runFrames(d.page, 1 + rng.below(4)); break;
      }
    }
    runFrames(d.page, 3);
  }
}

// --- Chrome probes ------------------------------------------------------------------------------------------------------------

namespace {

void useBindings() {
#if CPP_HTML_HAVE_BINDINGS
  initializeEngine();
  web::bindings::initialize();
#endif
}

std::string probeDir() { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/browser-scrolling/"; }

constexpr bool kHaveBindings =
#if CPP_HTML_HAVE_BINDINGS
    true;
#else
    false;
#endif

// Runs tests/probes/browser-scrolling/<name>.js on <name>.html in the engine and returns its result next to Chrome's. False
// only in a build without scripting.
bool runProbePair(const char* name, JsonValue& chrome, JsonValue& ours) {
  if (!kHaveBindings) return false;
  useBindings();
  std::optional<std::string> reference = readTextFile(probeDir() + name + ".chrome.json");
  EXPECT_TRUE(reference.has_value()) << name;
  if (!reference) return false;
  std::optional<JsonValue> parsed = JsonValue::parse(*reference);
  EXPECT_TRUE(parsed.has_value()) << name;
  if (!parsed) return false;
  chrome = *parsed;
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string error;
  EXPECT_TRUE(r.load(probeDir() + name + ".html", &error)) << error;
  js::Realm* realm = r.page().mainFrame().realm();
  EXPECT_TRUE(realm && realm->isAlive());
  if (!realm || !realm->isAlive()) return false;
  std::optional<JsonValue> result = r.runProbe(probeDir() + name + ".js", &error);
  EXPECT_TRUE(result.has_value()) << error;
  if (!result) return false;
  ours = *result;
  return true;
}

std::vector<std::string> splitOn(const std::string& s, char sep) {
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); ++i) {
    if (i == s.size() || s[i] == sep) {
      if (i > start) parts.push_back(s.substr(start, i - start));
      start = i + 1;
    }
  }
  return parts;
}

}  // namespace

// Chrome 155's scrollY at every frame of window.scrollTo({behavior: "smooth"}) over 100 to 30000px: ours follows it within a
// pixel or two per frame (the curve is cubic-bezier(0.4, 0, 0, 1) for sqrt(distance) frames, at most 90) and ends within a frame.
TEST(ChromeProbes, SmoothScrollSamples) {
  JsonValue chrome, ours;
  if (!runProbePair("smooth", chrome, ours)) return;  // scripting unavailable in this build
  for (const char* key : {"d100", "d400", "d1500", "d10000", "d30000"}) {
    const JsonValue& c = chrome[key];
    const JsonValue& o = ours[key];
    ASSERT_TRUE(c.isObject() && o.isObject()) << key;
    const double distance = std::atof(key + 1);
    const std::vector<std::string> cs = splitOn(c["values"].asString(), ','), os = splitOn(o["values"].asString(), ',');
    ASSERT_TRUE(!os.empty()) << key;
    const size_t n = std::min(cs.size(), os.size());
    ASSERT_TRUE(n > 5) << key;
    for (size_t i = 0; i < n; ++i) {
      EXPECT_TRUE(std::fabs(std::atof(cs[i].c_str()) - std::atof(os[i].c_str())) <= std::max(2.0, distance * 0.002))
          << key << " frame " << i << ": chrome " << cs[i] << ", ours " << os[i];
    }
    EXPECT_TRUE(std::fabs(c["reachedAt"].asNumber() - o["reachedAt"].asNumber()) <= 17) << key;
    EXPECT_TRUE(std::fabs(c["firstMovedAt"].asNumber() - o["firstMovedAt"].asNumber()) <= 17) << key;
    EXPECT_TRUE(std::fabs(c["scrollendAt"].asNumber() - o["scrollendAt"].asNumber()) <= 34) << key;
    EXPECT_TRUE(std::abs(static_cast<int>(cs.size()) - static_cast<int>(os.size())) <= 2) << key;
  }
}

// When scroll and scrollend fire relative to the animation frames: the instant cases exactly, the smooth ones within a frame.
// Known differences: `scrollTop = x` on a scroll-behavior: smooth element animates in Chrome and is instant in the CSSOM View
// glue (layout-cssom-view-json), and the interrupted case depends on where a real timer falls between frames.
TEST(ChromeProbes, ScrollEventTiming) {
  JsonValue chrome, ours;
  if (!runProbePair("events", chrome, ours)) return;
  for (const char* key : {"instant", "instantTwiceInOneTask", "smoothNoop", "elementInstant"})
    EXPECT_EQ(chrome[key].asString(), ours[key].asString()) << key;
  for (const char* key : {"smooth100", "elementSmooth"}) {
    const std::vector<std::string> c = splitOn(chrome[key].asString(), ','), o = splitOn(ours[key].asString(), ',');  // "frame name"
    ASSERT_EQ(c.size(), o.size()) << key;
    for (size_t i = 0; i < c.size(); ++i) {
      EXPECT_EQ(c[i].substr(c[i].find(' ')), o[i].substr(o[i].find(' '))) << key;
      EXPECT_TRUE(std::abs(std::atoi(c[i].c_str()) - std::atoi(o[i].c_str())) <= 2) << key << " event " << i;
    }
  }
  const std::vector<std::string> c = splitOn(chrome["interruptedByInstant"].asString(), ','),
                                 o = splitOn(ours["interruptedByInstant"].asString(), ',');
  EXPECT_TRUE(std::abs(static_cast<int>(c.size()) - static_cast<int>(o.size())) <= 1);
  ASSERT_TRUE(!o.empty());
  EXPECT_TRUE(o.back().find("scrollend") != std::string::npos);
}

// scrollTop = x on a scroll-behavior: smooth element animates in Chrome (CSSOM View §6.4 scrolls with behavior auto); the glue
// of Element.scrollTop passes instant.
TEST(ChromeProbes, ScrollTopSetterFollowsScrollBehavior) {
  TEST_SKIP_UNTIL("layout-cssom-view-json");
  JsonValue chrome, ours;
  if (!runProbePair("events", chrome, ours)) return;
  EXPECT_EQ(chrome["scrollTopSetter"].asString(), ours["scrollTopSetter"].asString());
}

// Chrome 155 keyboard scrolling in a 600px-high window, from tests/probes/browser-scrolling/input.json: ArrowDown moves 40px,
// PageDown 560 (a page less 40), End goes to the end, each over about 9 frames of ease-in-out; ours driven through the
// ScrollManager (the key events themselves are the EventHandler's).
TEST(ChromeProbes, KeyboardScrollShapes) {
  JsonValue chrome;
  std::optional<std::string> reference = readTextFile(probeDir() + "input.chrome.json");
  ASSERT_TRUE(reference);
  chrome = *JsonValue::parse(*reference);
  ASSERT_TRUE(splitOn(chrome["moves"].asString(), ',').size() > 20);
  Doc d("<!doctype html><style>html,body{margin:0}</style><div style='height:8000px'></div>", 1280, 600);
  layout::ScrollableArea& v = d.viewport();
  auto run = [&](KeyScroll key, std::vector<float>& series) {
    series.clear();
    d.manager().scrollForKey(d.page.mainFrame(), nullptr, key);
    for (int i = 0; i < 14; ++i) {
      runFrames(d.page, 1);
      series.push_back(v.scrollOffset().y);
    }
  };
  std::vector<float> arrow, page, end;
  run(KeyScroll::LineDown, arrow);
  EXPECT_EQ(arrow.back(), 40.f);
  run(KeyScroll::PageDown, page);
  EXPECT_EQ(page.back(), 600.f);
  run(KeyScroll::End, end);
  EXPECT_EQ(end.back(), 7400.f);
  // The shape: the frame at which half of the distance is crossed, and the number of frames that still change the offset.
  auto framesToHalf = [](const std::vector<float>& s, float from, float to) {
    for (size_t i = 0; i < s.size(); ++i)
      if (s[i] - from >= (to - from) / 2) return static_cast<int>(i);
    return -1;
  };
  auto movingFrames = [](const std::vector<float>& s, float from) {
    int n = 0;
    float last = from;
    for (float y : s) {
      if (y != last) ++n;
      last = y;
    }
    return n;
  };
  // Chrome: PageDown from 40 -> 600 changed on 8 frames and crossed half on the 4th; End from 700 -> 7400 on 9 and the 4th.
  EXPECT_TRUE(std::abs(movingFrames(page, 40) - 8) <= 2) << movingFrames(page, 40);
  EXPECT_TRUE(std::abs(framesToHalf(page, 40, 600) - 3) <= 1) << framesToHalf(page, 40, 600);
  EXPECT_TRUE(std::abs(movingFrames(end, 600) - 9) <= 2) << movingFrames(end, 600);
  EXPECT_TRUE(std::abs(framesToHalf(end, 600, 7400) - 3) <= 1) << framesToHalf(end, 600, 7400);
}

// The offsets Chrome 155 reports after programmatic scrolls of snap containers and after anchoring (the probes' scenarios).
// scrollBy goes through the CSSOM View glue as an absolute scrollTo, which cannot snap in the direction of the delta (it is
// ScrollManager::scrollBy that does, tested below), so the scrollBy series differ until the glue calls it.
namespace {
void expectSameProbe(const char* name, const std::vector<std::string>& allowedKeys) {
  JsonValue chrome, ours;
  if (!runProbePair(name, chrome, ours)) return;
  size_t compared = 0;
  for (const auto& [key, value] : chrome.asObject()) {
    if (std::find(allowedKeys.begin(), allowedKeys.end(), key) != allowedKeys.end()) continue;
    EXPECT_EQ(value.serialize(0), ours[key].serialize(0)) << name << " " << key;
    ++compared;
  }
  EXPECT_TRUE(compared > 10);
}
}  // namespace

TEST(ChromeProbes, SnapPositions) {
  expectSameProbe("snap", {"pages y mandatory", "pages both mandatory", "stopAlways"});
  JsonValue chrome, ours;
  if (!runProbePair("snap", chrome, ours)) return;
  // The scrollTo half of the paged series is identical; only the scrollBy half is held back.
  for (const char* key : {"pages y mandatory", "pages both mandatory"}) {
    const std::vector<std::string> c = splitOn(chrome[key].asString(), ','), o = splitOn(ours[key].asString(), ',');
    ASSERT_EQ(c.size(), o.size());
    for (size_t i = 0; i < 14; ++i) EXPECT_EQ(c[i], o[i]) << key << " " << i;
  }
}

TEST(ChromeProbes, ScrollAnchoringOffsets) { expectSameProbe("anchoring", {}); }

TEST(ScrollSnapLayout, ScrollByChoosesAmongThePositionsInItsDirection) {
  // The scrollBy half of the "pages y mandatory" probe, called on the ScrollManager as the glue should: from 600, the target
  // 451 (delta -149) goes to 300 although 600 is nearer, since 600 is where the scroll started.
  Doc d(
      "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}"
      "#s div{height:300px;scroll-snap-align:start}</style><div id=s><div></div><div></div><div></div><div></div></div>");
  layout::ScrollableArea& s = d.area("s");
  const float targets[] = {0, 40, 140, 149, 150, 151, 160, 299, 300, 450, 451, 600, 899, 5000};
  const float expected[] = {0, 0, 0, 0, 0, 300, 300, 300, 300, 300, 300, 600, 900, 900};  // Chrome 155
  for (size_t i = 0; i < std::size(targets); ++i) {
    d.manager().scrollTo(s, gfx::Point(0, 600), ScrollBehavior::Instant);
    d.manager().scrollBy(s, gfx::Point(0, targets[i] - 600), ScrollBehavior::Instant);
    EXPECT_EQ(s.scrollOffset().y, expected[i]) << "target " << targets[i];
  }
  // scroll-snap-stop: always stops a scrollBy at the first such position; scrollTo ignores stops.
  Doc e(
      "<!doctype html><style>html,body{margin:0} #s{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}"
      "#s div{height:300px;scroll-snap-align:start} #p1{scroll-snap-stop:always}</style>"
      "<div id=s><div id=p0></div><div id=p1></div><div id=p2></div><div id=p3></div></div>");
  e.manager().scrollBy(e.area("s"), gfx::Point(0, 900), ScrollBehavior::Instant);
  EXPECT_EQ(e.area("s").scrollOffset().y, 300.f);
  e.manager().scrollTo(e.area("s"), gfx::Point(0, 0), ScrollBehavior::Instant);
  e.manager().scrollTo(e.area("s"), gfx::Point(0, 900), ScrollBehavior::Instant);
  EXPECT_EQ(e.area("s").scrollOffset().y, 900.f);
}

// The wheel events of tests/probes/browser-scrolling/wheel.json replayed through ScrollManager::scrollByWheel against the offsets
// Chrome 155 had after each one: the innermost scroller takes the delta, what a scroller at its end cannot use goes to the page
// (one event is not split), overscroll-behavior stops it, overflow: hidden is skipped, shift turns a vertical wheel sideways.
TEST(ChromeProbes, WheelChaining) {
  if (!kHaveBindings) return;
  useBindings();
  std::optional<std::string> reference = readTextFile(probeDir() + "wheel.chrome.json");
  std::optional<std::string> events = readTextFile(probeDir() + "wheel.json");
  ASSERT_TRUE(reference && events);
  JsonValue chrome = *JsonValue::parse(*reference), input = *JsonValue::parse(*events);
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string error;
  ASSERT_TRUE(r.load(probeDir() + "wheel.html", &error)) << error;
  Page& page = r.page();
  runFrames(page, 2);
  size_t snapshot = 0;
  for (const JsonValue& e : input.asArray()) {
    if (e["type"].asString() != "mouseWheel") continue;
    ASSERT_TRUE(snapshot < chrome.asArray().size());
    const uint32_t modifiers = static_cast<int>(e["modifiers"].asNumber()) & 8 ? kModifierShift : 0;
    page.scrollManager().scrollByWheel(page.mainFrame(), gfx::Point(static_cast<float>(e["x"].asNumber()), static_cast<float>(e["y"].asNumber())),
                                       e["deltaX"].asNumber(), e["deltaY"].asNumber(), true, modifiers);
    runFrames(page, 30);
    const std::string expected = chrome.asArray()[snapshot++].asString();  // "x,y,dx,dy,shift|page x,y|box x,y;box x,y..."
    auto number = [](double v) { return std::to_string(static_cast<long>(v)); };
    const layout::ScrollableArea& viewport = page.mainFrame().layoutView().viewportScroller();
    std::string got = expected.substr(0, expected.find('|') + 1) + number(viewport.scrollOffset().x) + "," + number(viewport.scrollOffset().y) + "|";
    for (const char* id : {"a", "b", "c", "h", "g"}) {
      layout::ScrollableArea* area = scroll::areaOf(*page.mainFrame().document()->getElementById(AtomicString(id)));
      ASSERT_TRUE(area);
      got += number(area->scrollOffset().x) + "," + number(area->scrollOffset().y) + (std::string(id) == "g" ? "" : ";");
    }
    EXPECT_EQ(expected, got) << "event " << snapshot;
  }
  EXPECT_EQ(snapshot, chrome.asArray().size());
}

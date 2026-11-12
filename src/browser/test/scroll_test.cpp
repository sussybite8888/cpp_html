// browser-scrolling tests (docs/design/browser.md §7): Chrome's smooth-scroll curve, CSS Scroll Snap 1 position choice and
// re-snapping, CSS Scroll Anchoring 1 (selection, adjustment, suppression triggers), scroll and scrollend events, the
// fragment helper, wheel and keyboard scrolling with chaining and overscroll-behavior, and robustness. JS-level tests are
// in tests/bindings/scroll.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "base/event_loop.h"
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
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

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
  EXPECT_NEAR(scrollSegmentDurationMs(1e7, DurationBehavior::DeltaBased), 700, 1e-6);                  // capped at 0.7 s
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
  EXPECT_NEAR(a.valueAt(100 + a.durationMs() / 2).y, 500, 1.0);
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
  d.manager().scrollBy(s, gfx::Point(0, 100), ScrollBehavior::Instant);  // 400 snaps to 300 (closest)
  EXPECT_EQ(s.scrollOffset().y, 300.f);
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

TEST(ScrollWheel, ShiftTurnsVerticalIntoHorizontalAndLinesAre40px) {
  Doc d("<!doctype html><style>html,body{margin:0}</style><div style='width:3000px;height:3000px'></div>");
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(5, 5), 0, 3, false, kModifierShift);  // 3 lines
  EXPECT_EQ(d.viewport().scrollOffset().x, 0.f);                                                 // animated: not yet
  runFrames(d.page, 30);
  EXPECT_EQ(d.viewport().scrollOffset().x, 120.f);
  EXPECT_EQ(d.viewport().scrollOffset().y, 0.f);
}

TEST(ScrollWheel, PreciseGestureSnapsWhenItEnds) {
  Doc d(kSnapPage);
  layout::ScrollableArea& s = d.area("s");
  Counter events;
  events.attach(*d.byId("s"));
  d.manager().scrollByWheel(d.page.mainFrame(), gfx::Point(20, 20), 0, 190, true, 0);
  EXPECT_EQ(s.scrollOffset().y, 190.f);  // follows the fingers
  runFrames(d.page, 40);
  EXPECT_EQ(s.scrollOffset().y, 300.f);  // settled on the closest page
  EXPECT_EQ(events.scrollend, 1);
}

TEST(ScrollKeys, ArrowsAndPagesAnimateByChromesAmounts) {
  Doc d(kTall, 300, 400);
  layout::ScrollableArea& v = d.viewport();
  EXPECT_TRUE(d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::LineDown));
  runFrames(d.page, 30);
  EXPECT_EQ(v.scrollOffset().y, 40.f);
  d.manager().scrollForKey(d.page.mainFrame(), nullptr, KeyScroll::PageDown);
  runFrames(d.page, 30);
  EXPECT_EQ(v.scrollOffset().y, 40.f + 350.f);  // 87.5% of 400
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

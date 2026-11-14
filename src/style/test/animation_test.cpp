// style-animations unit tests (WORKPLAN §7): the timing model (Web Animations 1 §4.8-§4.10), easing parsing, value
// interpolation and composition per animation type, the Animation state machine driven by the engine's frames, CSS
// animations and transitions through recalc, scroll timelines through a fake ScrollTimelineSource, the Chrome probe
// (tests/probes/style-animations: computed values of CSS animations and transitions at 0, 250 and 1000 ms, >= 98%
// exact), and hostile-input sweeps.
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/animation/animation_engine.h"
#include "style/animation/interpolation.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"
#include "style/types/animations.h"
#include "style/types/transforms.h"

using namespace web;
using namespace web::style;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup.view(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->animations();   // the engine exists before the first style (as after a page's first frame)
    engine->recalcStyle();
  }
  ~Page() {
    engine.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  AnimationEngine& animations() { return engine->animations(); }
  // A frame: the timeline time, then style (with the deferred restyles of step 11 applied).
  void frame(double t) {
    animations().updateAnimations(t);
    engine->recalcStyle();
    if (animations().snapshotScrollTimelines()) engine->recalcStyle();
  }
  // A forced style update (getComputedStyle): CSS animations and transitions that started in it apply on the next.
  void update() {
    engine->recalcStyle();
    if (animations().applyDeferredRestyles()) engine->recalcStyle();
  }
  std::string value(const char* id, const std::string& property) {
    update();
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*el(id), String());
    return d->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
};

// Transform's resolved value is layout's (a matrix of the used transform); without layout the tests resolve it from
// the computed operations (no percentages are involved).
class MatrixResolver final : public ResolvedValueProvider {
 public:
  std::optional<String> resolvedValue(dom::Element&, dom::Element::PseudoId, css::PropertyId id, const ComputedStyle& s) override {
    // width / height: layout's used size in LayoutUnits (1/64 px).
    if (id == css::PropertyId::Width || id == css::PropertyId::Height) {
      RefPtr<const css::CSSValue> v = computedValueForProperty(id, s, {});
      if (v && v->is<css::CSSNumericValue>() && v->to<css::CSSNumericValue>().unit() == css::Unit::Px) {
        const double px = std::floor(v->to<css::CSSNumericValue>().value() * 64) / 64;
        return css::CSSNumericValue::create(px, css::Unit::Px)->cssText();
      }
      return std::nullopt;
    }
    if (id != css::PropertyId::Transform) return std::nullopt;
    if (s.transform().empty()) return String("none");
    // Chrome's trigonometry is exact at multiples of 90 degrees; gfx's is not (1e-17 residues).
    gfx::Transform m = s.transform().toMatrix(0, 0);
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        if (std::abs(m.at(r, c)) < 1e-12) m.at(r, c) = 0;
    return matrixCSSValue(m)->cssText();
  }
};

RefPtr<const css::CSSValue> parse(css::PropertyId id, const char* text) {
  css::ParserContext ctx;
  RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  if (!set->setFromString(id, AtomicString(), String::fromUtf8(text).view(), false, ctx)) return nullptr;
  const css::CSSPropertyValue* v = set->find(id);
  return v ? v->value : nullptr;
}

std::string lerp(css::PropertyId id, const char* a, const char* b, double p) {
  RefPtr<const css::CSSValue> x = parse(id, a), y = parse(id, b);
  if (!x || !y) return "<parse>";
  RefPtr<const css::CSSValue> r = animation::interpolateValues({id, AtomicString()}, *x, *y, p);
  return r ? r->cssText().toUtf8() : "<null>";
}

EffectTiming timing(double duration, double delay = 0, double iterations = 1, FillMode fill = FillMode::Auto,
                    PlaybackDirection dir = PlaybackDirection::Normal) {
  EffectTiming t;
  t.duration = duration;
  t.delay = delay;
  t.iterations = iterations;
  t.fill = fill;
  t.direction = dir;
  t.easing = linearEasing();
  return t;
}

std::vector<Keyframe> opacityFrames(const char* from, const char* to) {
  std::vector<Keyframe> k(2);
  k[0].offset = 0, k[0].computedOffset = 0, k[0].easing = linearEasing(), k[0].composite = CompositeOperation::Auto;
  k[1].offset = 1, k[1].computedOffset = 1, k[1].easing = linearEasing(), k[1].composite = CompositeOperation::Auto;
  k[0].properties.push_back({css::PropertyId::Opacity, AtomicString(), parse(css::PropertyId::Opacity, from)});
  k[1].properties.push_back({css::PropertyId::Opacity, AtomicString(), parse(css::PropertyId::Opacity, to)});
  return k;
}

std::vector<std::vector<std::string>> probeRows() {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-animations/chrome.json");
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
  if (!json || !json->isString()) return rows;
  const std::string all = json->asString();
  size_t start = 0;
  while (start <= all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    std::string line = all.substr(start, end - start);
    std::vector<std::string> cells;
    size_t s = 0;
    while (true) {
      size_t t = line.find('\t', s);
      cells.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
      if (t == std::string::npos) break;
      s = t + 1;
    }
    if (cells.size() == 4) rows.push_back(cells);
    start = end + 1;
  }
  return rows;
}

}  // namespace

// --- timing model --------------------------------------------------------------------------------------------------

TEST(AnimationTiming, PhasesAndActiveTime) {
  EffectTiming t = timing(100, 50, 2, FillMode::None);
  ComputedTiming c = calculateTiming(t, 0.0, false);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::Before);
  EXPECT_FALSE(c.progress.has_value());
  EXPECT_EQ(c.activeDuration, 200.0);
  EXPECT_EQ(c.endTime, 250.0);
  c = calculateTiming(t, 50.0, false);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::Active);
  EXPECT_EQ(*c.progress, 0.0);
  c = calculateTiming(t, 175.0, false);
  EXPECT_EQ(*c.currentIteration, 1.0);
  EXPECT_NEAR(*c.progress, 0.25, 1e-12);
  c = calculateTiming(t, 250.0, false);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::After);
  EXPECT_FALSE(c.progress.has_value());
  t.fill = FillMode::Both;
  c = calculateTiming(t, 300.0, false);
  EXPECT_EQ(*c.progress, 1.0);   // the end of the last iteration
  EXPECT_EQ(*c.currentIteration, 1.0);
  c = calculateTiming(t, 0.0, false);
  EXPECT_EQ(*c.progress, 0.0);
  EXPECT_FALSE(calculateTiming(t, std::nullopt, false).progress.has_value());
  // Backwards playback: the boundary at the active-after edge is active, not after (§4.8.2).
  c = calculateTiming(timing(100), 100.0, true);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::Active);
}

TEST(AnimationTiming, DirectionsIterationStartAndZeroDuration) {
  EffectTiming t = timing(100, 0, 3, FillMode::Both, PlaybackDirection::Alternate);
  EXPECT_NEAR(*calculateTiming(t, 125.0, false).progress, 0.75, 1e-12);
  t.direction = PlaybackDirection::AlternateReverse;
  EXPECT_NEAR(*calculateTiming(t, 25.0, false).progress, 0.75, 1e-12);
  t.direction = PlaybackDirection::Reverse;
  EXPECT_NEAR(*calculateTiming(t, 25.0, false).progress, 0.75, 1e-12);
  EffectTiming s = timing(100, 0, 1, FillMode::Both);
  s.iterationStart = 0.5;
  EXPECT_NEAR(*calculateTiming(s, 0.0, false).progress, 0.5, 1e-12);
  EffectTiming z = timing(0, 0, 3, FillMode::Both);
  ComputedTiming c = calculateTiming(z, 0.0, false);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::After);
  EXPECT_EQ(*c.progress, 1.0);
  EXPECT_EQ(*c.currentIteration, 2.0);
  EffectTiming inf = timing(100, 0, std::numeric_limits<double>::infinity(), FillMode::Both);
  c = calculateTiming(inf, 1e9, false);
  EXPECT_TRUE(c.phase == ComputedTiming::Phase::Active);
  EXPECT_TRUE(std::isinf(c.activeDuration));
}

TEST(AnimationTiming, EasingParsing) {
  EXPECT_EQ(serializeEasing(parseEasing(String("ease")).get()).toUtf8(), "ease");
  EXPECT_EQ(serializeEasing(parseEasing(String("steps(3, jump-both)")).get()).toUtf8(), "steps(3, jump-both)");
  EXPECT_EQ(serializeEasing(parseEasing(String("cubic-bezier(0.1, 0.2, 0.3, 0.4)")).get()).toUtf8(),
            "cubic-bezier(0.1, 0.2, 0.3, 0.4)");
  EXPECT_TRUE(parseEasing(String("linear(0, 0.5 25%, 1)")));
  EXPECT_FALSE(parseEasing(String("")));
  EXPECT_FALSE(parseEasing(String("ease, linear")));
  EXPECT_FALSE(parseEasing(String("cubic-bezier(2, 0, 0, 1)")));
  EXPECT_FALSE(parseEasing(String("inherit")));
  EXPECT_FALSE(parseEasing(String("var(--x)")));
  RefPtr<const TimingFunction> steps = parseEasing(String("steps(2, start)"));
  EXPECT_EQ(steps->evaluate(0.0, false), 0.5);
  EXPECT_EQ(steps->evaluate(0.0, true), 0.0);   // the before flag keeps the lower step
}

// --- interpolation -------------------------------------------------------------------------------------------------

TEST(AnimationInterpolation, NumbersLengthsAndCalc) {
  using P = css::PropertyId;
  EXPECT_EQ(lerp(P::Opacity, "0", "1", 0.25), "0.25");
  EXPECT_EQ(lerp(P::Opacity, "0", "1", 1.5), "1");            // clamped to the property range
  EXPECT_EQ(lerp(P::Width, "10px", "20px", 0.5), "15px");
  EXPECT_EQ(lerp(P::Width, "10px", "20px", -2), "0px");       // non-negative
  EXPECT_EQ(lerp(P::MarginLeft, "10px", "20px", -2), "-10px");
  EXPECT_EQ(lerp(P::MarginLeft, "1in", "0px", 0.5), "48px");
  EXPECT_EQ(lerp(P::MarginLeft, "10px", "50%", 0.5), "calc(25% + 5px)");
  EXPECT_EQ(lerp(P::Rotate, "0deg", "1turn", 0.25), "90deg");
  EXPECT_EQ(lerp(P::ZIndex, "1", "4", 0.4), "2");
  EXPECT_EQ(lerp(P::ZIndex, "1", "4", 0.5), "3");             // halfway rounds up
}

TEST(AnimationInterpolation, ColorsDiscreteAndSpecialSteps) {
  using P = css::PropertyId;
  EXPECT_EQ(lerp(P::Color, "rgb(0, 0, 0)", "rgb(200, 100, 50)", 0.5), "rgb(100, 50, 25)");
  EXPECT_EQ(lerp(P::Color, "rgba(0, 0, 255, 0)", "rgb(255, 0, 0)", 0.5), "rgba(255, 0, 0, 0.5)");   // premultiplied
  EXPECT_EQ(lerp(P::Float, "left", "right", 0.4), "left");
  EXPECT_EQ(lerp(P::Float, "left", "right", 0.6), "right");
  EXPECT_EQ(lerp(P::Visibility, "hidden", "visible", 0.1), "visible");
  EXPECT_EQ(lerp(P::Visibility, "hidden", "visible", 0), "hidden");
  EXPECT_EQ(lerp(P::Display, "none", "block", 0.01), "block");
  EXPECT_EQ(lerp(P::Display, "block", "none", 0.99), "block");
  EXPECT_EQ(lerp(P::Display, "block", "none", 1), "none");
  RefPtr<const css::CSSValue> a = parse(P::Float, "left"), b = parse(P::Float, "right");
  EXPECT_FALSE(animation::isInterpolable({P::Float, AtomicString()}, *a, *b));
  RefPtr<const css::CSSValue> v = parse(P::Visibility, "visible"), h = parse(P::Visibility, "hidden");
  EXPECT_TRUE(animation::isInterpolable({P::Visibility, AtomicString()}, *v, *h));
}

TEST(AnimationInterpolation, ListsShadowsFiltersTransforms) {
  using P = css::PropertyId;
  EXPECT_EQ(lerp(P::BoxShadow, "none", "10px 10px 4px rgb(0, 0, 0)", 0.5), "rgba(0, 0, 0, 0.5) 5px 5px 2px");
  EXPECT_EQ(lerp(P::Filter, "blur(0px)", "blur(10px) sepia(1)", 0.5), "blur(5px) sepia(0.5)");
  EXPECT_EQ(lerp(P::Filter, "none", "brightness(3)", 0.5), "brightness(2)");
  EXPECT_EQ(lerp(P::Transform, "translateX(0px)", "translateX(100px)", 0.25), "translate(25px, 0px)");
  EXPECT_EQ(lerp(P::Transform, "none", "rotate(90deg) scale(3)", 0.5), "rotate(45deg) scale(2, 2)");
  // Mismatched lists go through matrix decomposition.
  std::string m = lerp(P::Transform, "scale(1)", "rotate(90deg)", 0.5);
  EXPECT_EQ(m.substr(0, 7), "matrix(");
  EXPECT_EQ(lerp(P::BackgroundPositionX, "0px, 10px", "100px", 0.5), "50px, 55px");
  EXPECT_EQ(lerp(P::Scale, "none", "2 3", 0.5), "1.5 2");
  EXPECT_EQ(lerp(P::Translate, "0px", "40px 20px", 0.5), "20px 10px");
}

TEST(AnimationInterpolation, BasicShapesWithOptionalParts) {
  using P = css::PropertyId;
  // The engine re-parses interpolated structured values (AnimationEngine::sampleStack); so does this helper.
  auto shape = [](const char* a, const char* b, double t) {
    std::string r = lerp(P::ClipPath, a, b, t);
    RefPtr<const css::CSSValue> v = parse(P::ClipPath, r.c_str());
    return v ? v->cssText().toUtf8() : r;
  };
  EXPECT_EQ(shape("inset(0px)", "inset(20px round 10px)", 0.5), "inset(10px round 5px)");
  EXPECT_EQ(shape("inset(0px 10px round 4px)", "inset(20px)", 0.5), "inset(10px 15px round 2px)");
  EXPECT_EQ(shape("inset(0px round 4px / 8px)", "inset(0px round 8px)", 0.5), "inset(0px round 6px / 8px)");
}

TEST(AnimationInterpolation, CompositeAddAndAccumulate) {
  using P = css::PropertyId;
  auto comp = [](P id, const char* u, const char* v, CompositeOperation op) {
    RefPtr<const css::CSSValue> a = parse(id, u), b = parse(id, v);
    return animation::composite({id, AtomicString()}, *a, *b, op)->cssText().toUtf8();
  };
  EXPECT_EQ(comp(P::MarginLeft, "10px", "5px", CompositeOperation::Add), "15px");
  EXPECT_EQ(comp(P::Transform, "translateX(10px)", "rotate(10deg)", CompositeOperation::Add),
            "translateX(10px) rotate(10deg)");
  EXPECT_EQ(comp(P::Transform, "scale(2)", "scale(3)", CompositeOperation::Accumulate), "scale(4, 4)");
  EXPECT_EQ(comp(P::Scale, "2", "3", CompositeOperation::Add), "6");
  EXPECT_EQ(comp(P::Float, "left", "right", CompositeOperation::Add), "right");
}

// --- the engine through recalc ------------------------------------------------------------------------------------

TEST(AnimationEngine, ScriptAnimationPlaysWithFrames) {
  Page page(u"<!DOCTYPE html><div id=x style='opacity: 0.5'></div>");
  dom::Element* x = page.el("x");
  AnimationEngine& engine = page.animations();
  page.frame(1000);
  auto effect = makeRef<KeyframeEffect>(x, dom::PseudoId::None, opacityFrames("0", "1"), timing(1000));
  auto anim = makeRef<Animation>(effect, RefPtr<AnimationTimeline>(&engine.documentTimeline()));
  ExceptionState es;
  anim->play(es);
  EXPECT_TRUE(anim->pending());
  EXPECT_TRUE(engine.hasRunningAnimations());
  EXPECT_EQ(page.value("x", "opacity"), "0");
  page.frame(1100);   // the pending play task runs with this frame's time
  EXPECT_FALSE(anim->pending());
  EXPECT_EQ(*anim->startTime(), 1100.0);
  page.frame(1350);
  EXPECT_EQ(page.value("x", "opacity"), "0.25");
  anim->pause(es);
  page.frame(1600);
  EXPECT_EQ(*anim->currentTime(), 500.0);   // the pause task holds at the next frame's time (§4.4.10)
  EXPECT_FALSE(engine.hasRunningAnimations());   // paused: no frames are needed
  anim->play(es);
  page.frame(1700);
  page.frame(2700);
  EXPECT_TRUE(anim->playState() == Animation::PlayState::Finished);
  EXPECT_EQ(page.value("x", "opacity"), "0.5");   // no fill
  EXPECT_FALSE(engine.hasRunningAnimations());
  anim->cancel();
  EXPECT_TRUE(anim->playState() == Animation::PlayState::Idle);
}

TEST(AnimationEngine, FreezeTimeScaleIsInvisibleToPlaybackRate) {
  Page page(u"<!DOCTYPE html><div id=x></div>");
  AnimationEngine& engine = page.animations();
  engine.setTimelineTimeScale(0);
  page.frame(5000);
  EXPECT_EQ(*engine.documentTimeline().currentTime(), 0.0);
  auto effect = makeRef<KeyframeEffect>(page.el("x"), dom::PseudoId::None, opacityFrames("0", "1"), timing(1000));
  auto anim = makeRef<Animation>(effect, RefPtr<AnimationTimeline>(&engine.documentTimeline()));
  ExceptionState es;
  anim->play(es);
  page.frame(6000);
  page.frame(9000);
  EXPECT_EQ(anim->playbackRate(), 1.0);
  EXPECT_EQ(*anim->currentTime(), 0.0);
  EXPECT_EQ(page.value("x", "opacity"), "0");
}

TEST(AnimationEngine, CssAnimationAndTransitionThroughRecalc) {
  Page page(u"<!DOCTYPE html><style>@keyframes f { from { margin-left: 0px } to { margin-left: 100px } }"
            u"#a { animation: f 1s linear } #t { opacity: 1; transition: opacity 1s linear } #t.go { opacity: 0 }</style>"
            u"<div id=a></div><div id=t></div>");
  AnimationEngine& engine = page.animations();
  page.frame(0);
  std::vector<RefPtr<Animation>> list = engine.getAnimations(*page.doc);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_TRUE(list[0]->kind() == Animation::Kind::CSSAnimation);
  page.frame(500);
  EXPECT_EQ(page.value("a", "margin-left"), "50px");
  page.el("t")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("go"));
  page.update();
  list = engine.getAnimations(*page.doc);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_TRUE(list[0]->kind() == Animation::Kind::CSSTransition);   // transitions sort first
  EXPECT_EQ(page.value("t", "opacity"), "1");
  page.frame(600);
  page.frame(850);
  EXPECT_EQ(page.value("t", "opacity"), "0.75");
  // Removing the animation-name cancels the CSS animation.
  page.el("a")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("animation: none"));
  page.update();
  EXPECT_TRUE(list[1]->playState() == Animation::PlayState::Idle);
  EXPECT_EQ(page.value("a", "margin-left"), "0px");
}

namespace {

class FakeScrollSource final : public ScrollTimelineSource {
 public:
  double offset = 0, range = 400;
  std::optional<ScrollTimelineData> scrollData(const dom::Element&, Axis) override {
    ScrollTimelineData d;
    d.scrollOffset = offset;
    d.scrollRange = range;
    d.isActive = true;
    return d;
  }
  std::optional<ViewTimelineData> viewData(const dom::Element&, const dom::Element&, Axis) override {
    ViewTimelineData d;
    d.subjectStart = 1000;
    d.subjectEnd = 1100;
    d.viewportStart = offset;
    d.viewportEnd = offset + 500;
    d.isActive = true;
    return d;
  }
};

}  // namespace

TEST(AnimationEngine, ScrollAndViewTimelines) {
  Page page(u"<!DOCTYPE html><style>@keyframes f { from { opacity: 0 } to { opacity: 1 } }"
            u"#s { animation: f linear; animation-timeline: scroll(root) } "
            u"#v { animation: f linear; animation-timeline: view(); animation-range: entry 0% exit 100% }</style>"
            u"<div id=s></div><div id=v></div>");
  FakeScrollSource source;
  page.engine->setScrollTimelineSource(&source);
  source.offset = 100;
  page.frame(0);
  page.frame(16);
  EXPECT_EQ(page.value("s", "opacity"), "0.25");
  source.offset = 300;
  page.frame(32);
  EXPECT_EQ(page.value("s", "opacity"), "0.75");
  // view(): cover range [subjectStart - viewport, subjectEnd] = [500, 1100]; offset 800 is halfway.
  source.offset = 800;
  page.frame(48);
  EXPECT_EQ(page.value("v", "opacity"), "0.5");
  EXPECT_FALSE(page.animations().hasRunningAnimations());   // scroll-driven: frames come from scrolling only
  page.engine->setScrollTimelineSource(nullptr);
  page.frame(64);
}

// --- the Chrome probe -----------------------------------------------------------------------------------------------

TEST(AnimationProbe, ChromeComputedValuesAtTimes) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 140u);
  auto markup = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-animations/probe.html");
  ASSERT_TRUE(markup.has_value());
  MatrixResolver matrices;
  ResolvedValueProvider* previous = resolvedValueProvider();
  setResolvedValueProvider(&matrices);
  {
    Page page(String::fromUtf8(*markup));
    AnimationEngine& engine = page.animations();
    page.frame(0);
    // The probe's script: the t* elements get the `go` class after their first style, then every animation is paused
    // and its current time set.
    for (dom::Element* e = page.doc->documentElement(); e; e = dom::ElementTraversal::next(*e)) {
      if (e->idAttribute().string().toUtf8().rfind("t", 0) == 0 && e->hasAttribute(dom::QualifiedName::attribute("data-p")))
        e->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("go"));
    }
    page.update();
    std::vector<RefPtr<Animation>> anims = engine.getAnimations(*page.doc);
    ExceptionState es;
    for (const auto& a : anims) a->pause(es);
    size_t ok = 0, total = 0;
    std::vector<std::string> bad;
    double currentTime = -1;
    for (const auto& r : rows) {
      if (r[0] == "_") {
        std::string ours;
        for (const auto& a : anims) {
          if (!ours.empty()) ours += ",";
          ours += a->kind() == Animation::Kind::CSSTransition ? "CSSTransition:" + static_cast<CSSTransition&>(*a).transitionPropertyName().toUtf8()
                                                              : "CSSAnimation:" + static_cast<CSSAnimation&>(*a).animationName.string().toUtf8();
          ours += "@" + a->effectTarget()->idAttribute().string().toUtf8();
        }
        ++total;
        if (ours == r[3]) ++ok;
        else bad.push_back("animation list: chrome=" + r[3] + "\n    ours=" + ours);
        continue;
      }
      const double t = std::stod(r[2]);
      if (t != currentTime) {
        currentTime = t;
        for (const auto& a : anims) a->setCurrentTime(t, es);
      }
      const std::string ours = page.value(r[0].c_str(), r[1]);
      ++total;
      if (ours == r[3]) ++ok;
      else bad.push_back(r[0] + " " + r[1] + " @" + r[2] + ": chrome=\"" + r[3] + "\" ours=\"" + ours + "\"");
    }
    const double pct = 100.0 * static_cast<double>(ok) / static_cast<double>(total);
    std::printf("[style-animations probe] %zu rows: %zu exact (%.2f%%)\n", total, ok, pct);
    for (const auto& b : bad) std::printf("  mismatch %s\n", b.c_str());
    EXPECT_GE(pct, 98.0);
  }
  setResolvedValueProvider(previous);
}

// --- hostile input ----------------------------------------------------------------------------------------------------

TEST(AnimationRobustness, EasingAndValueSweeps) {
  const char* easings[] = {"steps(0)", "steps(1e9)", "steps(-1, start)", "linear(", "linear(0)", "linear(0, 1, 50%",
                           "cubic-bezier(0, 1e308, 1, -1e308)", "cubic-bezier(", "steps(2, jump-none)", "ease-in-out(",
                           "linear(0 10% 20% 30%, 1)", "linear(1 -100%, 0 200%)"};
  for (const char* e : easings) {
    std::string s(e);
    for (size_t n = 0; n <= s.size(); ++n) {
      RefPtr<const TimingFunction> f = parseEasing(String::fromUtf8(s.substr(0, n)));
      if (f) {
        EffectTiming t = timing(100, 0, 3, FillMode::Both, PlaybackDirection::Alternate);
        t.easing = f;
        for (double x : {-1e9, -1.0, 0.0, 30.0, 100.0, 200.0, 1e9}) {
          for (bool backwards : {false, true}) {
            ComputedTiming c = calculateTiming(t, x, backwards);
            EXPECT_TRUE(!c.progress || std::isfinite(*c.progress));
          }
        }
      }
    }
  }
  using P = css::PropertyId;
  struct Pair {
    P id;
    const char* a;
    const char* b;
  } pairs[] = {{P::Transform, "matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)", "perspective(0px) rotate3d(0, 0, 0, 30deg)"},
               {P::Transform, "translate(50%)", "rotate(1e300deg)"},
               {P::Filter, "url(#x)", "blur(2px)"},
               {P::BoxShadow, "1px 1px red inset", "2px 2px blue"},
               {P::Width, "calc(100% - 1e300px)", "1e300px"},
               {P::BackgroundPositionX, "0px, 1px, 2px", "1px, 2px"},
               {P::AspectRatio, "1 / 0", "16 / 9"},
               {P::ZIndex, "2147483647", "-2147483647"},
               {P::Color, "color(display-p3 1 0 0)", "currentcolor"},
               {P::ClipPath, "polygon(0 0, 10px 10px)", "polygon(0 0)"}};
  for (const Pair& p : pairs) {
    RefPtr<const css::CSSValue> a = parse(p.id, p.a), b = parse(p.id, p.b);
    if (!a || !b) continue;
    for (double t : {-1e6, -1.0, 0.0, 0.25, 0.5, 1.0, 1e6}) {
      RefPtr<const css::CSSValue> r = animation::interpolateValues({p.id, AtomicString()}, *a, *b, t);
      EXPECT_TRUE(r != nullptr);
      if (r) r->cssText();
      animation::composite({p.id, AtomicString()}, *a, *b, CompositeOperation::Add);
      animation::accumulateIterations({p.id, AtomicString()}, *a, *b, 1e12);
    }
  }
}

TEST(AnimationRobustness, HostileTimingAndStateChanges) {
  Page page(u"<!DOCTYPE html><div id=x></div>");
  AnimationEngine& engine = page.animations();
  ExceptionState es;
  auto effect = makeRef<KeyframeEffect>(page.el("x"), dom::PseudoId::None, opacityFrames("0", "1"),
                                        timing(std::numeric_limits<double>::infinity(), -1e300, 1e308));
  auto anim = makeRef<Animation>(effect, RefPtr<AnimationTimeline>(&engine.documentTimeline()));
  anim->play(es);
  for (double rate : {0.0, -1.0, 1e-300, -1e300, 2.0}) {
    anim->updatePlaybackRate(rate);
    anim->setPlaybackRate(rate);
    page.frame(rate * 3 + 100);
    ExceptionState e2;
    anim->finish(e2);
    anim->reverse(e2);
    anim->pause(e2);
    anim->setCurrentTime(1e300, e2);
    anim->setStartTime(-1e300, e2);
    page.value("x", "opacity");
  }
  anim->setTimeline(nullptr);
  anim->play(es);
  anim->cancel();
  anim->setEffect(nullptr);
  page.frame(1e9);
  // Removing the target while animating, then destroying the document's engine with live animations.
  auto again = makeRef<Animation>(makeRef<KeyframeEffect>(page.el("x"), dom::PseudoId::None, opacityFrames("0", "1"), timing(100)),
                                  RefPtr<AnimationTimeline>(&engine.documentTimeline()));
  again->play(es);
  page.el("x")->remove();
  page.frame(1e9 + 16);
  EXPECT_TRUE(true);
}

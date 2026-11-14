// props-effects-animation tests (WORKPLAN §6): the Chrome probe (tests/probes/props-effects-animation, made by probe.js
// against Chrome 156) compares parse (CSS.supports), serialization (el.style) and computed value (getComputedStyle of
// an element in a display:none subtree) of every effects / motion / scroll / UI property; focused tests of the value
// types (transform matrices, filters, basic shapes, timing functions, animation lists) and hostile-input sweeps.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/types/animations.h"
#include "style/types/filters.h"
#include "style/types/scroll.h"
#include "style/types/shapes.h"
#include "style/types/transforms.h"
#include "style/types/ui.h"

using namespace web;
using namespace web::style;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup.view(), url::URL::parse(std::string_view("about:blank")));
    doc->setURL(url::URL::parse(std::string_view("http://probe.test/")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
  }
  explicit Page(const char16_t* markup) : Page(String(markup)) {}
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  void setStyle(const char* id, const std::string& css) {
    el(id)->setAttribute(dom::QualifiedName::attribute("style"), AtomicString(String::fromUtf8(css)));
    engine->recalcStyle();
  }
  std::string computed(const char* id, const std::string& property) const {
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*el(id), String());
    return d->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
  const ComputedStyle& style(const char* id) const { return *el(id)->computedStyle(); }
};

// el.style.setProperty(name, value); el.style.getPropertyValue(name).
std::string setGet(const std::string& name, const std::string& value) {
  String n = String::fromUtf8(name);
  css::PropertyId id = css::parsablePropertyId(n.view(), false);
  if (id == css::PropertyId::Invalid) return "";
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  AtomicString custom(n.view());
  set->setFromString(id, custom, String::fromUtf8(value).view(), false, ctx);
  return set->getPropertyValue(id).toUtf8();
}

bool supports(const std::string& name, const std::string& value) {
  return css::supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view());
}

std::vector<std::vector<std::string>> probeRows() {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/props-effects-animation/chrome.json");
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
    if (cells.size() == 5) rows.push_back(cells);
    start = end + 1;
  }
  return rows;
}

}  // namespace

// The probe: >= 98% exact string matches for each of parse, serialize and computed; every mismatch is listed.
TEST(EffectsProbe, ChromeParseSerializeComputed) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 1500u);
  Page page(u"<!DOCTYPE html><div style='display:none'><div id=c></div></div>");
  size_t okParse = 0, okSer = 0, okComp = 0;
  std::vector<std::string> bad;
  for (const auto& r : rows) {
    const std::string sup = supports(r[0], r[1]) ? "true" : "false";
    const std::string ser = setGet(r[0], r[1]);
    std::string comp;
    if (!r[3].empty() || r[2] == "true") {
      page.setStyle("c", r[0] + ": " + r[1]);
      comp = page.computed("c", r[0]);
    }
    okParse += sup == r[2];
    okSer += ser == r[3];
    okComp += comp == r[4];
    if (sup != r[2]) bad.push_back("parse     " + r[0] + ": " + r[1] + "  chrome=" + r[2] + " ours=" + sup);
    if (ser != r[3]) bad.push_back("serialize " + r[0] + ": " + r[1] + "  chrome=\"" + r[3] + "\" ours=\"" + ser + "\"");
    if (comp != r[4]) bad.push_back("computed  " + r[0] + ": " + r[1] + "  chrome=\"" + r[4] + "\" ours=\"" + comp + "\"");
  }
  const double n = static_cast<double>(rows.size());
  std::printf("[effects probe] %zu rows: parse %zu (%.2f%%), serialize %zu (%.2f%%), computed %zu (%.2f%%)\n", rows.size(),
              okParse, 100.0 * okParse / n, okSer, 100.0 * okSer / n, okComp, 100.0 * okComp / n);
  for (const auto& b : bad) std::printf("  mismatch %s\n", b.c_str());
  // Floors measured on this tree (the remaining misses: -webkit-mask-clip: text and -webkit-mask-composite: source-over
  // (aliases of the standard longhands here), steps(calc()), calc(infinity) and relative path() commands).
  EXPECT_GE(100.0 * okParse / n, 99.8);
  EXPECT_GE(100.0 * okSer / n, 99.7);
  EXPECT_GE(100.0 * okComp / n, 99.7);
}


namespace {
// A page with one visible element per case; styles are computed without layout.
std::unique_ptr<Page> pageWith(const std::string& css) {
  return std::make_unique<Page>(String::fromUtf8("<!DOCTYPE html><div id=p style=\"" + css + "\"><div id=c></div></div>"));
}
}  // namespace

// Transforms 2 §6: translate, rotate, scale, then transform, about transform-origin; percentages refer to the box.
TEST(EffectsTypes, TransformCompositionAndOrigin) {
  auto page = pageWith("translate: 10px 20px; rotate: 90deg; scale: 2; transform: translateX(50%); transform-origin: 0 0");
  const ComputedStyle& s = page->style("p");
  EXPECT_EQ(s.transform().size(), 1u);
  EXPECT_TRUE(s.translate().has_value() && s.rotate().has_value() && s.scale().has_value());
  gfx::Transform m = computeTransform(s.transform(), s.translate(), s.rotate(), s.scale(), s.transformOrigin(), 100, 50);
  // transform maps (0,0) to (50,0); scale 2 -> (100,0); rotate 90deg -> (0,100); translate -> (10,120).
  auto p = m.mapPoint({0, 0});
  ASSERT_TRUE(p.has_value());
  EXPECT_NEAR(p->x, 10, 1e-9);
  EXPECT_NEAR(p->y, 120, 1e-9);
  // Origin at the center keeps the center fixed under rotation alone.
  auto centered = pageWith("rotate: 180deg");
  const ComputedStyle& c = centered->style("p");
  gfx::Transform r = computeTransform(c.transform(), c.translate(), c.rotate(), c.scale(), c.transformOrigin(), 100, 50);
  auto center = r.mapPoint({50, 25});
  ASSERT_TRUE(center.has_value());
  EXPECT_NEAR(center->x, 50, 1e-9);
  EXPECT_NEAR(center->y, 25, 1e-9);
  EXPECT_TRUE(page->style("p").transform().hasPercent());
  EXPECT_FALSE(page->style("c").transform().hasPercent());
}

TEST(EffectsTypes, TransformFunctionsAreCanonicalPrimitives) {
  auto page = pageWith("transform: translateY(5px) scaleX(2) rotateZ(0.25turn) skewX(10deg) matrix(1, 0, 0, 1, 3, 4) perspective(100px) rotate3d(0, 1, 0, 45deg)");
  const auto& ops = page->style("p").transform().operations();
  ASSERT_EQ(ops.size(), 7u);
  using T = TransformOperation::Type;
  EXPECT_TRUE(ops[0].type == T::Translate && ops[1].type == T::Scale && ops[2].type == T::Rotate && ops[3].type == T::Skew);
  EXPECT_TRUE(ops[4].type == T::Matrix && ops[5].type == T::Perspective && ops[6].type == T::Rotate);
  EXPECT_NEAR(ops[2].v[3], 90, 1e-9);
  EXPECT_TRUE(page->style("p").transform().has3D());
  // transform: none and an invalid value after substitution both leave the empty list.
  EXPECT_TRUE(pageWith("transform: none")->style("p").transform().empty());
  // The resolved value without a layout object is `none`; the matrix comes from layout.
  EXPECT_EQ(page->computed("p", "transform"), "none");
}

// Geometry Interfaces 1 "parse a string into an abstract matrix" (DOMMatrix(string)); expected values from Chrome 157
// (tests/probes/apple-gallery/strings.chrome.json).
TEST(EffectsTypes, DOMMatrixTransformListParser) {
  auto parse = [](const char* s) {
    dom::MatrixData m;
    m.m[0] = 42;   // overwritten on success
    return parseTransformListToMatrix(String(s), m) ? std::optional<dom::MatrixData>(m) : std::nullopt;
  };
  auto affine = [](const std::optional<dom::MatrixData>& m, double a, double b, double c, double d, double e, double f) {
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(m->is2D);
    EXPECT_NEAR(m->m[0], a, 1e-12);
    EXPECT_NEAR(m->m[1], b, 1e-12);
    EXPECT_NEAR(m->m[4], c, 1e-12);
    EXPECT_NEAR(m->m[5], d, 1e-12);
    EXPECT_NEAR(m->m[12], e, 1e-12);
    EXPECT_NEAR(m->m[13], f, 1e-12);
  };
  for (const char* identity : {"", "none", " NONE ", "matrix(1, 0, 0, 1, 0, 0)", "translate(0)"}) affine(parse(identity), 1, 0, 0, 1, 0, 0);
  affine(parse("translate(10px, 20px)"), 1, 0, 0, 1, 10, 20);
  affine(parse("translateX(1in) translateY(2cm)"), 1, 0, 0, 1, 96, 75.5905532836914);   // lengths are floats, as in Chrome
  affine(parse("translate(calc(1in + 2px))"), 1, 0, 0, 1, 98, 0);
  affine(parse("scale(50%)"), 0.5, 0, 0, 0.5, 0, 0);
  affine(parse("scale(2) translate(10px)"), 2, 0, 0, 2, 20, 0);   // post-multiplied left to right
  affine(parse("rotate(calc(1turn / 8))"), 0.7071067811865476, 0.7071067811865476, -0.7071067811865476, 0.7071067811865476, 0, 0);
  affine(parse("skew(10deg, 20deg)"), 1, 0.36397023426620234, 0.17632698070846498, 1, 0, 0);
  affine(parse("rotateZ(1rad)"), 0.5403023058681397, 0.8414709848078965, -0.8414709848078965, 0.5403023058681397, 0, 0);
  // Step 4: a 3D function makes the matrix 3D whatever its values.
  for (const char* s : {"translate3d(1px, 2px, 0)", "scaleZ(1)", "rotateX(0)", "matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)"}) {
    auto m = parse(s);
    ASSERT_TRUE(m.has_value());
    EXPECT_FALSE(m->is2D);
  }
  EXPECT_EQ(parse("translateZ(5px)")->m[14], 5.0);
  EXPECT_EQ(parse("perspective(100px)")->m[11], -0.01);
  EXPECT_EQ(parse("perspective(0)")->m[11], -1.0);   // a depth under 1px is 1px
  // Step 2: not a <transform-list> or none, a keyword other than none, or a length that needs context.
  for (const char* bad : {" ", "inherit", "initial", "none none", "translate(10px) none", "bogus(1)", "translate(",
                          "translate(5)", "translate(10px, 20px) !important", "translate(1px);", "translate(var(--x))",
                          "translate(10%)", "translate(1em)", "translate(1rem)", "translate(1vw)", "translate(1cqw)",
                          "translate(calc(10px + 1em))", "translate(calc(10% + 5px))", "translate(calc(10px * sibling-index()))"})
    EXPECT_FALSE(parse(bad).has_value()) << bad;
}

TEST(EffectsTypes, OpacityIsClampedAndComposite) {
  EXPECT_EQ(pageWith("opacity: 150%")->style("p").opacity(), 1.0f);
  EXPECT_EQ(pageWith("opacity: calc(50% + 25%)")->style("p").opacity(), 0.75f);
  EXPECT_EQ(pageWith("opacity: -2")->style("p").opacity(), 0.0f);
  auto a = pageWith("opacity: 0.5"), b = pageWith("opacity: 0.25");
  StyleDifference d = a->style("p").diff(b->style("p"));
  EXPECT_TRUE(d.composite && !d.layout && !d.reattach);
}

// Filter Effects 1 §5: amounts, clamping, drop-shadow with currentcolor, references.
TEST(EffectsTypes, FilterOperations) {
  auto page = pageWith("color: rgb(1, 2, 3); filter: blur(2px) grayscale(300%) hue-rotate(0.5turn) drop-shadow(1px 2px 3px) url(#f)");
  const FilterOperations& f = page->style("p").filter();
  ASSERT_EQ(f.operations().size(), 5u);
  using T = FilterOperation::Type;
  EXPECT_TRUE(f.operations()[0].type == T::Blur && f.operations()[0].amount == 2);
  EXPECT_EQ(f.operations()[1].amount, 1.0);
  EXPECT_NEAR(f.operations()[2].amount, 180, 1e-9);
  EXPECT_TRUE(f.operations()[3].color.isCurrentColor());
  EXPECT_TRUE(f.operations()[4].type == T::Reference && f.operations()[4].fragment == AtomicString("f"));
  EXPECT_TRUE(f.hasReference() && f.hasFilterThatMovesPixels());
  float t, r, b, l;
  f.outsets(t, r, b, l);
  EXPECT_GT(t, 6.0f);   // blur(2px) adds 6px, the shadow more below / right
  EXPECT_EQ(page->computed("p", "filter").substr(0, 24), "blur(2px) grayscale(1) h");
  EXPECT_FALSE(supports("filter", "blur(-1px)"));
  EXPECT_FALSE(supports("filter", "drop-shadow(1px 1px -1px)"));
}

// Shapes 1 §3: the outline of inset(), circle(), polygon() and the rect()/xywh() computed to inset().
TEST(EffectsTypes, BasicShapeGeometry) {
  auto page = pageWith("clip-path: inset(10px 20px round 5px)");
  const ShapeSource& src = page->style("p").clipPath();
  ASSERT_TRUE(src.kind == ShapeSource::Kind::Shape && src.shape);
  gfx::Path path = src.shape->toPath(gfx::Rect(0, 0, 200, 100));
  EXPECT_TRUE(path.contains({100, 50}));
  EXPECT_FALSE(path.contains({5, 50}));      // inside the 20px left inset
  EXPECT_FALSE(path.contains({21, 11}));     // the rounded corner cuts the corner
  auto circle = pageWith("clip-path: circle(50% at 25% 50%)");
  gfx::Path c = circle->style("p").clipPath().shape->toPath(gfx::Rect(0, 0, 100, 100));
  EXPECT_TRUE(c.contains({25, 50}));
  EXPECT_FALSE(c.contains({95, 50}));        // radius 50% of sqrt((w^2 + h^2) / 2) = 50
  auto poly = pageWith("clip-path: polygon(evenodd, 0 0, 100% 0, 100% 100%, 0 100%) content-box");
  const ShapeSource& ps = poly->style("p").clipPath();
  EXPECT_TRUE(ps.shape->evenOdd && ps.box == GeometryBox::ContentBox);
  EXPECT_EQ(ps.shape->points.size(), 4u);
  // rect() computes to inset(): 100% - right and 100% - bottom.
  EXPECT_EQ(pageWith("clip-path: rect(10px 20px 30px 40px)")->computed("p", "clip-path"), "inset(10px calc(100% - 20px) calc(100% - 30px) 40px)");
  auto none = pageWith("clip-path: none");
  EXPECT_TRUE(none->style("p").clipPath().kind == ShapeSource::Kind::None);
  EXPECT_TRUE(pageWith("clip-path: url(#c)")->style("p").clipPath().fragment == AtomicString("c"));
}

TEST(EffectsTypes, ShapeFunctionAndPath) {
  auto page = pageWith("clip-path: shape(from 0 0, hline to 10px, vline by 10px, line to 0 10px, close)");
  const ShapeSource& src = page->style("p").clipPath();
  ASSERT_TRUE(src.shape && src.shape->type == BasicShape::Type::Shape);
  EXPECT_EQ(src.shape->commands.size(), 4u);
  gfx::Path path = src.shape->toPath(gfx::Rect(0, 0, 100, 100));
  EXPECT_TRUE(path.contains({5, 5}));
  EXPECT_FALSE(path.contains({15, 5}));
  auto svg = pageWith("clip-path: path('M0 0 L20 0 L20 20 Z')");
  EXPECT_TRUE(svg->style("p").clipPath().shape->toPath(gfx::Rect(0, 0, 10, 10)).contains({15, 5}));
}

// Easing 2: the output progress of each timing function.
TEST(EffectsTypes, TimingFunctions) {
  auto page = pageWith("transition-timing-function: ease, steps(4, jump-both), linear(0, 0.5 25% 75%, 1), cubic-bezier(0, 0, 1, 1), steps(2, start)");
  const TransitionList list = TransitionList::of(page->style("p"));
  ASSERT_EQ(list.timingFunctions.size(), 5u);
  EXPECT_NEAR(list.timing(0).evaluate(0.5, false), 0.80242, 1e-4);   // ease at 0.5
  EXPECT_NEAR(list.timing(0).evaluate(0, false), 0, 1e-9);
  EXPECT_NEAR(list.timing(0).evaluate(1, false), 1, 1e-9);
  EXPECT_NEAR(list.timing(1).evaluate(0, false), 0.2, 1e-9);        // jump-both: 5 levels
  EXPECT_NEAR(list.timing(1).evaluate(0.99, false), 0.8, 1e-9);
  EXPECT_NEAR(list.timing(2).evaluate(0.5, false), 0.5, 1e-9);       // plateau between 25% and 75%
  EXPECT_NEAR(list.timing(2).evaluate(0.125, false), 0.25, 1e-9);
  EXPECT_NEAR(list.timing(3).evaluate(0.3, false), 0.3, 1e-6);
  EXPECT_NEAR(list.timing(4).evaluate(0.2, false), 0.5, 1e-9);       // steps(2, start)
  // cubic-bezier extends linearly beyond [0, 1] (Easing 1 §2.2 / Blink).
  CubicBezierTimingFunction in(0.42, 0, 1, 1);
  EXPECT_NEAR(in.evaluate(-0.5, false), 0, 1e-9);
  EXPECT_GT(in.evaluate(1.5, false), 1.0);
  EXPECT_TRUE(timingFunctionsEqual(&in, CubicBezierTimingFunction::preset(CubicBezierTimingFunction::Preset::EaseIn).get()) == false);
}

// Transitions 1 / Animations 1: lists repeat to the length of the name / property list.
TEST(EffectsTypes, TransitionAndAnimationLists) {
  auto page = pageWith("transition: opacity 1s ease-in 2s, transform 500ms allow-discrete; animation: spin 2s linear 0.5s infinite alternate both paused, fade 1s");
  const TransitionList t = TransitionList::of(page->style("p"));
  ASSERT_EQ(t.size(), 2u);
  EXPECT_TRUE(t.properties[0].kind == TransitionProperty::Kind::Property && t.properties[0].id == css::PropertyId::Opacity);
  EXPECT_EQ(t.duration(1), 0.5);
  EXPECT_EQ(t.delay(0), 2.0);
  EXPECT_TRUE(t.behavior(1) == TransitionBehavior::AllowDiscrete && t.behavior(0) == TransitionBehavior::Normal);
  const AnimationList a = AnimationList::of(page->style("p"));
  ASSERT_EQ(a.size(), 2u);
  EXPECT_TRUE(a.names[0].name == AtomicString("spin"));
  EXPECT_EQ(AnimationList::at(a.durations, 0).value_or(-1), 2.0);
  EXPECT_TRUE(std::isinf(AnimationList::at(a.iterationCounts, 0)));
  EXPECT_TRUE(AnimationList::at(a.directions, 0) == PlaybackDirection::Alternate && AnimationList::at(a.fillModes, 0) == FillMode::Both);
  EXPECT_TRUE(AnimationList::at(a.playStates, 0) == AnimationPlayState::Paused && AnimationList::at(a.playStates, 1) == AnimationPlayState::Running);
  EXPECT_FALSE(AnimationList::at(a.durations, 1).has_value() && *AnimationList::at(a.durations, 1) != 1.0);
  EXPECT_TRUE(AnimationList::of(*ComputedStyle::initialStyle()).names[0].none);
}

TEST(EffectsTypes, ScrollTimelinesAndRanges) {
  auto page = pageWith("animation-name: a, b; animation-timeline: scroll(root inline), view(10px 20px); animation-range: entry 10% exit 90%, cover; view-timeline: --v inline 5px; scroll-timeline: --s x");
  const AnimationList a = AnimationList::of(page->style("p"));
  ASSERT_EQ(a.timelines.size(), 2u);
  EXPECT_TRUE(a.timelines[0].kind == TimelineRef::Kind::Scroll && a.timelines[0].scroller == TimelineRef::Scroller::Root && a.timelines[0].axis == Axis::Inline);
  EXPECT_TRUE(a.timelines[1].kind == TimelineRef::Kind::View && a.timelines[1].insetStart.value() == 10 && a.timelines[1].insetEnd.value() == 20);
  EXPECT_TRUE(a.rangeStarts[0].name == RangeOffset::Name::Entry && a.rangeStarts[0].offset.value() == 10);
  EXPECT_TRUE(a.rangeEnds[0].name == RangeOffset::Name::Exit && a.rangeEnds[0].offset.value() == 90);
  EXPECT_TRUE(a.rangeEnds[1].name == RangeOffset::Name::Cover && a.rangeEnds[1].offset.value() == 100);
  const ComputedStyle& s = page->style("p");
  ASSERT_EQ(s.viewTimelineName().size(), 1u);
  EXPECT_TRUE(s.viewTimelineName()[0] == AtomicString("--v") && s.viewTimelineAxis()[0] == Axis::Inline);
  EXPECT_TRUE(s.viewTimelineInset()[0].start.value() == 5 && s.viewTimelineInset()[0].end.value() == 5);
  EXPECT_TRUE(s.scrollTimelineName()[0] == AtomicString("--s") && s.scrollTimelineAxis()[0] == Axis::X);
  EXPECT_EQ(page->computed("p", "animation-range"), "entry 10% exit 90%, cover");
}

TEST(EffectsTypes, MaskLayersRepeatToTheImageCount) {
  auto page = pageWith("mask-image: url(a.png), none, url(b.png); mask-mode: alpha, luminance; mask-repeat: repeat-x; mask-position: right 10px bottom 20px; mask-clip: content-box, no-clip");
  std::vector<MaskLayer> layers = maskLayersOf(page->style("p"));
  ASSERT_EQ(layers.size(), 3u);
  EXPECT_TRUE(layers[0].mode == MaskMode::Alpha && layers[1].mode == MaskMode::Luminance && layers[2].mode == MaskMode::Alpha);
  EXPECT_TRUE(layers[2].repeat.x == MaskRepeat::Repeat && layers[2].repeat.y == MaskRepeat::NoRepeat);
  EXPECT_TRUE(layers[1].clip == MaskClip::NoClip && layers[2].clip == MaskClip::ContentBox);
  EXPECT_EQ(layers[0].positionX.calculation().evaluate(100), 90.0f);    // calc(100% - 10px)
  EXPECT_EQ(page->computed("p", "mask-mode"), "alpha, luminance, alpha");
}

// Scroll Snap 1, Scrollbars 1, Basic UI 4, Color Adjust 1: typed UI values and their inheritance.
TEST(EffectsTypes, ScrollAndUIFields) {
  auto page = pageWith(
      "scroll-snap-type: y mandatory; scroll-snap-align: start end; scroll-margin: 1px 2px 3px 4px; scroll-padding-top: auto; scrollbar-gutter: stable both-edges; "
      "scrollbar-color: red blue; touch-action: pan-x pan-down pinch-zoom; cursor: url(a.png) 3 4, zoom-in; color-scheme: dark light only; pointer-events: none; "
      "accent-color: green; caret-color: auto; will-change: transform, scroll-position; view-transition-name: hero; overlay: auto; "
      "offset-path: ray(90deg); offset-rotate: reverse 10deg; offset-distance: 25%; offset-anchor: left top; offset-position: auto; resize: both; appearance: none; user-select: all");
  const ComputedStyle& s = page->style("p");
  EXPECT_TRUE(s.scrollSnapType().axis == ScrollSnapType::Axis::Y && s.scrollSnapType().strictness == ScrollSnapType::Strictness::Mandatory);
  EXPECT_TRUE(s.scrollSnapAlign().block == ScrollSnapAlign::Value::Start && s.scrollSnapAlign().inlineAxis == ScrollSnapAlign::Value::End);
  EXPECT_EQ(s.scrollMarginTop().value(), 1.0f);
  EXPECT_EQ(s.scrollMarginLeft().value(), 4.0f);
  EXPECT_TRUE(s.scrollPaddingTop().isAuto());
  EXPECT_TRUE(s.scrollbarGutter().stable && s.scrollbarGutter().bothEdges);
  EXPECT_EQ(page->computed("p", "scrollbar-color"), "rgb(255, 0, 0) rgb(0, 0, 255)");
  EXPECT_EQ(s.touchAction(), kTouchPanX | kTouchPanDown | kTouchPinchZoom);
  ASSERT_EQ(s.cursor().images.size(), 1u);
  EXPECT_TRUE(s.cursor().images[0].hotspot && s.cursor().images[0].hotspot->first == 3 && s.cursor().keyword == css::Keyword::ZoomIn);
  EXPECT_TRUE(s.colorScheme().only && s.colorScheme().allowsDark() && s.colorScheme().allowsLight());
  EXPECT_TRUE(s.pointerEvents() == EPointerEvents::None);
  EXPECT_TRUE(!s.accentColor().isAuto && s.caretColor().isAuto);
  EXPECT_TRUE(s.willChange().createsStackingContext && s.willChange().scrollPosition && s.willChange().createsContainingBlock);
  EXPECT_TRUE(s.establishesStackingContext());
  EXPECT_TRUE(s.viewTransitionName().kind == ViewTransitionName::Kind::Ident && s.viewTransitionName().name == AtomicString("hero"));
  EXPECT_TRUE(s.offsetPath().shape && s.offsetPath().shape->type == BasicShape::Type::Ray && s.offsetPath().shape->angle == 90);
  EXPECT_TRUE(s.offsetRotate().autoRotate && s.offsetRotate().reverse && s.offsetRotate().angle == 10);
  EXPECT_TRUE(s.offsetDistance().isPercent() && s.offsetAnchor().has_value() && s.offsetPosition().kind == OffsetPosition::Kind::Auto);
  EXPECT_TRUE(s.resize() == EResize::Both && s.appearance() == EAppearance::None && s.userSelect() == EUserSelect::All);
  EXPECT_EQ(page->computed("p", "overlay"), "none");   // reflects the top layer, not the author value
  // Inherited groups reach the child, the others do not.
  const ComputedStyle& child = page->style("c");
  EXPECT_TRUE(child.pointerEvents() == EPointerEvents::None && child.cursor().keyword == css::Keyword::ZoomIn);
  EXPECT_TRUE(child.colorScheme().only && !child.accentColor().isAuto);
  EXPECT_TRUE(child.userSelect() == EUserSelect::Auto && child.transform().empty() && child.willChange().properties.empty());
  EXPECT_TRUE(child.scrollSnapType().axis == ScrollSnapType::Axis::None && !child.establishesStackingContext());
}

TEST(EffectsTypes, ComputedValuesOfLists) {
  auto page = pageWith("touch-action: pan-x pan-y pinch-zoom; scroll-marker-group: after; dynamic-range-limit: dynamic-range-limit-mix(standard 50%, no-limit 50%, constrained 1%); "
                       "-webkit-box-reflect: right 4px linear-gradient(red, blue)");
  EXPECT_EQ(page->computed("p", "touch-action"), "manipulation");
  EXPECT_EQ(page->computed("p", "scroll-marker-group"), "after links");
  EXPECT_EQ(page->computed("p", "dynamic-range-limit"), "dynamic-range-limit-mix(standard 49.505%, constrained 0.990099%, no-limit 49.505%)");
  EXPECT_EQ(page->computed("p", "-webkit-box-reflect"), "right 4px linear-gradient(rgb(255, 0, 0), rgb(0, 0, 255)) 0 fill / auto / 0 stretch");
  EXPECT_EQ(page->style("p").boxReflect().direction, BoxReflection::Direction::Right);
}

// Chrome's caret-color is overridden in the probe harness, so it is checked here: auto, absolute and currentcolor.
TEST(EffectsTypes, CaretAndAccentColors) {
  auto page = pageWith("color: rgb(10, 20, 30); caret-color: currentcolor; accent-color: auto");
  EXPECT_EQ(page->computed("p", "caret-color"), "rgb(10, 20, 30)");
  EXPECT_EQ(page->computed("p", "accent-color"), "auto");
  EXPECT_EQ(pageWith("caret-color: red")->computed("p", "caret-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(pageWith("caret-color: auto")->computed("p", "caret-color"), "auto");
  EXPECT_EQ(pageWith("-webkit-tap-highlight-color: red")->computed("p", "-webkit-tap-highlight-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(pageWith("")->computed("p", "-webkit-tap-highlight-color"), "rgba(0, 0, 0, 0.18)");
}

// Untrusted input never crashes: every probed value, truncated at several points and with a byte replaced, is parsed,
// styled and read back.
TEST(EffectsRobustness, TruncatedAndCorruptedValues) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 1500u);
  Page page(u"<!DOCTYPE html><div style='display:none'><div id=c></div></div>");
  size_t cases = 0;
  for (size_t r = 0; r < rows.size(); r += 3) {
    const std::string& name = rows[r][0];
    const std::string& value = rows[r][1];
    std::vector<std::string> variants;
    for (size_t cut : {size_t(1), value.size() / 3, value.size() / 2, value.size() - (value.empty() ? 0 : 1)})
      if (cut < value.size()) variants.push_back(value.substr(0, cut));
    for (char c : {'(', ')', ',', '/', '1', 'x', '%'}) {
      std::string v = value;
      if (!v.empty()) v[v.size() / 2] = c;
      variants.push_back(v);
    }
    for (const std::string& v : variants) {
      page.setStyle("c", name + ": " + v);
      (void)page.computed("c", name);
      (void)supports(name, v);
      (void)setGet(name, v);
      ++cases;
    }
  }
  EXPECT_GT(cases, 5000u);
}

// Deep and wide values stay linear (small sizes: unbounded growth would be a bug, not something to measure).
TEST(EffectsRobustness, LargeListsAndNesting) {
  Page page(u"<!DOCTYPE html><div id=c></div>");
  auto repeat = [](const std::string& unit, int n, const char* sep) {
    std::string out;
    for (int i = 0; i < n; ++i) out += (i ? sep : "") + unit;
    return out;
  };
  page.setStyle("c", "transform: " + repeat("translateX(1px)", 1500, " "));
  EXPECT_EQ(page.style("c").transform().size(), 1500u);
  page.setStyle("c", "filter: " + repeat("blur(1px)", 1500, " "));
  EXPECT_EQ(page.style("c").filter().operations().size(), 1500u);
  page.setStyle("c", "clip-path: polygon(" + repeat("1px 2px", 2000, ", ") + ")");
  EXPECT_EQ(page.style("c").clipPath().shape->points.size(), 2000u);
  page.setStyle("c", "transition: " + repeat("opacity 1s", 500, ", "));
  EXPECT_EQ(page.style("c").transitionProperty().size(), 500u);
  page.setStyle("c", "mask-image: " + repeat("linear-gradient(red, blue)", 300, ", "));
  EXPECT_EQ(maskLayersOf(page.style("c")).size(), 300u);
  std::string nested = "1px";
  for (int i = 0; i < 150; ++i) nested = "calc(" + nested + " + 1px)";
  page.setStyle("c", "translate: " + nested + "; scroll-margin-top: " + nested);
  (void)page.computed("c", "translate");
  // Pathological shape paths and degenerate numbers.
  page.setStyle("c", "clip-path: path('M 0 0 " + repeat("L 1e308 1e308", 300, " ") + "')");
  ASSERT_TRUE(page.style("c").clipPath().shape);
  (void)page.style("c").clipPath().shape->toPath(gfx::Rect(0, 0, 10, 10));
  page.setStyle("c", "transform: matrix3d(1e308,0,0,0,0,1e308,0,0,0,0,1e308,0,1e308,1e308,1e308,1) scale(1e308) rotate(1e300deg)");
  (void)page.computed("c", "transform");
  page.setStyle("c", "animation: a 1e308s 1e308 infinite; transition: all 1e308s; animation-iteration-count: 1e308");
  (void)AnimationList::of(page.style("c"));
}

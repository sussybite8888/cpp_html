// svg-dom tests: attribute grammars and their serialisation, the live SVGAnimated*/list bindings, presentation
// attributes, viewBox transforms, conditional processing, <use> instance trees and robustness sweeps against
// hostile attribute values (SVG 2 §4, §5, §8, §9).
#include <cmath>
#include <random>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "generated/dom/element_names.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"
#include "svg/registration.h"

using namespace web;
using namespace web::svg;

namespace {

struct Doc {
  Doc() : doc(dom::Document::createHTML()) { registerSVGElements(); }
  RefPtr<SVGElement> make(const char* local) {
    IgnoredExceptionState es;
    return RefPtr<SVGElement>(static_cast<SVGElement*>(doc->createElementNS(ns_names::kSVG, AtomicString(local), es).get()));
  }
  template <typename T>
  RefPtr<T> as(const char* local) {
    RefPtr<SVGElement> e = make(local);
    return RefPtr<T>(dynamic_cast<T*>(e.get()));
  }
  void set(dom::Element& e, const char* name, const char* value) {
    IgnoredExceptionState es;
    e.setAttribute(AtomicString(name), AtomicString(value), es);
  }
  void append(dom::Node& parent, const RefPtr<SVGElement>& child) {
    IgnoredExceptionState es;
    parent.appendChild(child, es);
  }
  RefPtr<dom::Document> doc;
};

String attrOf(const dom::Element& e, const char* name) { return e.getAttribute(AtomicString(name)).string(); }

}  // namespace

// --- grammars -----------------------------------------------------------------------------------------------------

TEST(SvgParsingMore, NumbersAndLengths) {
  double n;
  EXPECT_TRUE(parseNumber(u"1e3", n));
  EXPECT_EQ(n, 1000.0);
  EXPECT_TRUE(parseNumber(u".5", n));
  EXPECT_EQ(n, 0.5);
  EXPECT_TRUE(parseNumber(u"-.5E-1", n));
  EXPECT_NEAR(n, -0.05, 1e-12);
  EXPECT_FALSE(parseNumber(u"", n));
  EXPECT_FALSE(parseNumber(u"1 2", n));
  EXPECT_FALSE(parseNumber(u"1e", n));  // "1" then the junk "e"
  EXPECT_FALSE(parseNumber(u"+", n));
  EXPECT_FALSE(parseNumber(u"1e999", n));  // not finite
  SVGLengthValue v;
  EXPECT_TRUE(parseLength(u"12.5em", v));
  EXPECT_TRUE(v.unit == SVGLengthType::Ems && v.number == 12.5);
  EXPECT_TRUE(parseLength(u"1ex", v) && v.unit == SVGLengthType::Exs);
  EXPECT_TRUE(parseLength(u"1e3px", v) && v.number == 1000 && v.unit == SVGLengthType::Px);
  EXPECT_TRUE(parseLength(u" 5% ", v) && v.unit == SVGLengthType::Percentage);
  EXPECT_FALSE(parseLength(u"5 px", v));
  EXPECT_FALSE(parseLength(u"px", v));
  std::vector<SVGLengthValue> list;
  EXPECT_TRUE(parseLengthList(u"1,2 3px  4%", list));
  EXPECT_EQ(list.size(), 4u);
  EXPECT_FALSE(parseLengthList(u"1,,2", list));
  double a, b;
  EXPECT_TRUE(parseNumberOptionalNumber(u"2 3", a, b) && a == 2 && b == 3);
  EXPECT_TRUE(parseNumberOptionalNumber(u"4", a, b) && a == 4 && b == 4);
  EXPECT_FALSE(parseNumberOptionalNumber(u"1 2 3", a, b));
  EXPECT_TRUE(parseNumberOrPercentage(u"25%", a) && a == 0.25);
  EXPECT_TRUE(parseNumberOrPercentage(u"0.75", a) && a == 0.75);
}

TEST(SvgParsingMore, Serialisation) {
  EXPECT_EQ(formatSVGNumber(1.0 / 3), String("0.333333"));
  EXPECT_EQ(formatSVGNumber(100), String("100"));
  EXPECT_EQ(formatSVGNumber(-2.5), String("-2.5"));
  EXPECT_EQ(formatSVGNumber(0.00001), String("0.00001"));
  EXPECT_EQ(formatSVGNumber(1234567), String("1234567"));
  EXPECT_EQ(formatSVGNumber(-0.0), String("0"));
  EXPECT_EQ(formatSVGNumber(std::nan("")), String("0"));
  EXPECT_EQ(serializeLength({50, SVGLengthType::Percentage}), String("50%"));
  EXPECT_EQ(serializeLength({3, SVGLengthType::Number}), String("3"));
  EXPECT_EQ(serializeNumberList({1, 2.5, -3}), String("1 2.5 -3"));
  EXPECT_EQ(serializePoints({{1, 2}, {3, 4}}), String("1,2 3,4"));
  EXPECT_EQ(serializeViewBox(gfx::DoubleRect(0, 0, 10, 20)), String("0 0 10 20"));
  EXPECT_EQ(serializePreserveAspectRatio({SVGAlign::XMinYMax, SVGMeetOrSlice::Slice}), String("xMinYMax slice"));
  EXPECT_EQ(serializePreserveAspectRatio({SVGAlign::None, SVGMeetOrSlice::Meet}), String("none"));
  // Round trips: whatever a parser accepts, its serialisation parses to the same value.
  for (const char16_t* s : {u"translate(10 20) rotate(45 5 5) scale(2) skewX(30) skewY(10) matrix(1 2 3 4 5 6)", u"scale(1.5)"}) {
    RefPtr<SVGTransformList> list = SVGTransformList::parse(String(s));
    String again = list->toString();
    RefPtr<SVGTransformList> list2 = SVGTransformList::parse(again);
    ASSERT_EQ(list->length(), list2->length());
    for (unsigned i = 0; i < list->length(); ++i) {
      EXPECT_TRUE(list->items()[i]->affine() == list2->items()[i]->affine() || std::fabs(list->items()[i]->affine().a - list2->items()[i]->affine().a) < 1e-5);
      EXPECT_EQ(list->items()[i]->type(), list2->items()[i]->type());
    }
  }
}

TEST(SvgParsingMore, TransformDetails) {
  std::vector<ParsedTransform> t;
  EXPECT_TRUE(parseTransformList(u"rotate(90 10 20)", t));
  ASSERT_EQ(t.size(), 1u);
  EXPECT_EQ(t[0].cx, 10.0);
  EXPECT_NEAR(t[0].matrix.map(gfx::DoublePoint{10, 20}).x, 10, 1e-9);  // the centre is a fixed point
  EXPECT_FALSE(parseTransformList(u"rotate(90 10)", t));  // two arguments are not a rotate
  EXPECT_FALSE(parseTransformList(u"translate(1,2,3)", t));
  EXPECT_FALSE(parseTransformList(u"scale(2) bogus", t));
  EXPECT_TRUE(parseTransformList(u"", t));
  EXPECT_TRUE(t.empty());
  EXPECT_TRUE(parseTransformList(u"  translate(1)  ,  scale(2)  ", t));
  EXPECT_EQ(t.size(), 2u);
  EXPECT_TRUE(parseTransformList(u"scale(2)translate(1)", t));  // no separator needed between functions
}

TEST(SvgParsingMore, HostileInputNeverCrashes) {
  std::mt19937 rng(7);
  const std::u16string alphabet = u"0123456789.,-+eE %()mMlLhHvVcCsSqQtTaAzZtranslatescalerotateskewXY\t\n\xE9\x2603";
  for (int round = 0; round < 3000; ++round) {
    std::u16string s;
    size_t len = rng() % 40;
    for (size_t i = 0; i < len; ++i) s.push_back(alphabet[rng() % alphabet.size()]);
    StringView v(s.data(), s.size());
    double a = 0, b = 0;
    std::vector<double> nums;
    std::vector<SVGLengthValue> lengths;
    std::vector<gfx::DoublePoint> points;
    std::vector<ParsedTransform> transforms;
    SVGLengthValue length;
    SVGPreserveAspectRatioValue par;
    gfx::DoubleRect box;
    gfx::Path path;
    SVGAngleType unit;
    parseNumber(v, a);
    parseNumberList(v, nums);
    parseLength(v, length);
    parseLengthList(v, lengths);
    parsePoints(v, points);
    parseViewBox(v, box);
    parsePreserveAspectRatio(v, par);
    parseTransformList(v, transforms);
    parsePathData(v, path);
    parseAngle(v, a, unit);
    parseNumberOptionalNumber(v, a, b);
    parseNumberOrPercentage(v, a);
    splitTokens(v, round % 2);
    String str(v);
    SVGTransformList::parse(str);
    SVGLengthList::parse(str);
    SVGNumberList::parse(str);
    SVGPointList::parse(str);
  }
}

// --- live bindings ---------------------------------------------------------------------------------------------------

TEST(SvgBindings, LengthsAreLiveInBothDirections) {
  Doc d;
  RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
  d.set(*rect, "x", "5");
  RefPtr<SVGAnimatedLength> x = rect->x();
  EXPECT_TRUE(x == rect->x());                       // [SameObject]
  EXPECT_TRUE(x->baseVal() == x->baseVal());
  EXPECT_TRUE(x->animVal() != x->baseVal());
  RefPtr<SVGLength> base = x->baseVal();
  EXPECT_EQ(base->value(), 5.0);
  d.set(*rect, "x", "2in");
  EXPECT_EQ(base->value(), 192.0);  // the attribute drives the existing object
  EXPECT_EQ(x->animVal()->value(), 192.0);
  ExceptionState es;
  base->setValueAsString("7px", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(attrOf(*rect, "x"), String("7px"));
  base->setValue(9, es);
  EXPECT_EQ(attrOf(*rect, "x"), String("9px"));  // the unit stays
  base->newValueSpecifiedUnits(static_cast<uint16_t>(SVGLengthType::Percentage), 25, es);
  EXPECT_EQ(attrOf(*rect, "x"), String("25%"));
  // animVal is read-only.
  ExceptionState es2;
  x->animVal()->setValue(1, es2);
  EXPECT_TRUE(es2.hadException());
  EXPECT_EQ(es2.code(), DOMExceptionCode::NoModificationAllowedError);
  // A removed attribute reads as the default.
  rect->removeAttribute(AtomicString("x"));
  EXPECT_EQ(base->value(), 0.0);
}

TEST(SvgBindings, PercentagesAndEmsResolveAgainstContext) {
  Doc d;
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  d.set(*svg, "width", "200");
  d.set(*svg, "height", "100");
  d.set(*svg, "viewBox", "0 0 400 200");
  RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
  d.append(*svg, rect);
  d.set(*rect, "x", "50%");
  d.set(*rect, "y", "50%");
  d.set(*rect, "rx", "10%");
  EXPECT_EQ(rect->x()->baseVal()->value(), 200.0);  // 50% of the viewBox width 400
  EXPECT_EQ(rect->y()->baseVal()->value(), 100.0);
  EXPECT_NEAR(rect->rx()->baseVal()->value(), 40.0, 1e-9);
  d.set(*rect, "x", "2em");
  EXPECT_EQ(rect->x()->baseVal()->value(), 32.0);  // no computed style: font-size 16px
  ExceptionState es;
  rect->x()->baseVal()->setValue(64, es);
  EXPECT_EQ(attrOf(*rect, "x"), String("4em"));  // converted back through the unit
  rect->x()->baseVal()->convertToSpecifiedUnits(static_cast<uint16_t>(SVGLengthType::Px), es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(attrOf(*rect, "x"), String("64px"));
  // A detached length cannot convert units that need a context.
  RefPtr<SVGLength> detached = SVGLength::create();
  ExceptionState es3;
  detached->newValueSpecifiedUnits(static_cast<uint16_t>(SVGLengthType::Ems), 1, es3);
  detached->convertToSpecifiedUnits(static_cast<uint16_t>(SVGLengthType::Px), es3);
  EXPECT_EQ(es3.code(), DOMExceptionCode::NotSupportedError);
}

TEST(SvgBindings, ScalarsEnumsAndPairs) {
  Doc d;
  RefPtr<SVGFEGaussianBlurElement> blur = d.as<SVGFEGaussianBlurElement>("feGaussianBlur");
  d.set(*blur, "stdDeviation", "2 3");
  EXPECT_EQ(blur->stdDeviationX()->baseVal(), 2.0);
  EXPECT_EQ(blur->stdDeviationY()->baseVal(), 3.0);
  d.set(*blur, "stdDeviation", "5");
  EXPECT_EQ(blur->stdDeviationY()->baseVal(), 5.0);
  ExceptionState es;
  blur->stdDeviationX()->setBaseVal(9, es);
  EXPECT_EQ(attrOf(*blur, "stdDeviation"), String("9 5"));
  EXPECT_EQ(blur->edgeMode()->baseVal(), 3);  // none
  d.set(*blur, "edgeMode", "wrap");
  EXPECT_EQ(blur->edgeMode()->baseVal(), 2);
  blur->edgeMode()->setBaseVal(1, es);
  EXPECT_EQ(attrOf(*blur, "edgeMode"), String("duplicate"));
  ExceptionState bad;
  blur->edgeMode()->setBaseVal(0, bad);
  EXPECT_TRUE(bad.hadException());
  ExceptionState bad2;
  blur->edgeMode()->setBaseVal(4, bad2);
  EXPECT_TRUE(bad2.hadException());
  d.set(*blur, "edgeMode", "nonsense");
  EXPECT_EQ(blur->edgeMode()->baseVal(), 3);  // invalid: the default

  RefPtr<SVGStopElement> stop = d.as<SVGStopElement>("stop");
  d.set(*stop, "offset", "40%");
  EXPECT_NEAR(stop->offset()->baseVal(), 0.4, 1e-12);
  RefPtr<SVGFEConvolveMatrixElement> conv = d.as<SVGFEConvolveMatrixElement>("feConvolveMatrix");
  EXPECT_EQ(conv->orderX()->baseVal(), 3);  // default 3
  d.set(*conv, "order", "5 7");
  EXPECT_EQ(conv->orderX()->baseVal(), 5);
  EXPECT_EQ(conv->orderY()->baseVal(), 7);
  d.set(*conv, "preserveAlpha", "true");
  EXPECT_TRUE(conv->preserveAlpha()->baseVal());
}

TEST(SvgBindings, HrefFallsBackToXlink) {
  Doc d;
  RefPtr<SVGUseElement> use = d.as<SVGUseElement>("use");
  IgnoredExceptionState es;
  use->setAttributeNS(ns_names::kXLink, AtomicString("xlink:href"), AtomicString("#a"), es);
  EXPECT_EQ(use->href()->baseVal(), String("#a"));
  d.set(*use, "href", "#b");
  EXPECT_EQ(use->href()->baseVal(), String("#b"));
  use->removeAttribute(AtomicString("href"));
  EXPECT_EQ(use->href()->baseVal(), String("#a"));
  ExceptionState es2;
  use->href()->setBaseVal("#c", es2);  // writes the attribute that exists
  EXPECT_EQ(use->getAttributeNS(ns_names::kXLink, AtomicString("href")).string(), String("#c"));
}

TEST(SvgBindings, ListsOwnTheirItems) {
  Doc d;
  RefPtr<SVGTextElement> t1 = d.as<SVGTextElement>("text"), t2 = d.as<SVGTextElement>("text");
  d.set(*t1, "x", "1 2 3");
  d.set(*t2, "x", "9");
  RefPtr<SVGLengthList> l1 = t1->x()->baseVal(), l2 = t2->x()->baseVal();
  ASSERT_EQ(l1->length(), 3u);
  ExceptionState es;
  RefPtr<SVGLength> moved = l1->getItem(0, es);
  l2->appendItem(moved, es);
  EXPECT_EQ(l1->length(), 2u);
  EXPECT_EQ(attrOf(*t1, "x"), String("2 3"));
  EXPECT_EQ(attrOf(*t2, "x"), String("9 1"));
  moved->setValue(40, es);
  EXPECT_EQ(attrOf(*t2, "x"), String("9 40"));
  RefPtr<SVGLength> removed = l2->removeItem(1, es);
  removed->setValue(1, es);
  EXPECT_EQ(attrOf(*t2, "x"), String("9"));  // detached
  // Index errors.
  ExceptionState oob;
  l1->getItem(10, oob);
  EXPECT_EQ(oob.code(), DOMExceptionCode::IndexSizeError);
  ExceptionState oob2;
  l1->replaceItem(SVGLength::create(), 7, oob2);
  EXPECT_EQ(oob2.code(), DOMExceptionCode::IndexSizeError);
  // animVal lists are read-only.
  RefPtr<SVGLengthList> anim = t1->x()->animVal();
  ExceptionState ro;
  anim->clear(ro);
  EXPECT_EQ(ro.code(), DOMExceptionCode::NoModificationAllowedError);
  ExceptionState ro2;
  anim->getItem(0, ro2)->setValue(5, ro2);
  EXPECT_EQ(ro2.code(), DOMExceptionCode::NoModificationAllowedError);
  d.set(*t1, "x", "7");
  EXPECT_EQ(anim->length(), 1u);
  // initialize / clear write the attribute.
  l1->initialize(SVGLength::create({3, SVGLengthType::Px}), es);
  EXPECT_EQ(attrOf(*t1, "x"), String("3px"));
  l1->clear(es);
  EXPECT_EQ(attrOf(*t1, "x"), String(""));
}

TEST(SvgBindings, TransformListWritesBack) {
  Doc d;
  RefPtr<SVGGElement> g = d.as<SVGGElement>("g");
  d.set(*g, "transform", "translate(10 20) rotate(45 5 5)");
  RefPtr<SVGTransformList> list = g->transform()->baseVal();
  ASSERT_EQ(list->length(), 2u);
  ExceptionState es;
  list->getItem(0, es)->setScale(2, 3, es);
  EXPECT_EQ(attrOf(*g, "transform"), String("scale(2 3) rotate(45 5 5)"));
  EXPECT_NEAR(list->getItem(0, es)->matrix()->a(), 2, 1e-12);
  RefPtr<SVGTransform> total = list->consolidate(es);
  ASSERT_TRUE(total != nullptr);
  EXPECT_EQ(list->length(), 1u);
  EXPECT_EQ(attrOf(*g, "transform").toUtf8().rfind("matrix(", 0), 0u);
  EXPECT_NEAR(g->localTransform().e, total->affine().e, 1e-4);  // the attribute carries six significant digits
  EXPECT_NEAR(g->localTransform().a, total->affine().a, 1e-4);
  d.set(*g, "transform", "rotate(10");
  EXPECT_EQ(list->length(), 0u);
  EXPECT_TRUE(g->localTransform().isIdentity());
}

TEST(SvgBindings, DetachedWhenElementDies) {
  RefPtr<SVGAnimatedLength> kept;
  RefPtr<SVGLength> base;
  {
    Doc d;
    RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
    kept = rect->width();
    base = kept->baseVal();
    d.set(*rect, "width", "10");
    EXPECT_EQ(base->value(), 10.0);
  }
  ExceptionState es;
  base->setValue(20, es);  // the element is gone: no write, no crash
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(base->value(), 20.0);
}

TEST(SvgBindings, MarkerOrient) {
  Doc d;
  RefPtr<SVGMarkerElement> m = d.as<SVGMarkerElement>("marker");
  EXPECT_EQ(m->orientType()->baseVal(), 2);
  d.set(*m, "orient", "auto-start-reverse");
  EXPECT_EQ(m->orientType()->baseVal(), 3);
  d.set(*m, "orient", "45deg");
  EXPECT_EQ(m->orientAngle()->baseVal()->value(), 45.0);
  m->setOrientToAuto();
  EXPECT_EQ(m->orient(), String("auto"));
  EXPECT_EQ(m->orientType()->baseVal(), 1);
  ExceptionState es;
  m->orientType()->setBaseVal(3, es);
  EXPECT_EQ(attrOf(*m, "orient"), String("auto-start-reverse"));
  m->orientAngle()->baseVal()->setValue(20, es);
  EXPECT_EQ(attrOf(*m, "orient"), String("20"));
  EXPECT_EQ(m->orientType()->baseVal(), 2);
}

// --- presentation attributes and conditional processing ---------------------------------------------------------------

TEST(SvgElementsMore, PresentationAttributeHints) {
  Doc d;
  struct Collector : dom::PresentationalHintCollector {
    void add(const char* property, const String& value) override { seen.push_back(std::string(property) + "=" + value.toUtf8()); }
    std::vector<std::string> seen;
    bool has(const std::string& s) const { return std::find(seen.begin(), seen.end(), s) != seen.end(); }
  };
  RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
  d.set(*rect, "stroke-width", "3");
  d.set(*rect, "font-size", " 12 ");
  d.set(*rect, "fill", "red");
  d.set(*rect, "width", "50%");
  d.set(*rect, "x", "7");
  d.set(*rect, "cx", "9");  // not a geometry property of rect
  d.set(*rect, "stroke-dasharray", "5, 3");
  Collector c;
  rect->collectPresentationalHints(c);
  EXPECT_TRUE(c.has("stroke-width=3px"));  // unitless lengths get px (SVGAttribute mode)
  EXPECT_TRUE(c.has("font-size=12px"));
  EXPECT_TRUE(c.has("fill=red"));
  EXPECT_TRUE(c.has("width=50%"));
  EXPECT_TRUE(c.has("x=7px"));
  EXPECT_TRUE(c.has("stroke-dasharray=5, 3"));
  EXPECT_FALSE(c.has("cx=9px"));
  RefPtr<SVGPathElement> path = d.as<SVGPathElement>("path");
  d.set(*path, "d", "M0 0 L\"10\\ 10");
  Collector pc;
  path->collectPresentationalHints(pc);
  ASSERT_EQ(pc.seen.size(), 1u);
  EXPECT_EQ(pc.seen[0], std::string("d=path(\"M0 0 L\\\"10\\\\ 10\")"));  // quoted and escaped
  EXPECT_TRUE(rect->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("ry"))));
  EXPECT_FALSE(path->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("ry"))));
  EXPECT_TRUE(path->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("d"))));
  EXPECT_FALSE(rect->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("viewBox"))));
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  EXPECT_TRUE(svg->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("width"))));
}

TEST(SvgElementsMore, ConditionalProcessingAndSwitch) {
  Doc d;
  RefPtr<SVGSwitchElement> sw = d.as<SVGSwitchElement>("switch");
  RefPtr<SVGElement> a = d.make("rect"), b = d.make("rect"), c = d.make("circle");
  d.set(*a, "systemLanguage", "de, fr");
  d.set(*b, "requiredExtensions", "http://example.org/ext");
  d.append(*sw, a);
  d.append(*sw, b);
  d.append(*sw, c);
  EXPECT_FALSE(a->passesConditionalProcessing());
  EXPECT_FALSE(b->passesConditionalProcessing());
  EXPECT_TRUE(c->passesConditionalProcessing());
  EXPECT_TRUE(sw->selectedChild() == c.get());
  d.set(*a, "systemLanguage", "en");
  EXPECT_TRUE(sw->selectedChild() == a.get());
  d.set(*a, "systemLanguage", "EN-us");
  EXPECT_TRUE(sw->selectedChild() == a.get());
}

TEST(SvgElementsMore, ViewBoxTransforms) {
  gfx::DoubleRect vb(0, 0, 10, 20);
  auto m = viewBoxTransform(vb, {SVGAlign::XMaxYMid, SVGMeetOrSlice::Meet}, 100, 100);
  EXPECT_EQ(m.a, 5.0);
  EXPECT_EQ(m.e, 50.0);
  EXPECT_EQ(m.f, 0.0);
  auto none = viewBoxTransform(vb, {SVGAlign::None, SVGMeetOrSlice::Meet}, 100, 100);
  EXPECT_EQ(none.a, 10.0);
  EXPECT_EQ(none.d, 5.0);
  auto slice = viewBoxTransform(vb, {SVGAlign::XMinYMin, SVGMeetOrSlice::Slice}, 100, 100);
  EXPECT_EQ(slice.a, 10.0);
  EXPECT_EQ(slice.f, 0.0);
  auto mid = viewBoxTransform(gfx::DoubleRect(5, 5, 10, 10), {SVGAlign::XMidYMid, SVGMeetOrSlice::Meet}, 40, 20);
  EXPECT_EQ(mid.a, 2.0);
  EXPECT_EQ(mid.e, 0.0);  // free space 20 / 2 = 10, minus the viewBox origin 5 * 2
  EXPECT_EQ(mid.f, -10.0);
  EXPECT_TRUE(viewBoxTransform(gfx::DoubleRect(0, 0, 0, 5), {}, 10, 10).isIdentity());  // an empty viewBox disables the mapping
  EXPECT_TRUE(viewBoxTransform(vb, {}, 0, 10).isIdentity());
}

TEST(SvgElementsMore, CTMThroughViewportsAndBridge) {
  Doc d;
  RefPtr<SVGSVGElement> outer = d.as<SVGSVGElement>("svg");
  d.set(*outer, "width", "200");
  d.set(*outer, "height", "100");
  d.set(*outer, "viewBox", "0 0 100 50");
  RefPtr<SVGSVGElement> inner = d.as<SVGSVGElement>("svg");
  d.set(*inner, "x", "10");
  d.set(*inner, "y", "20");
  d.set(*inner, "width", "50");
  d.set(*inner, "height", "50");
  d.set(*inner, "viewBox", "0 0 100 100");
  RefPtr<SVGGElement> g = d.as<SVGGElement>("g");
  d.set(*g, "transform", "translate(4 4)");
  RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
  d.append(*outer, inner);
  d.append(*inner, g);
  d.append(*g, rect);
  RefPtr<dom::DOMMatrix> m = rect->getCTM();
  EXPECT_NEAR(m->a(), 0.5, 1e-12);
  EXPECT_NEAR(m->e(), 10 + 0.5 * 4, 1e-12);
  EXPECT_NEAR(m->f(), 20 + 0.5 * 4, 1e-12);
  RefPtr<dom::DOMMatrix> screen = rect->getScreenCTM();  // up through the outer viewBox (scale 2)
  EXPECT_NEAR(screen->a(), 1.0, 1e-12);
  EXPECT_NEAR(screen->e(), 2 * (10 + 2), 1e-12);
  EXPECT_NEAR(outer->getCTM()->a(), 2.0, 1e-12);
  EXPECT_NEAR(inner->getCTM()->a(), 0.5 * 2, 1e-12);  // the nested viewport's own mapping, up to the outer svg
  // A layout bridge replaces the fallbacks.
  struct Bridge : SVGLayoutBridge {
    std::optional<gfx::DoubleRect> boundingBox(const SVGGraphicsElement&, const SVGBoundingBoxOptions& o) override {
      return gfx::DoubleRect(1, 2, o.stroke ? 30 : 3, 4);
    }
    std::optional<gfx::AffineTransform> screenCTM(const SVGGraphicsElement&) override { return gfx::AffineTransform(1, 0, 0, 1, 100, 200); }
    std::optional<gfx::DoubleSize> viewportSize(const SVGSVGElement&) override { return gfx::DoubleSize(400, 400); }
  } bridge;
  setSVGLayoutBridge(&bridge);
  EXPECT_EQ(rect->getBBox({})->width(), 3.0);
  SVGBoundingBoxOptions stroke;
  stroke.stroke = true;
  EXPECT_EQ(rect->getBBox(stroke)->width(), 30.0);
  EXPECT_EQ(rect->getScreenCTM()->e(), 100.0);
  setSVGLayoutBridge(nullptr);
  EXPECT_EQ(rect->getBBox({})->width(), 0.0);  // the fallback again
}

TEST(SvgElementsMore, ContainerBoundingBox) {
  Doc d;
  RefPtr<SVGGElement> g = d.as<SVGGElement>("g");
  RefPtr<SVGRectElement> a = d.as<SVGRectElement>("rect"), b = d.as<SVGRectElement>("rect");
  RefPtr<SVGDefsElement> defs = d.as<SVGDefsElement>("defs");
  RefPtr<SVGRectElement> hidden = d.as<SVGRectElement>("rect"), none = d.as<SVGRectElement>("rect");
  for (auto* r : {a.get(), b.get(), hidden.get(), none.get()}) {
    d.set(*r, "width", "10");
    d.set(*r, "height", "10");
  }
  d.set(*b, "x", "30");
  d.set(*b, "transform", "translate(0 5)");
  d.set(*hidden, "x", "500");
  d.set(*none, "x", "900");
  d.set(*none, "display", "none");
  d.append(*g, a);
  d.append(*g, b);
  d.append(*g, defs);
  d.append(*defs, hidden);
  d.append(*g, none);
  RefPtr<dom::DOMRect> box = g->getBBox();
  EXPECT_EQ(box->x(), 0.0);
  EXPECT_EQ(box->width(), 40.0);
  EXPECT_EQ(box->height(), 15.0);  // 0..10 and 5..15
}

// --- <use> -------------------------------------------------------------------------------------------------------------

namespace {
SVGElement* instanceRoot(SVGUseElement& use) {
  dom::ShadowRoot* root = use.userAgentShadowRoot();
  dom::Element* e = root ? dom::ElementTraversal::firstWithin(*root) : nullptr;
  return e ? static_cast<SVGElement*>(e) : nullptr;
}
}  // namespace

TEST(SvgUse, InstantiatesTargetAndFollowsChanges) {
  Doc d;
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  IgnoredExceptionState es0;
  d.doc->appendChild(svg, es0);
  RefPtr<SVGGElement> defs = d.as<SVGGElement>("g");
  RefPtr<SVGRectElement> rect = d.as<SVGRectElement>("rect");
  d.set(*rect, "id", "r");
  d.set(*rect, "width", "10");
  d.set(*rect, "height", "10");
  d.set(*rect, "fill", "red");
  RefPtr<SVGUseElement> use = d.as<SVGUseElement>("use");
  d.set(*use, "href", "#r");
  d.set(*use, "x", "5");
  d.append(*svg, use);  // forward reference: the target does not exist yet
  EXPECT_TRUE(instanceRoot(*use) == nullptr);
  d.append(*svg, defs);
  d.append(*defs, rect);
  use->updateInstanceTree();
  SVGElement* inst = instanceRoot(*use);
  ASSERT_TRUE(inst != nullptr);
  EXPECT_TRUE(dynamic_cast<SVGRectElement*>(inst) != nullptr);
  EXPECT_TRUE(inst != rect.get());
  EXPECT_TRUE(inst->correspondingElement() == rect.get());
  EXPECT_EQ(attrOf(*inst, "fill"), String("red"));
  EXPECT_TRUE(inst->isInShadowTree());
  EXPECT_EQ(use->getBBox()->width(), 10.0);
  EXPECT_NEAR(use->localTransform().e, 5, 1e-12);
  // Changing the target re-instantiates.
  d.set(*rect, "width", "25");
  use->updateInstanceTree();
  EXPECT_EQ(use->getBBox()->width(), 25.0);
  // A missing reference clears the instance.
  d.set(*use, "href", "#nothing");
  use->updateInstanceTree();
  EXPECT_TRUE(instanceRoot(*use) == nullptr);
  d.set(*use, "href", "#r");
  use->updateInstanceTree();
  EXPECT_TRUE(instanceRoot(*use) != nullptr);
  // The use outside the document releases its instance.
  IgnoredExceptionState es;
  svg->removeChild(*use, es);
  EXPECT_TRUE(instanceRoot(*use) == nullptr);
}

TEST(SvgUse, SymbolBecomesSvgAndCyclesAreBroken) {
  Doc d;
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  IgnoredExceptionState es0;
  d.doc->appendChild(svg, es0);
  RefPtr<SVGSymbolElement> sym = d.as<SVGSymbolElement>("symbol");
  d.set(*sym, "id", "s");
  d.set(*sym, "viewBox", "0 0 10 10");
  RefPtr<SVGRectElement> r = d.as<SVGRectElement>("rect");
  d.set(*r, "width", "10");
  d.set(*r, "height", "10");
  d.append(*sym, r);
  d.append(*svg, sym);
  RefPtr<SVGUseElement> use = d.as<SVGUseElement>("use");
  d.set(*use, "href", "#s");
  d.set(*use, "width", "40");
  d.set(*use, "height", "30");
  d.append(*svg, use);
  use->updateInstanceTree();
  SVGElement* inst = instanceRoot(*use);
  ASSERT_TRUE(inst != nullptr);
  auto* instSvg = dynamic_cast<SVGSVGElement*>(inst);
  ASSERT_TRUE(instSvg != nullptr);
  EXPECT_EQ(attrOf(*instSvg, "viewBox"), String("0 0 10 10"));
  EXPECT_EQ(attrOf(*instSvg, "width"), String("40"));  // the use's size overrides
  EXPECT_TRUE(dynamic_cast<SVGRectElement*>(inst->firstElementChild()) != nullptr);

  // a -> b -> a, and a use inside the element it references.
  RefPtr<SVGUseElement> a = d.as<SVGUseElement>("use"), b = d.as<SVGUseElement>("use");
  d.set(*a, "id", "a");
  d.set(*b, "id", "b");
  d.set(*a, "href", "#b");
  d.set(*b, "href", "#a");
  d.append(*svg, a);
  d.append(*svg, b);
  a->updateInstanceTree();
  b->updateInstanceTree();
  EXPECT_TRUE(instanceRoot(*a) == nullptr);
  EXPECT_TRUE(instanceRoot(*b) == nullptr);
  RefPtr<SVGGElement> g = d.as<SVGGElement>("g");
  d.set(*g, "id", "g");
  RefPtr<SVGUseElement> self = d.as<SVGUseElement>("use");
  d.set(*self, "href", "#g");
  d.append(*svg, g);
  d.append(*g, self);
  self->updateInstanceTree();
  EXPECT_TRUE(instanceRoot(*self) == nullptr);
}

TEST(SvgUse, NestingExplosionIsBounded) {
  Doc d;
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  IgnoredExceptionState es0;
  d.doc->appendChild(svg, es0);
  RefPtr<SVGGElement> base = d.as<SVGGElement>("g");
  d.set(*base, "id", "l0");
  d.append(*base, d.make("rect"));
  d.append(*svg, base);
  for (int i = 1; i <= 24; ++i) {
    RefPtr<SVGGElement> level = d.as<SVGGElement>("g");
    std::string id = "l" + std::to_string(i), prev = "#l" + std::to_string(i - 1);
    d.set(*level, "id", id.c_str());
    for (int k = 0; k < 3; ++k) {
      RefPtr<SVGUseElement> u = d.as<SVGUseElement>("use");
      d.set(*u, "href", prev.c_str());
      d.append(*level, u);
    }
    d.append(*svg, level);
  }
  RefPtr<SVGUseElement> top = d.as<SVGUseElement>("use");
  d.set(*top, "href", "#l24");
  d.append(*svg, top);  // 3^24 instances would be unbounded without the limits
  top->updateInstanceTree();
  size_t count = 0;
  for (dom::ShadowRoot* root = top->userAgentShadowRoot(); root;) {
    for (dom::Node* n = root->firstChild(); n; n = dom::NodeTraversal::next(*n, root)) ++count;
    break;
  }
  EXPECT_TRUE(count < 100000u);
}

// --- robustness ------------------------------------------------------------------------------------------------------

TEST(SvgRobustness, HostileAttributesOnEveryElement) {
  Doc d;
  const char* kTags[] = {"svg", "g", "defs", "symbol", "use", "switch", "a", "image", "foreignObject", "rect", "circle", "ellipse", "line",
                         "polyline", "polygon", "path", "text", "tspan", "textPath", "clipPath", "mask", "pattern", "marker",
                         "linearGradient", "radialGradient", "stop", "view", "filter", "feBlend", "feColorMatrix", "feComponentTransfer",
                         "feComposite", "feConvolveMatrix", "feDiffuseLighting", "feDisplacementMap", "feDropShadow", "feFlood",
                         "feGaussianBlur", "feImage", "feMerge", "feMorphology", "feOffset", "feSpecularLighting", "feTile",
                         "feTurbulence", "style", "script", "animate", "set", "animateTransform", "animateMotion", "mpath"};
  const char* kAttrs[] = {"x", "y", "width", "height", "cx", "cy", "r", "rx", "ry", "x1", "y1", "x2", "y2", "d", "points", "viewBox",
                          "preserveAspectRatio", "transform", "href", "orient", "offset", "stdDeviation", "order", "values", "rotate",
                          "dx", "dy", "textLength", "systemLanguage", "requiredExtensions", "gradientTransform", "patternTransform",
                          "markerWidth", "tableValues", "kernelMatrix", "pathLength", "stroke-width", "dur"};
  const char* kValues[] = {"", " ", "0", "-1", "1e999", "NaN", "100%", "1 2 3 4 5 6 7 8 9", "translate(", "M 1e999 1e-999 z z", "#a",
                           "auto", "xMaxYMax slice slice", "1,,2", "\xE2\x98\x83", "99999999999999999999", "-0", ".", "1e", "rotate(1 2)"};
  std::mt19937 rng(11);
  RefPtr<SVGSVGElement> svg = d.as<SVGSVGElement>("svg");
  IgnoredExceptionState es0;
  d.doc->appendChild(svg, es0);
  for (const char* tag : kTags) {
    RefPtr<SVGElement> e = d.make(tag);
    d.append(*svg, e);
    for (int i = 0; i < 40; ++i) {
      d.set(*e, kAttrs[rng() % (sizeof kAttrs / sizeof *kAttrs)], kValues[rng() % (sizeof kValues / sizeof *kValues)]);
      if (auto* g = dynamic_cast<SVGGraphicsElement*>(e.get())) {
        g->getBBox();
        g->getCTM();
        g->getScreenCTM();
        g->transform()->baseVal()->consolidate();
        if (auto* geo = dynamic_cast<SVGGeometryElement*>(g)) {
          geo->getTotalLength();
          geo->getPointAtLength(1e300);
          geo->isPointInFill({1, 1, 0, 1});
          geo->isPointInStroke({1, 1, 0, 1});
        }
      }
      if (auto* use = dynamic_cast<SVGUseElement*>(e.get())) use->updateInstanceTree();
      if (auto* t = dynamic_cast<SVGTextContentElement*>(e.get())) t->getNumberOfChars();
      if (auto* s = dynamic_cast<SVGSVGElement*>(e.get())) {
        s->usedSize();
        s->viewportTransform();
      }
      e->viewBox()->baseVal();
      e->preserveAspectRatio()->baseVal();
      e->systemLanguage()->items();
      e->passesConditionalProcessing();
    }
  }
}

TEST(SvgRobustness, ListOperationsWithBadIndices) {
  RefPtr<SVGNumberList> list = SVGNumberList::parse("1 2 3");
  ExceptionState es;
  for (unsigned i : {0u, 1u, 3u, 4u, 0xFFFFFFFFu}) {
    ExceptionState e1, e2, e3;
    list->getItem(i, e1);
    list->replaceItem(SVGNumber::create(1), i, e2);
    list->insertItemBefore(SVGNumber::create(2), i, e3);
  }
  while (list->length()) {
    ExceptionState e;
    list->removeItem(0, e);
  }
  ExceptionState e;
  list->removeItem(0, e);
  EXPECT_EQ(e.code(), DOMExceptionCode::IndexSizeError);
}

// Wave-0 contract tests of the svg module: element creation through the namespace factory, DOM value types,
// attribute parsers and the stub-level geometry (docs/design/svg.md §2).
#include "dom/document.h"
#include "framework/test.h"
#include "generated/dom/element_names.h"
#include "svg/animation/smil_timeline.h"
#include "svg/dom_types/svg_animated.h"
#include "svg/elements/svg_element.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/filters/svg_filter.h"
#include "svg/parsing/svg_parsing.h"
#include "svg/registration.h"
#include "svg/svg_image.h"

using namespace web;
using namespace web::svg;

namespace {
struct Fixture {
  Fixture() : doc(dom::Document::createHTML()) { registerSVGElements(); }
  RefPtr<dom::Element> create(const char* local) {
    IgnoredExceptionState es;
    return doc->createElementNS(ns_names::kSVG, AtomicString(local), es);
  }
  void set(const RefPtr<dom::Element>& e, std::initializer_list<std::pair<const char*, const char*>> attributes) {
    IgnoredExceptionState es;
    for (const auto& [name, value] : attributes) e->setAttribute(AtomicString(name), AtomicString(value), es);
  }
  template <typename T>
  T* as(const RefPtr<dom::Element>& e) { return dynamic_cast<T*>(e.get()); }
  RefPtr<dom::Document> doc;
};
}  // namespace

TEST(SvgElements, CreateElementNSYieldsSVGElements) {
  Fixture f;
  RefPtr<dom::Element> rect = f.create("rect");
  ASSERT_TRUE(rect != nullptr);
  EXPECT_TRUE(rect->isSVGElement());
  EXPECT_TRUE(f.as<SVGElement>(rect) != nullptr);
  EXPECT_TRUE(f.as<SVGRectElement>(rect) != nullptr);
  EXPECT_TRUE(f.as<SVGGeometryElement>(rect) != nullptr);
  EXPECT_TRUE(f.as<SVGSVGElement>(f.create("svg")) != nullptr);
  EXPECT_TRUE(f.as<SVGFEGaussianBlurElement>(f.create("feGaussianBlur")) != nullptr);
  EXPECT_TRUE(f.as<SVGForeignObjectElement>(f.create("foreignObject")) != nullptr);
  // Unknown names in the SVG namespace are plain SVGElements (SVG 2 §5.5).
  RefPtr<dom::Element> unknown = f.create("frobnicate");
  EXPECT_TRUE(unknown->isSVGElement());
  EXPECT_TRUE(f.as<SVGRectElement>(unknown) == nullptr);
  IgnoredExceptionState es;
  EXPECT_FALSE(f.doc->createElement(AtomicString("div"), es)->isSVGElement());
}

TEST(SvgElements, OwnerSVGElementAndPresentationHints) {
  Fixture f;
  RefPtr<dom::Element> svg = f.create("svg"), g = f.create("g"), rect = f.create("rect");
  IgnoredExceptionState es;
  svg->appendChild(g, es);
  g->appendChild(rect, es);
  EXPECT_EQ(static_cast<SVGElement&>(*rect).ownerSVGElement(), static_cast<SVGSVGElement*>(svg.get()));
  EXPECT_TRUE(static_cast<SVGElement&>(*svg).ownerSVGElement() == nullptr);
  rect->setAttribute(AtomicString("fill"), AtomicString("red"), es);
  rect->setAttribute(AtomicString("width"), AtomicString("10"), es);
  g->setAttribute(AtomicString("width"), AtomicString("10"), es);
  EXPECT_TRUE(rect->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("fill"))));
  EXPECT_TRUE(rect->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("width"))));
  EXPECT_FALSE(g->isPresentationAttribute(dom::QualifiedName::attribute(AtomicString("width"))));
  struct Collector : dom::PresentationalHintCollector {
    void add(const char* property, const String& value) override { seen.push_back(std::string(property) + "=" + value.toUtf8()); }
    std::vector<std::string> seen;
  } collector;
  rect->collectPresentationalHints(collector);
  ASSERT_EQ(collector.seen.size(), 2u);
  EXPECT_EQ(collector.seen[0], "fill=red");
}

TEST(SvgElements, ShapeGeometry) {
  Fixture f;
  RefPtr<dom::Element> rect = f.create("rect"), line = f.create("line"), circle = f.create("circle");
  f.set(rect, {{"x", "5"}, {"y", "6"}, {"width", "20"}, {"height", "10"}});
  auto* r = f.as<SVGRectElement>(rect);
  RefPtr<dom::DOMRect> box = r->getBBox();
  EXPECT_NEAR(box->x(), 5, 0.01);
  EXPECT_NEAR(box->width(), 20, 0.01);
  EXPECT_NEAR(box->height(), 10, 0.01);
  EXPECT_TRUE(r->isPointInFill({10, 10, 0, 1}));
  EXPECT_FALSE(r->isPointInFill({50, 10, 0, 1}));
  f.set(line, {{"x1", "0"}, {"y1", "0"}, {"x2", "30"}, {"y2", "40"}});
  auto* l = f.as<SVGLineElement>(line);
  EXPECT_NEAR(l->getTotalLength(), 50, 0.01);
  EXPECT_NEAR(l->getPointAtLength(25)->x(), 15, 0.01);
  EXPECT_NEAR(l->getPointAtLength(500)->y(), 40, 0.01);
  f.set(circle, {{"r", "0"}});
  EXPECT_TRUE(f.as<SVGCircleElement>(circle)->toPath().isEmpty());  // r=0 disables rendering (§9.3)
}

TEST(SvgElements, TransformsAndCTM) {
  Fixture f;
  RefPtr<dom::Element> svg = f.create("svg"), g = f.create("g"), rect = f.create("rect");
  IgnoredExceptionState es;
  svg->appendChild(g, es);
  g->appendChild(rect, es);
  g->setAttribute(AtomicString("transform"), AtomicString("translate(10 20) scale(2)"), es);
  rect->setAttribute(AtomicString("transform"), AtomicString("translate(1,1)"), es);
  RefPtr<dom::DOMMatrix> ctm = f.as<SVGRectElement>(rect)->getCTM();
  EXPECT_NEAR(ctm->a(), 2, 1e-9);
  EXPECT_NEAR(ctm->e(), 12, 1e-9);
  EXPECT_NEAR(ctm->f(), 22, 1e-9);
  // An invalid list is an empty list.
  g->setAttribute(AtomicString("transform"), AtomicString("translate(1"), es);
  EXPECT_TRUE(f.as<SVGGElement>(g)->localTransform().isIdentity());
}

TEST(SvgElements, SvgRootApi) {
  Fixture f;
  RefPtr<dom::Element> element = f.create("svg");
  auto* svg = f.as<SVGSVGElement>(element);
  EXPECT_EQ(svg->getCurrentTime(), 0.0);
  svg->pauseAnimations();
  EXPECT_TRUE(svg->animationsPaused());
  svg->timeline().tick(1.0);
  EXPECT_EQ(svg->getCurrentTime(), 0.0);
  svg->setCurrentTime(2.5);
  EXPECT_EQ(svg->getCurrentTime(), 2.5);
  svg->unpauseAnimations();
  svg->timeline().tick(0.5);
  EXPECT_EQ(svg->getCurrentTime(), 3.0);
  svg->setCurrentTime(-1);
  EXPECT_EQ(svg->getCurrentTime(), 0.0);
  IgnoredExceptionState es;
  svg->setAttribute(AtomicString("viewBox"), AtomicString("0 0 40 20"), es);
  EXPECT_EQ(svg->viewBox()->baseVal()->width(), 40.0);
  EXPECT_EQ(svg->createSVGTransform()->type(), 1);
}

TEST(SvgDomTypes, LengthAngleTransformLists) {
  ExceptionState es;
  RefPtr<SVGLength> len = SVGLength::create();
  len->setValueAsString("1in", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(len->value(), 96.0);
  len->convertToSpecifiedUnits(static_cast<uint16_t>(SVGLengthType::Pt), es);
  EXPECT_NEAR(len->valueInSpecifiedUnits(), 72, 1e-9);
  len->setValueAsString("12.5px", es);
  EXPECT_EQ(len->valueAsString(), String("12.5px"));
  len->setValueAsString("bogus", es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  RefPtr<SVGAngle> angle = SVGAngle::create();
  angle->setValueAsString("180deg", es);
  angle->convertToSpecifiedUnits(static_cast<uint16_t>(SVGAngleType::Rad), es);
  EXPECT_NEAR(angle->valueInSpecifiedUnits(), 3.14159265358979, 1e-9);

  RefPtr<SVGTransformList> list = SVGTransformList::parse("translate(5) rotate(90) skewX(0)");
  ASSERT_EQ(list->length(), 3u);
  RefPtr<SVGTransform> total = list->consolidate();
  EXPECT_EQ(list->length(), 1u);
  EXPECT_NEAR(total->affine().e, 5, 1e-9);
  EXPECT_NEAR(total->affine().b, 1, 1e-9);
  list->getItem(7, es);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);

  RefPtr<SVGLengthList> lengths = SVGLengthList::parse("1, 2px 3%");
  EXPECT_EQ(lengths->length(), 3u);
  EXPECT_EQ(SVGNumberList::parse("1 2 x")->length(), 0u);
  EXPECT_EQ(SVGPointList::parse("1,2 3,4 5")->length(), 2u);
}

TEST(SvgParsing, Grammars) {
  double n;
  EXPECT_TRUE(parseNumber(u" -1.5e2 ", n));
  EXPECT_EQ(n, -150.0);
  EXPECT_FALSE(parseNumber(u"1.5x", n));
  gfx::DoubleRect vb;
  EXPECT_TRUE(parseViewBox(u"0,0 100 50", vb));
  EXPECT_EQ(vb.width, 100.0);
  EXPECT_FALSE(parseViewBox(u"0 0 -1 5", vb));
  SVGPreserveAspectRatioValue par;
  EXPECT_TRUE(parsePreserveAspectRatio(u"xMinYMax slice", par));
  EXPECT_TRUE(par.align == SVGAlign::XMinYMax && par.meetOrSlice == SVGMeetOrSlice::Slice);
  EXPECT_FALSE(parsePreserveAspectRatio(u"middle", par));
  std::vector<ParsedTransform> transforms;
  EXPECT_TRUE(parseTransformList(u"matrix(1 0 0 1 5 6),scale(2)", transforms));
  EXPECT_EQ(transforms.size(), 2u);
  EXPECT_FALSE(parseTransformList(u"scale()", transforms));
  // Truncation sweep: no prefix of a valid value crashes any parser.
  const std::u16string sample = u"translate(10,20) rotate(45 5 5) M10 20C1 2 3 4 5 6zA 1 1 0 1 0 5 5";
  for (size_t i = 0; i <= sample.size(); ++i) {
    StringView v(sample.data(), i);
    std::vector<ParsedTransform> t;
    std::vector<double> d;
    gfx::Path p;
    parseTransformList(v, t);
    parseNumberList(v, d);
    parsePathData(v, p);
  }
}

TEST(SvgParsing, PathData) {
  TEST_SKIP_UNTIL("gfx-raster-core");  // gfx::Path::parseSvgPathData is a wave-0 stub
  gfx::Path path;
  EXPECT_TRUE(parsePathData(u"M0 0 L10 0 L10 10 Z", path));
  EXPECT_FALSE(path.isEmpty());
  EXPECT_FALSE(parsePathData(u"M0 0 L10", path));
}

TEST(SvgModule, FilterAndImageStubs) {
  Fixture f;
  gfx::FilterOp op = makeReferenceFilterOp(RefPtr<SVGFilterElement>(f.as<SVGFilterElement>(f.create("filter"))));
  EXPECT_TRUE(op.kind == gfx::FilterOp::Kind::Reference);
  gfx::Bitmap source(4, 4);
  EXPECT_TRUE(op.reference->apply(source, gfx::Rect(0, 0, 4, 4), 1) == nullptr);
  std::string svg = "<svg xmlns='http://www.w3.org/2000/svg'/>";
  RefPtr<SVGImage> image = SVGImage::create(asBytes(svg), url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(image != nullptr);
  EXPECT_EQ(*image->intrinsicSize().width, 300.f);
  EXPECT_TRUE(SVGImage::create(asBytes("not svg"), url::URL::parse(std::string_view("about:blank"))) == nullptr);
}

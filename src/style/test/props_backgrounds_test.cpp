// props-backgrounds-borders tests: the Chrome probe (tests/probes/props-backgrounds-borders, WORKPLAN §6) comparing
// parse (CSS.supports), specified-value serialization and the computed value of every owned property, plus focused
// unit tests of the converters, the StyleImage classes and hostile-input sweeps.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "css/parser/tokenizer.h"
#include "css/values/image_value.h"
#include "loader/resource_loader.h"
#include "style/style_engine.h"
#include "style/types/backgrounds.h"
#include "style/types/image.h"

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
    engine->recalcStyle();
  }
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  void setStyle(const std::string& css) {
    el("t")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString(String::fromUtf8(css)));
    engine->recalcStyle();
  }
  std::string computed(const std::string& property, const char* id = "t") const {
    dom::Element* e = el(id);
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*e, String());
    return d->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
  const ComputedStyle& style(const char* id = "t") const { return *el(id)->computedStyle(); }
};

std::vector<std::vector<std::string>> probeRows(const std::string& file, size_t cells) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/props-backgrounds-borders/" + file);
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
  if (!json || !json->isString()) return rows;
  std::string all = json->asString();
  size_t start = 0;
  while (start <= all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    std::string line = all.substr(start, end - start);
    std::vector<std::string> row;
    size_t s = 0;
    while (true) {
      size_t t = line.find('\t', s);
      row.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
      if (t == std::string::npos) break;
      s = t + 1;
    }
    if (row.size() == cells) rows.push_back(row);
    start = end + 1;
  }
  return rows;
}

// el.style.setProperty(name, value); el.style.getPropertyValue(name).
std::string specified(const std::string& name, const std::string& value) {
  String n = String::fromUtf8(name);
  css::PropertyId id = css::parsablePropertyId(n.view(), false);
  if (id == css::PropertyId::Invalid) return "";
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(ctx.mode);
  AtomicString custom(n.view());
  set->setFromString(id, custom, String::fromUtf8(value).view(), false, ctx);
  return set->getPropertyValue(id).toUtf8();
}

// "@expand:<shorthand>" rows: the longhands a shorthand declaration expands to, "name=value" joined with ";" (sorted: Chrome's
// declaration order for `border` and the logical shorthands differs from the registry's).
std::string expansion(const std::string& shorthand, const std::string& value) {
  String n = String::fromUtf8(shorthand);
  css::PropertyId id = css::parsablePropertyId(n.view(), false);
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(ctx.mode);
  set->setFromString(id, AtomicString(n.view()), String::fromUtf8(value).view(), false, ctx);
  std::vector<std::string> parts;
  for (size_t i = 0; i < set->size(); ++i) {
    css::PropertyId l = set->at(i).id;
    parts.push_back(std::string(css::cssomPropertyName(l)) + "=" + set->getPropertyValue(l).toUtf8());
  }
  std::sort(parts.begin(), parts.end());
  std::string out;
  for (const std::string& p : parts) out += (out.empty() ? "" : ";") + p;
  return out;
}

std::string sortedParts(const std::string& joined) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= joined.size()) {
    size_t end = joined.find(';', start);
    if (end == std::string::npos) end = joined.size();
    parts.push_back(joined.substr(start, end - start));
    start = end + 1;
  }
  std::sort(parts.begin(), parts.end());
  std::string out;
  for (const std::string& p : parts) out += (out.empty() ? "" : ";") + p;
  return out;
}

}  // namespace

TEST(PropsBackgroundsBorders, ChromeProbe) {
  auto rows = probeRows("chrome.json", 6);
  ASSERT_GE(rows.size(), 2000u);
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  size_t exact[3] = {0, 0, 0}, total = 0;
  for (const auto& row : rows) {
    const std::string& name = row[0];
    const std::string& value = row[1];
    if (name.rfind("@expand:", 0) == 0) {
      std::string got = expansion(name.substr(8), value), want = sortedParts(row[4]);
      ++total;
      ++exact[0];
      ++exact[2];
      exact[1] += got == want;
      if (got != want) std::printf("  mismatch: %s: %s\n      specified got \"%s\", chrome \"%s\"\n", name.c_str(), value.c_str(), got.c_str(), want.c_str());
      continue;
    }
    std::string supports = css::supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view()) ? "true" : "false";
    std::string spec = specified(name, value);
    // The element is styled as Chrome's probe: cssText = prelude, then setProperty (an invalid value is ignored).
    std::string css = row[2];
    if (!css.empty() && css.back() != ';') css += ';';
    css += name + ":" + value;
    page.setStyle(css);
    std::string comp = page.computed(name);
    ++total;
    exact[0] += supports == row[3];
    exact[1] += spec == row[4];
    exact[2] += comp == row[5];
    if (supports != row[3] || spec != row[4] || comp != row[5]) {
      std::printf("  mismatch: %s: %s [%s]\n", name.c_str(), value.c_str(), row[2].c_str());
      if (supports != row[3]) std::printf("      parse    got %s, chrome %s\n", supports.c_str(), row[3].c_str());
      if (spec != row[4]) std::printf("      specified got \"%s\", chrome \"%s\"\n", spec.c_str(), row[4].c_str());
      if (comp != row[5]) std::printf("      computed got \"%s\", chrome \"%s\"\n", comp.c_str(), row[5].c_str());
    }
  }
  const char* names[3] = {"parse", "serialize", "computed"};
  // Floors measured by props-backgrounds-borders (2642 comparisons per column). The 5 computed misses: the computed border-image
  // shorthand of a `none` source with other components (Chrome reports `none`; that cannot be told from an explicit set and
  // would not round-trip, see backgrounds_parsers.cpp) and var() in the flow-relative `border-block` shorthand (the cascade
  // matches the substituted shorthand's longhands against the physical ones: contract request).
  const double floors[3] = {99.9, 99.9, 99.7};
  for (int i = 0; i < 3; ++i) {
    double pct = 100.0 * double(exact[i]) / double(total);
    std::printf("  props-backgrounds-borders probe %s: %zu/%zu exact (%.2f%%)\n", names[i], exact[i], total, pct);
    EXPECT_GE(pct, floors[i]) << names[i];
  }
}

// --- converters ------------------------------------------------------------------------------------------------------------

namespace {

RefPtr<const css::CSSValue> parseImageText(const char* text) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(String::fromUtf8(text).view());
  css::TokenRange r = tokens->range();
  RefPtr<const css::CSSValue> v = css::parseImage(r, css::ParserContext{});
  tokens.get();  // the tokens live for the call only: values hold their own copies
  return v;
}

RefPtr<StyleGradientImage> gradient(const char* text) {
  RefPtr<const css::CSSValue> v = parseImageText(text);
  if (!v || !v->is<css::CSSGradientValue>()) return nullptr;
  return makeRef<StyleGradientImage>(RefPtr<const css::CSSGradientValue>(&v->to<css::CSSGradientValue>()));
}

}  // namespace

TEST(BackgroundLayers, PropertiesCycleOverTheImages) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("background-image: linear-gradient(red, blue), none, linear-gradient(blue, red); background-repeat: no-repeat, repeat-x;"
                "background-origin: content-box; background-blend-mode: multiply, screen, overlay, darken");
  std::vector<FillLayer> layers = backgroundLayers(page.style());
  ASSERT_EQ(layers.size(), 3u);
  EXPECT_TRUE(layers[0].image != nullptr);
  EXPECT_TRUE(layers[1].image == nullptr);
  EXPECT_TRUE(layers[0].repeat == (FillRepeatXY{FillRepeat::NoRepeat, FillRepeat::NoRepeat}));
  EXPECT_TRUE(layers[1].repeat == (FillRepeatXY{FillRepeat::Repeat, FillRepeat::NoRepeat}));
  EXPECT_TRUE(layers[2].repeat == (FillRepeatXY{FillRepeat::NoRepeat, FillRepeat::NoRepeat}));
  EXPECT_TRUE(layers[2].origin == FillBox::Content);
  EXPECT_TRUE(layers[2].clip == FillBox::Border);
  EXPECT_TRUE(layers[2].blend == gfx::BlendMode::Overlay);  // a fourth blend mode is dropped: three layers
  EXPECT_EQ(page.computed("background-blend-mode"), std::string("multiply, screen, overlay"));
}

TEST(BackgroundLayers, ShorthandKeepsOneItemPerLayer) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("background: padding-box, content-box");
  EXPECT_EQ(backgroundLayers(page.style()).size(), 2u);
  EXPECT_TRUE(backgroundLayers(page.style())[1].origin == FillBox::Content);
  EXPECT_EQ(specified("background", "url(http://x.test/a.png) 1px 2px / 3px no-repeat red"),
            std::string("url(\"http://x.test/a.png\") 1px 2px / 3px auto no-repeat red"));
  EXPECT_EQ(specified("background-position", "right 10px bottom 25%, 3px"), std::string("right 10px bottom 25%, 3px center"));
  EXPECT_EQ(specified("background", "red url(http://x.test/a.png) fixed, blue"), std::string(""));  // only the last layer takes a color
}

TEST(BackgroundLayers, EdgeOffsetsComputeToCalculations) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("background-position: right 10px bottom 25%");
  const ComputedStyle& s = page.style();
  ASSERT_EQ(s.backgroundPositionX().size(), 1u);
  EXPECT_TRUE(s.backgroundPositionX()[0].isCalculated());
  EXPECT_TRUE(s.backgroundPositionY()[0] == Length::percent(75));
  EXPECT_EQ(page.computed("background-position"), std::string("calc(100% - 10px) 75%"));
  page.setStyle("object-position: left 5px top 0%");
  EXPECT_TRUE(page.style().objectPosition().x == Length::fixed(5));
  EXPECT_TRUE(page.style().objectPosition().y == Length::percent(0));
}

TEST(BorderRadius, FlowRelativeCornersMapToPhysicalFields) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("writing-mode: vertical-rl; border-start-start-radius: 5px 7px; corner-end-end-shape: bevel");
  // vertical-rl: block-start is the right edge, inline-start the top, so start-start is the top-right corner.
  EXPECT_TRUE(page.style().borderTopRightRadius().width == Length::fixed(5));
  EXPECT_TRUE(page.style().borderTopRightRadius().height == Length::fixed(7));
  EXPECT_TRUE(page.style().cornerBottomLeftShape() == kCornerBevel);
  EXPECT_EQ(page.computed("border-start-start-radius"), std::string("5px 7px"));
}

TEST(BorderImage, ValuesAndNormalForms) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("border-image: linear-gradient(red, blue) 10 20 fill / 1px 2px / 3 4 stretch round");
  const ComputedStyle& s = page.style();
  EXPECT_TRUE(s.borderImageSource() != nullptr);
  EXPECT_TRUE(s.borderImageSlice().fill);
  EXPECT_TRUE(s.borderImageSlice().top == Length::fixed(10));
  EXPECT_TRUE(s.borderImageSlice().left == Length::fixed(20));
  EXPECT_TRUE(s.borderImageWidth().right.type == ImageEdge::Type::Length);
  EXPECT_TRUE(s.borderImageOutset().bottom.number == 3);
  EXPECT_TRUE(s.borderImageRepeat() == (ImageRepeatXY{ImageRepeat::Stretch, ImageRepeat::Round}));
  EXPECT_EQ(page.computed("border-image-slice"), std::string("10 20 fill"));
  EXPECT_EQ(page.computed("border-image-outset"), std::string("3 4"));
  EXPECT_EQ(specified("border-image", "url(http://x.test/a.png) 5"), std::string("url(\"http://x.test/a.png\") 5 / 1 / 0 stretch"));
  EXPECT_EQ(specified("border-image", "none"), std::string("none"));
  EXPECT_EQ(specified("border-image-slice", "1 2 1 2"), std::string("1 2"));
  EXPECT_EQ(specified("border-image-repeat", "round round"), std::string("round"));
}

TEST(BoxShadow, ComputedFieldsAreInPixels) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("font-size: 10px; color: rgb(1, 2, 3); box-shadow: 1em 2px 3px 4px, inset 0 0 5px red");
  const ShadowList& list = page.style().boxShadow();
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].x, 10.f);
  EXPECT_EQ(list[0].blur, 3.f);
  EXPECT_TRUE(list[0].color.isCurrentColor());
  EXPECT_TRUE(list[1].inset);
  EXPECT_EQ(page.computed("box-shadow"), std::string("rgb(1, 2, 3) 10px 2px 3px 4px, rgb(255, 0, 0) 0px 0px 5px 0px inset"));
  page.setStyle("box-shadow: 1px 2px -1px");  // a negative blur radius is invalid: the declaration is dropped
  EXPECT_TRUE(page.style().boxShadow().empty());
}

TEST(Outline, OffsetIsWholePixels) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("outline: 2px solid; outline-offset: 2.7px");
  EXPECT_EQ(page.style().outlineOffset(), 2.f);
  EXPECT_TRUE(page.style().outlineStyle() == EOutlineStyle::Solid);
  EXPECT_EQ(page.style().outlineWidth(), 2.f);
  page.setStyle("outline-offset: -0.3px");
  EXPECT_EQ(page.style().outlineOffset(), -1.f);
  page.setStyle("outline: auto");
  EXPECT_TRUE(page.style().outlineStyle() == EOutlineStyle::Auto);
}

TEST(CornerShape, KeywordsAndSuperellipse) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("corner-shape: notch scoop superellipse(3) square");
  EXPECT_TRUE(std::isinf(page.style().cornerTopLeftShape()) && page.style().cornerTopLeftShape() < 0);
  EXPECT_EQ(page.style().cornerTopRightShape(), -1.f);
  EXPECT_EQ(page.style().cornerBottomRightShape(), 3.f);
  EXPECT_TRUE(std::isinf(page.style().cornerBottomLeftShape()) && page.style().cornerBottomLeftShape() > 0);
  EXPECT_EQ(page.computed("corner-shape"), std::string("superellipse(-infinity) superellipse(-1) superellipse(3) superellipse(infinity)"));
}

// --- StyleImage classes ---------------------------------------------------------------------------------------------------------

TEST(StyleGradient, LinearGradientLineFollowsAngleAndCorner) {
  RefPtr<StyleGradientImage> toRight = gradient("linear-gradient(to right, red, blue)");
  ASSERT_TRUE(toRight != nullptr);
  gfx::Gradient g = toRight->build(gfx::Size(200, 100), gfx::Color::black());
  EXPECT_TRUE(g.kind == gfx::Gradient::Kind::Linear);
  EXPECT_EQ(g.start.x, 0.f);
  EXPECT_EQ(g.end.x, 200.f);
  EXPECT_EQ(g.start.y, 50.f);
  // Images 3 §3.1.2: `to top right` makes the 50% line pass through the other two corners.
  gfx::Gradient corner = gradient("linear-gradient(to top right, red, blue)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_NEAR(corner.start.x, 0.f, 1e-3);
  EXPECT_NEAR(corner.start.y, 100.f, 1e-3);
  EXPECT_NEAR(corner.end.x, 100.f, 1e-3);
  gfx::Gradient wide = gradient("linear-gradient(to top right, red, blue)")->build(gfx::Size(200, 100), gfx::Color::black());
  // The gradient line is perpendicular to the diagonal from top-left to bottom-right: (100, -200) up to a scale.
  EXPECT_NEAR((wide.end.x - wide.start.x) / (wide.end.y - wide.start.y), -0.5, 1e-3);
  gfx::Gradient angled = gradient("linear-gradient(180deg, red, blue)")->build(gfx::Size(100, 50), gfx::Color::black());
  EXPECT_NEAR(angled.end.y - angled.start.y, 50.f, 1e-3);
}

TEST(StyleGradient, ColorStopFixUpAndHints) {
  // §3.4.3: a stop before an earlier one is raised to it; unpositioned stops are spread evenly.
  gfx::Gradient g = gradient("linear-gradient(red 50%, blue 40%, green, yellow)")->build(gfx::Size(100, 100), gfx::Color::black());
  ASSERT_EQ(g.stops.size(), 4u);
  EXPECT_NEAR(g.stops[0].offset, 0.5f, 1e-4);
  EXPECT_NEAR(g.stops[1].offset, 0.5f, 1e-4);
  EXPECT_NEAR(g.stops[2].offset, 0.75f, 1e-4);
  EXPECT_NEAR(g.stops[3].offset, 1.0f, 1e-4);
  // §3.4.4: a hint at the midpoint needs no intermediate shaping beyond the sampled curve; at 25% it adds nine stops.
  gfx::Gradient hinted = gradient("linear-gradient(red, 25%, blue)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_EQ(hinted.stops.size(), 11u);
  bool monotonic = true;
  for (size_t i = 1; i < hinted.stops.size(); ++i) monotonic = monotonic && hinted.stops[i].offset >= hinted.stops[i - 1].offset;
  EXPECT_TRUE(monotonic);
  // The color at the hint position is the midpoint of the two stops.
  EXPECT_NEAR(hinted.colorAt(0.25f).r, 0.5f, 0.03);
  // currentcolor takes the element's color, a non-legacy color switches the default interpolation space to Oklab.
  gfx::Gradient cur = gradient("linear-gradient(currentcolor, oklch(60% 0.2 120))")->build(gfx::Size(10, 10), gfx::Color(0, 1, 0));
  EXPECT_EQ(cur.stops[0].color.g, 1.f);
  EXPECT_TRUE(cur.space == gfx::ColorSpace::Oklab);
  gfx::Gradient legacy = gradient("linear-gradient(red, blue)")->build(gfx::Size(10, 10), gfx::Color::black());
  EXPECT_TRUE(legacy.space == gfx::ColorSpace::Srgb);
}

TEST(StyleGradient, RadialEndingShapesAndConicOffsets) {
  gfx::Gradient fc = gradient("radial-gradient(circle at 25% 25%, red, blue)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_NEAR(fc.radii.width, std::hypot(75.0, 75.0), 1e-3);  // farthest-corner circle
  gfx::Gradient cs = gradient("radial-gradient(closest-side, red, blue)")->build(gfx::Size(100, 40), gfx::Color::black());
  EXPECT_NEAR(cs.radii.width, 50.f, 1e-3);
  EXPECT_NEAR(cs.radii.height, 20.f, 1e-3);
  // An ellipse through the farthest corner keeps the aspect ratio of the farthest-side ellipse (§3.2.2).
  gfx::Gradient ell = gradient("radial-gradient(ellipse farthest-corner, red, blue)")->build(gfx::Size(200, 100), gfx::Color::black());
  EXPECT_NEAR(ell.radii.width / ell.radii.height, 2.0, 1e-3);
  EXPECT_NEAR(ell.radii.width, 100 * std::sqrt(2.0), 1e-2);
  gfx::Gradient explicitR = gradient("radial-gradient(10px 20px at 0 0, red, blue 50%)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_EQ(explicitR.radii.height, 20.f);
  EXPECT_NEAR(explicitR.stops.back().offset, 0.5f, 1e-4);
  gfx::Gradient conic = gradient("conic-gradient(from 90deg at 10% 20%, red 0deg, blue 180deg, green 50%)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_TRUE(conic.kind == gfx::Gradient::Kind::Conic);
  EXPECT_NEAR(conic.start.x, 10.f, 1e-3);
  EXPECT_NEAR(conic.startAngle, 3.14159265 / 2, 1e-4);
  EXPECT_NEAR(conic.stops[1].offset, 0.5f, 1e-4);
  gfx::Gradient repeating = gradient("repeating-linear-gradient(red 0, blue 10px)")->build(gfx::Size(100, 100), gfx::Color::black());
  EXPECT_TRUE(repeating.repeating);
  EXPECT_NEAR(repeating.stops.back().offset, 0.1f, 1e-4);
}

TEST(StyleImageSetSelection, PicksTheSmallestResolutionAtLeastTheDevices) {
  std::vector<css::CSSImageSetValue::Option> options(3);
  RefPtr<const css::CSSValue> image = parseImageText("url(http://x.test/a.png)");
  for (size_t i = 0; i < 3; ++i) {
    options[i].image = image;
    options[i].resolutionDppx = double(i + 1);
  }
  EXPECT_EQ(StyleImageSet::select(options, 1), 0u);
  EXPECT_EQ(StyleImageSet::select(options, 1.5), 1u);
  EXPECT_EQ(StyleImageSet::select(options, 2), 1u);
  EXPECT_EQ(StyleImageSet::select(options, 5), 2u);  // none is high enough: the largest
  options[0].type = String("image/avif");              // not decodable: skipped
  EXPECT_EQ(StyleImageSet::select(options, 1), 1u);
  options[1].type = String("image/png");
  EXPECT_EQ(StyleImageSet::select(options, 1), 1u);
  EXPECT_EQ(StyleImageSet::select({}, 1), SIZE_MAX);
}

namespace {

class FetchHost final : public dom::DocumentHost {
 public:
  // Like browser::Page: loads run on the network thread, so the loop is not idle while the fetcher has one in flight.
  FetchHost() : fetcher_(loop_) { loop_.setVirtualTimePauser([this] { return !fetcher_.isIdle(); }); }
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return nullptr; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 2; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }

 private:
  EventLoop loop_;
  loader::ResourceFetcher fetcher_;
};

struct CountingObserver final : StyleImageObserver {
  int changed = 0, finished = 0;
  void styleImageChanged(const StyleImage&) override { ++changed; }
  void styleImageFinished(const StyleImage&) override { ++finished; }
};

const char* kPng = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==";

}  // namespace

TEST(StyleFetchedImage, LoadsThroughTheDocumentFetcherAndNotifiesObservers) {
  html::registerHTMLElements();
  RefPtr<dom::Document> doc = html::parseHTMLString(u"<!DOCTYPE html><html><body></body></html>", url::URL::parse(std::string_view("https://x.test/")));
  FetchHost host;
  doc->setHost(&host);
  std::string text = std::string("url(") + kPng + ")";
  RefPtr<const css::CSSValue> value = parseImageText(text.c_str());
  ASSERT_TRUE(value != nullptr);
  RefPtr<StyleImage> image = createStyleImage(*doc, *value, *ComputedStyle::initialStyle());
  ASSERT_TRUE(image != nullptr);
  CountingObserver observer;
  image->addObserver(&observer);
  EXPECT_FALSE(image->errorOccurred());
  host.eventLoop().runUntilIdle(5);
  EXPECT_TRUE(image->isLoaded());
  EXPECT_TRUE(observer.finished >= 1);
  gfx::IntrinsicSize size = image->intrinsicSize(2);
  ASSERT_TRUE(size.width.has_value());
  EXPECT_EQ(*size.width, 2.f);  // zoom multiplies the intrinsic size
  EXPECT_TRUE(image->imageForSize(gfx::Size(10, 10), *ComputedStyle::initialStyle()) != nullptr);
  image->removeObserver(&observer);
  // A broken URL is an error, never a crash.
  RefPtr<const css::CSSValue> bad = parseImageText("url(http://127.0.0.1:1/none.png)");
  RefPtr<StyleImage> failing = createStyleImage(*doc, *bad, *ComputedStyle::initialStyle());
  host.eventLoop().runUntilIdle(5);
  EXPECT_TRUE(failing->errorOccurred());
  EXPECT_FALSE(failing->isLoaded());
  doc->setHost(nullptr);
}

TEST(StyleImageSet, DelegatesToTheSelectedOption) {
  html::registerHTMLElements();
  RefPtr<dom::Document> doc = html::parseHTMLString(u"<!DOCTYPE html><html><body></body></html>", url::URL::parse(std::string_view("https://x.test/")));
  FetchHost host;  // device scale factor 2
  doc->setHost(&host);
  std::string text = std::string("image-set(linear-gradient(red, blue) 1x, url(") + kPng + ") 2x)";
  RefPtr<const css::CSSValue> value = parseImageText(text.c_str());
  ASSERT_TRUE(value != nullptr);
  RefPtr<StyleImage> image = createStyleImage(*doc, *value, *ComputedStyle::initialStyle());
  ASSERT_TRUE(image != nullptr);
  EXPECT_TRUE(image->kind() == StyleImage::Kind::ImageSet);
  host.eventLoop().runUntilIdle(5);
  EXPECT_TRUE(image->isLoaded());
  gfx::IntrinsicSize size = image->intrinsicSize(1);
  ASSERT_TRUE(size.width.has_value());
  EXPECT_EQ(*size.width, 0.5f);  // a 2x image is half its pixel size in CSS px
  doc->setHost(nullptr);
}

TEST(StyleCrossfade, BlendsBothInputs) {
  html::registerHTMLElements();
  RefPtr<dom::Document> doc = html::parseHTMLString(u"<!DOCTYPE html><html><body></body></html>", url::URL::parse(std::string_view("https://x.test/")));
  RefPtr<const css::CSSValue> value = parseImageText("-webkit-cross-fade(linear-gradient(red, blue), linear-gradient(blue, red), 25%)");
  ASSERT_TRUE(value != nullptr);
  RefPtr<StyleImage> image = createStyleImage(*doc, *value, *ComputedStyle::initialStyle());
  ASSERT_TRUE(image != nullptr);
  EXPECT_TRUE(image->kind() == StyleImage::Kind::CrossFade);
  EXPECT_TRUE(image->isLoaded());
  EXPECT_TRUE(image->imageForSize(gfx::Size(8, 8), *ComputedStyle::initialStyle()) != nullptr);
}

// --- hostile input ---------------------------------------------------------------------------------------------------------------

TEST(BackgroundsParsers, TruncationAndCorruptionSweeps) {
  const char* corpus[] = {
      "background: url(http://x.test/a.png) 10px 20px / cover no-repeat padding-box content-box red, linear-gradient(red, blue)",
      "background-position: right 10px bottom 20px, center top 5%",
      "background-size: 10px auto, cover, contain, calc(10px + 5%) 3em",
      "border-image: url(http://x.test/a.png) 10 20 fill / 1px 2% auto / 3 round space",
      "border-radius: 10px 20% 30px 40px / 5px 6px",
      "box-shadow: inset 1px 2px 3px 4px red, 0 0 5px color-mix(in srgb, red, blue)",
      "outline: 2px dashed rgb(1 2 3 / 50%)",
      "background-image: image-set(url(http://x.test/a.png) 1x, url(http://x.test/b.png) 2x), -webkit-cross-fade(url(a), url(b), 50%)",
      "background-image: conic-gradient(from 0.25turn at 10% 20%, red, 25%, blue 50% 75%, green)",
      "corner-shape: bevel superellipse(2) scoop notch",
  };
  size_t checked = 0;
  for (const char* decl : corpus) {
    std::string full = decl;
    size_t colon = full.find(':');
    std::string name = full.substr(0, colon);
    std::string value = full.substr(colon + 1);
    Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
    for (size_t cut = 0; cut <= value.size(); ++cut) {
      specified(name, value.substr(0, cut));
      page.setStyle(name + ":" + value.substr(0, cut));  // cascade, converters and computed serializers too
      page.computed(name);
      ++checked;
    }
    for (size_t i = 0; i < value.size(); ++i) {
      for (char c : {'(', ')', ',', '/', '\\', '"', '%', ';', '!', '\x01'}) {
        std::string mutated = value;
        mutated[i] = c;
        specified(name, mutated);
        std::string inserted = value;
        inserted.insert(i, 1, c);
        specified(name, inserted);
        checked += 2;
      }
    }
  }
  EXPECT_GE(checked, 1000u);
  // Degenerate boxes: no crash, one transparent fallback stop at worst.
  for (const char* g : {"linear-gradient(red, blue)", "radial-gradient(circle closest-side, red, blue)", "conic-gradient(red, blue)",
                        "-webkit-gradient(radial, 0 0, 0, 0 0, 0, from(red), to(blue))", "repeating-linear-gradient(red 0, blue 0)"}) {
    for (gfx::Size size : {gfx::Size(0, 0), gfx::Size(-5, 10), gfx::Size(1e30f, 1e30f), gfx::Size(NAN, 3)}) {
      gfx::Gradient built = gradient(g)->build(size, gfx::Color::black());
      EXPECT_FALSE(built.stops.empty());
    }
  }
  // Deep nesting and long lists stay linear and bounded.
  std::string many = "none";
  for (int i = 0; i < 400; ++i) many += ", linear-gradient(red, blue)";
  Page page(String(u"<!DOCTYPE html><html><body><div id=t></div></body></html>"));
  page.setStyle("background-image: " + many);
  EXPECT_EQ(backgroundLayers(page.style()).size(), 401u);
  std::string nested = "linear-gradient(red, blue)";
  for (int i = 0; i < 40; ++i) nested = "-webkit-cross-fade(" + nested + ", " + nested.substr(0, 26) + ", 50%)";
  page.setStyle("background-image: " + nested.substr(0, 300));  // truncated: invalid, dropped
  page.setStyle("border-image: " + std::string(2000, '(') + ", 1px");
  page.setStyle("box-shadow: " + std::string(500, '1') + "px 2px");
  EXPECT_TRUE(page.style().boxShadow().size() <= 1u);
}

TEST(BorderWidth, InheritTakesTheSpecifiedWidth) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t><div id=c style='border-style: solid; border-top-width: inherit; border-left-width: 7px'></div></div></body></html>"));
  // The parent has no border (style none): its used width is 0, its specified width is still the initial medium.
  EXPECT_EQ(page.style("t").borderTopWidth(), 0.f);
  EXPECT_EQ(page.style("c").borderTopWidth(), 3.f);
  EXPECT_EQ(page.style("c").borderLeftWidth(), 7.f);
  EXPECT_EQ(page.computed("border-top-width", "c"), std::string("3px"));
  EXPECT_EQ(page.computed("border-top-width", "t"), std::string("0px"));
}

TEST(ImageProperties, RenderingAndOrientationAccessors) {
  Page page(String(u"<!DOCTYPE html><html><body><div id=t><div id=c></div></div></body></html>"));
  EXPECT_TRUE(imageRenderingMode(page.style()) == ImageRenderingMode::Auto);
  EXPECT_TRUE(imageOrientationFromImage(page.style()));
  page.setStyle("image-rendering: -webkit-optimize-contrast; image-orientation: none");
  EXPECT_TRUE(imageRenderingMode(page.style()) == ImageRenderingMode::OptimizeContrast);
  EXPECT_TRUE(imageRenderingMode(page.style("c")) == ImageRenderingMode::OptimizeContrast);  // inherited
  EXPECT_FALSE(imageOrientationFromImage(page.style("c")));
  page.setStyle("image-rendering: pixelated");
  EXPECT_TRUE(imageRenderingMode(page.style()) == ImageRenderingMode::Pixelated);
  page.setStyle("image-rendering: smooth");  // not shipped by Chrome: ignored
  EXPECT_TRUE(imageRenderingMode(page.style()) == ImageRenderingMode::Auto);
}

TEST(StyleImageEquality, ComputedValuesCompare) {
  html::registerHTMLElements();
  RefPtr<dom::Document> doc = html::parseHTMLString(u"<!DOCTYPE html><html><body></body></html>", url::URL::parse(std::string_view("https://x.test/")));
  auto make = [&](const char* text) { return createStyleImage(*doc, *parseImageText(text), *ComputedStyle::initialStyle()); };
  EXPECT_TRUE(make("linear-gradient(red, blue)")->equals(*make("linear-gradient(red, blue)")));
  EXPECT_FALSE(make("linear-gradient(red, blue)")->equals(*make("linear-gradient(blue, red)")));
  EXPECT_TRUE(make("-webkit-cross-fade(linear-gradient(red, blue), linear-gradient(blue, red), 25%)")->equals(
      *make("-webkit-cross-fade(linear-gradient(red, blue), linear-gradient(blue, red), 25%)")));
  EXPECT_FALSE(make("linear-gradient(red, blue)")->equals(*make("url(http://x.test/a.png)")));
}

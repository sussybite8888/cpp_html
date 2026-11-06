// style-fontfaceset tests: @font-face descriptor parsing and CSS Fonts 4 §5.2 matching (pure), FontFace / FontFaceSet
// (CSS Font Loading 3), loading through the document's fetcher from tests/data/fonts, font-display periods in virtual
// time, unicode-range, variable instances, metric overrides, events and `ready`, and hostile-input sweeps.
#include <cstdio>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/json.h"
#include "css/om/css_rule.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed_style.h"
#include "style/fonts/font_face.h"
#include "style/fonts/font_face_set.h"
#include "style/fonts/font_loading_glue.h"
#include "style/fonts/font_palette.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::style;

namespace {

std::string dataPath(const std::string& name) { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/" + name; }

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    // Relative font URLs resolve against tests/data/fonts.
    doc = html::parseHTMLString(markup.view(), url::URL::fromFilePath(dataPath("page.html")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    doc->eventLoop().setVirtualTime(true);
    engine->recalcStyle();
  }
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  EventLoop& loop() { return doc->eventLoop(); }
  FontFaceSet& fonts() { return engine->fontFaceSet(); }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  void settle() {
    loop().runUntilIdle(30);
    engine->recalcStyle();
  }
  // The FontList of an element (resolves web fonts, starting their loads).
  fonts::FontList& list(const char* id) {
    engine->recalcStyle();
    return const_cast<ComputedStyle&>(*el(id)->computedStyle()).fontList();
  }
};

String S(const char* utf8) { return String::fromUtf8(utf8); }

String normalized(const char* idl, const char* text) {
  auto n = normalizeFaceDescriptor(idl, S(text));
  return n ? *n : String("<invalid>");
}

fonts::FontDescription descriptionFor(const char* family, int weight = 400, fonts::FontStyle style = fonts::FontStyle::Normal) {
  fonts::FontDescription d;
  d.families = {S(family)};
  d.weight = weight;
  d.style = style;
  return d;
}

FontStyleCaps caps(float w0, float w1, FontStyleCaps::Kind kind = FontStyleCaps::Kind::Normal, float width0 = 100, float width1 = 100) {
  FontStyleCaps c;
  c.weightMin = w0;
  c.weightMax = w1;
  c.kind = kind;
  c.widthMin = width0;
  c.widthMax = width1;
  return c;
}

std::vector<size_t> match(const std::vector<FontStyleCaps>& faces, float weight, float width = 100,
                          FontStyleCaps::Kind kind = FontStyleCaps::Kind::Normal, float oblique = 14) {
  FontStyleRequest r;
  r.weight = weight;
  r.width = width;
  r.kind = kind;
  r.oblique = oblique;
  return matchFontStyle(faces, r);
}

RefPtr<dom::Document> inertDocument() {
  html::registerHTMLElements();
  return html::parseHTMLString(StringView(u"<p id=p>x</p>"), url::URL::fromFilePath(dataPath("page.html")));
}

}  // namespace

// --- descriptor grammar and src ----------------------------------------------------------------------------------

TEST(FontFaceDescriptors, NormalizedSerializations) {
  EXPECT_EQ(normalized("weight", "bold"), S("bold"));
  EXPECT_EQ(normalized("weight", "100 900"), S("100 900"));
  EXPECT_EQ(normalized("weight", "0"), S("<invalid>"));
  EXPECT_EQ(normalized("weight", "bolder"), S("<invalid>"));
  EXPECT_EQ(normalized("stretch", "75% 125%"), S("75% 125%"));
  EXPECT_EQ(normalized("stretch", "semi-condensed"), S("semi-condensed"));
  EXPECT_EQ(normalized("style", "oblique 10deg 20deg"), S("oblique 10deg 20deg"));
  EXPECT_EQ(normalized("style", "bogus"), S("<invalid>"));
  EXPECT_EQ(normalized("unicodeRange", "u+0-7f"), S("U+0-7F"));
  EXPECT_EQ(normalized("unicodeRange", "U+4??"), S("U+400-4FF"));
  EXPECT_EQ(normalized("unicodeRange", "U+110000"), S("<invalid>"));
  EXPECT_EQ(normalized("display", "swap"), S("swap"));
  EXPECT_EQ(normalized("display", "slow"), S("<invalid>"));
  EXPECT_EQ(normalized("ascentOverride", "90%"), S("90%"));
  EXPECT_EQ(normalized("ascentOverride", "-1%"), S("<invalid>"));
  EXPECT_EQ(normalized("family", "Foo Bar"), S("\"Foo Bar\""));
  EXPECT_EQ(normalized("family", "serif"), S("<invalid>"));  // an @font-face rule's font-family cannot be a generic keyword
  EXPECT_EQ(normalized("bogus", "x"), S("<invalid>"));
}

TEST(FontFaceDescriptors, NumericForms) {
  float lo = 0, hi = 0;
  EXPECT_TRUE(parseWeightRange(S("normal"), lo, hi));
  EXPECT_EQ(lo, 400.f);
  EXPECT_TRUE(parseWeightRange(S("100 900"), lo, hi));
  EXPECT_EQ(lo, 100.f);
  EXPECT_EQ(hi, 900.f);
  EXPECT_FALSE(parseWeightRange(S("1001"), lo, hi));
  EXPECT_TRUE(parseWidthRange(S("ultra-condensed"), lo, hi));
  EXPECT_EQ(lo, 50.f);
  EXPECT_TRUE(parseWidthRange(S("62.5% 87.5%"), lo, hi));
  EXPECT_EQ(hi, 87.5f);
  FontStyleCaps c;
  EXPECT_TRUE(parseStyleCaps(S("oblique 10deg 20deg"), c));
  EXPECT_TRUE(c.kind == FontStyleCaps::Kind::Oblique);
  EXPECT_EQ(c.obliqueMin, 10.f);
  EXPECT_EQ(c.obliqueMax, 20.f);
  EXPECT_TRUE(parseStyleCaps(S("oblique 0.25turn"), c));
  EXPECT_NEAR(c.obliqueMin, 90.f, 0.01);
  EXPECT_TRUE(parsePercentFraction(S("90%")) == std::optional<float>(0.9f));
  EXPECT_FALSE(parsePercentFraction(S("normal")).has_value());
  EXPECT_TRUE(parseFontDisplay(S("optional")) == FontDisplay::Optional);
  EXPECT_TRUE(parseFontDisplay(S("auto")) == FontDisplay::Auto);
}

TEST(FontFaceDescriptors, SourceList) {
  String src = normalized("src",
                          "url(a.woff2) format('woff2'), local('Foo Bar'), url('b.ttf') format(truetype) tech(variations, color-colrv1), "
                          "url(c.eot) format('embedded-opentype'), url(d.svg) format('svg')");
  std::vector<FontFaceSourceEntry> list = parseSourceList(src);
  ASSERT_EQ(list.size(), 5u);
  EXPECT_TRUE(list[0].kind == FontFaceSourceEntry::Kind::Url);
  EXPECT_EQ(list[0].value, S("a.woff2"));
  EXPECT_EQ(list[0].format, S("woff2"));
  EXPECT_TRUE(list[0].supported());
  EXPECT_TRUE(list[1].kind == FontFaceSourceEntry::Kind::Local);
  EXPECT_EQ(list[1].value, S("Foo Bar"));
  EXPECT_TRUE(list[1].supported());
  EXPECT_EQ(list[2].techs.size(), 2u);
  EXPECT_EQ(list[2].techs[1], S("color-colrv1"));
  EXPECT_TRUE(list[2].supported());
  EXPECT_FALSE(list[3].supported());  // embedded-opentype: skipped without a fetch
  EXPECT_FALSE(list[4].supported());  // svg fonts
  EXPECT_EQ(normalized("src", "url(x) format(bogus)"), S("<invalid>"));
  EXPECT_EQ(normalized("src", "foo"), S("<invalid>"));
  EXPECT_EQ(parseSourceList(S("url(\"a,b)c.woff\")")).size(), 1u);  // commas and parentheses inside strings
  EXPECT_EQ(parseSourceList(S("url(\"a,b)c.woff\")"))[0].value, S("a,b)c.woff"));
  EXPECT_EQ(parseSourceList(S("local(\"A\\\"B\")"))[0].value, S("A\"B"));
  EXPECT_TRUE(parseSourceList(S("url(")).empty());
}

TEST(FontFaceDescriptors, UnicodeRanges) {
  std::vector<UnicodeRange> r = parseUnicodeRanges(S("U+41-5A, U+61, U+1F600-1F64F"));
  ASSERT_EQ(r.size(), 3u);
  EXPECT_TRUE(r[0].contains('A'));
  EXPECT_FALSE(r[0].contains('a'));
  EXPECT_TRUE(r[1].contains('a'));
  EXPECT_TRUE(rangesIntersect(r, {0x1F610}));
  EXPECT_FALSE(rangesIntersect(r, {0x20, 0x30}));
  EXPECT_TRUE(rangesContainAny(r, 0x20, 0x7E));
  EXPECT_FALSE(rangesContainAny(r, 0x100, 0x200));
  EXPECT_TRUE(parseUnicodeRanges(S("U+5-1")).empty());
  EXPECT_TRUE(parseUnicodeRanges(S("junk")).empty());
}

// --- CSS Fonts 4 §5.2 -------------------------------------------------------------------------------------------

TEST(FontStyleMatching, WeightSearchOrder) {
  std::vector<FontStyleCaps> f = {caps(300, 300), caps(500, 500), caps(700, 700)};
  EXPECT_EQ(match(f, 400), (std::vector<size_t>{1}));  // 400 tries 500 first
  EXPECT_EQ(match(f, 500), (std::vector<size_t>{1}));
  EXPECT_EQ(match(f, 600), (std::vector<size_t>{2}));  // above 500: heavier first
  EXPECT_EQ(match(f, 800), (std::vector<size_t>{2}));  // nothing heavier than 700 is left of 800: lighter
  EXPECT_EQ(match(f, 200), (std::vector<size_t>{0}));  // below 400: lighter first
  EXPECT_EQ(match(f, 100), (std::vector<size_t>{0}));
  std::vector<FontStyleCaps> g = {caps(300, 300), caps(600, 600)};
  EXPECT_EQ(match(g, 400), (std::vector<size_t>{0}));  // 500 absent: lighter before heavier
  EXPECT_EQ(match(g, 500), (std::vector<size_t>{0}));
  EXPECT_EQ(match(g, 550), (std::vector<size_t>{1}));
  std::vector<FontStyleCaps> h = {caps(100, 900), caps(400, 400)};
  EXPECT_EQ(match(h, 400), (std::vector<size_t>{0, 1}));  // both contain 400 exactly: both stay (unicode-range splits)
  EXPECT_EQ(match(h, 650), (std::vector<size_t>{0}));      // a range covers its interior
  std::vector<FontStyleCaps> light = {caps(200, 300), caps(800, 900)};
  EXPECT_EQ(match(light, 450), (std::vector<size_t>{0}));
  EXPECT_EQ(match(light, 700), (std::vector<size_t>{1}));
}

TEST(FontStyleMatching, WidthComesFirst) {
  using K = FontStyleCaps::Kind;
  std::vector<FontStyleCaps> f = {caps(400, 400, K::Normal, 75, 75), caps(700, 700, K::Normal, 125, 125)};
  EXPECT_EQ(match(f, 700, 100), (std::vector<size_t>{0}));  // narrower is tried first at <= 100%, whatever the weight
  EXPECT_EQ(match(f, 400, 110), (std::vector<size_t>{1}));  // wider first above 100%
  EXPECT_EQ(match(f, 400, 60), (std::vector<size_t>{0}));
  std::vector<FontStyleCaps> r = {caps(400, 400, K::Normal, 50, 100), caps(400, 400, K::Normal, 110, 200)};
  EXPECT_EQ(match(r, 400, 80), (std::vector<size_t>{0}));
  EXPECT_EQ(match(r, 400, 150), (std::vector<size_t>{1}));
}

TEST(FontStyleMatching, StyleOrder) {
  using K = FontStyleCaps::Kind;
  std::vector<FontStyleCaps> f = {caps(400, 400, K::Italic), caps(400, 400, K::Oblique), caps(400, 400, K::Normal)};
  EXPECT_EQ(match(f, 400, 100, K::Normal), (std::vector<size_t>{2}));
  EXPECT_EQ(match(f, 400, 100, K::Italic), (std::vector<size_t>{0}));
  EXPECT_EQ(match(f, 400, 100, K::Oblique), (std::vector<size_t>{1}));
  std::vector<FontStyleCaps> ni = {caps(400, 400, K::Italic), caps(400, 400, K::Normal)};
  EXPECT_EQ(match(ni, 400, 100, K::Oblique), (std::vector<size_t>{0}));  // oblique falls to italic before normal
  std::vector<FontStyleCaps> no = {caps(400, 400, K::Oblique), caps(400, 400, K::Italic)};
  EXPECT_EQ(match(no, 400, 100, K::Normal), (std::vector<size_t>{0}));  // normal falls to oblique before italic
  EXPECT_EQ(match(no, 400, 100, K::Italic), (std::vector<size_t>{1}));
  EXPECT_EQ(match({caps(400, 400, K::Italic)}, 400, 100, K::Normal), (std::vector<size_t>{0}));
}

TEST(FontStyleMatching, ObliqueAngles) {
  using K = FontStyleCaps::Kind;
  auto ob = [](float a, float b) {
    FontStyleCaps c;
    c.kind = K::Oblique;
    c.obliqueMin = a;
    c.obliqueMax = b;
    return c;
  };
  std::vector<FontStyleCaps> f = {ob(5, 5), ob(30, 30), ob(14, 14)};
  EXPECT_EQ(match(f, 400, 100, K::Oblique, 20), (std::vector<size_t>{1}));  // >= 14: greater angles first
  EXPECT_EQ(match(f, 400, 100, K::Oblique, 14), (std::vector<size_t>{2}));
  EXPECT_EQ(match(f, 400, 100, K::Oblique, 8), (std::vector<size_t>{0}));   // < 14: smaller angles first
  EXPECT_EQ(match(f, 400, 100, K::Oblique, 2), (std::vector<size_t>{0}));
  std::vector<FontStyleCaps> range = {ob(0, 20), ob(40, 50)};
  EXPECT_EQ(match(range, 400, 100, K::Oblique, 10), (std::vector<size_t>{0}));
  EXPECT_EQ(match(range, 400, 100, K::Oblique, 35), (std::vector<size_t>{1}));
}

TEST(FontStyleMatching, UnicodeRangeSplitsStayTogether) {
  std::vector<FontStyleCaps> f = {caps(400, 400), caps(400, 400), caps(700, 700), caps(700, 700)};
  EXPECT_EQ(match(f, 400), (std::vector<size_t>{0, 1}));
  EXPECT_EQ(match(f, 700), (std::vector<size_t>{2, 3}));
  EXPECT_TRUE(matchFontStyle({}, FontStyleRequest()).empty());
}

// --- FontFace objects -----------------------------------------------------------------------------------------

TEST(FontFace, ConstructorDefaultsAndDescriptors) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  FontFaceDescriptors d;
  d.weight = "100 900";
  d.style = "italic";
  d.display = "swap";
  d.ascentOverride = "90%";
  RefPtr<FontFace> face = FontFace::create(*doc, S("My Font"), FontFace::Source(S("url(x.woff2)")), d, es);
  ASSERT_TRUE(face);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(face->status() == FontFace::Status::Unloaded);
  EXPECT_EQ(face->family(), S("\"My Font\""));
  EXPECT_EQ(face->familyName(), S("My Font"));
  EXPECT_EQ(face->weight(), S("100 900"));
  EXPECT_EQ(face->style(), S("italic"));
  EXPECT_EQ(face->stretch(), S("normal"));
  EXPECT_EQ(face->unicodeRange(), S("U+0-10FFFF"));
  EXPECT_EQ(face->display(), S("swap"));
  EXPECT_EQ(face->ascentOverride(), S("90%"));
  EXPECT_EQ(face->descentOverride(), S("normal"));
  EXPECT_TRUE(face->caps().kind == FontStyleCaps::Kind::Italic);
  EXPECT_EQ(face->caps().weightMax, 900.f);
  EXPECT_TRUE(face->fontDisplay() == FontDisplay::Swap);
  ASSERT_TRUE(face->metricsOverride().has_value());
  EXPECT_TRUE(face->metricsOverride()->ascent == std::optional<float>(0.9f));
  EXPECT_TRUE(face->loaded()->isPending());
  EXPECT_TRUE(face->loaded() == face->loaded());
  EXPECT_EQ(face->fetchCount(), 0);
}

TEST(FontFace, InvalidInputsEndInErrorWithSyntaxError) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  auto make = [&](const char* family, const char* src, const FontFaceDescriptors& d) {
    return FontFace::create(*doc, S(family), FontFace::Source(S(src)), d, es);
  };
  RefPtr<FontFace> badSrc = make("A", "not a source", {});
  EXPECT_TRUE(badSrc->status() == FontFace::Status::Error);
  EXPECT_TRUE(badSrc->loaded()->state() == Promise::State::Rejected);
  EXPECT_TRUE(badSrc->loaded()->rejection().code == DOMExceptionCode::SyntaxError);
  FontFaceDescriptors bad;
  bad.weight = "heavy";
  EXPECT_TRUE(make("A", "url(x)", bad)->status() == FontFace::Status::Error);
  RefPtr<FontFace> generic = make("serif", "url(x)", {});  // the family is a literal name: "serif" is a valid, quoted one
  EXPECT_TRUE(generic->status() == FontFace::Status::Unloaded);
  EXPECT_EQ(generic->family(), S("\"serif\""));
  EXPECT_TRUE(make("A", "url(x) format(svg)", {})->status() == FontFace::Status::Error);  // no usable source left
  EXPECT_FALSE(es.hadException());                                                  // the constructor never throws
}

TEST(FontFace, SettersValidate) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  RefPtr<FontFace> face = FontFace::create(*doc, S("A"), FontFace::Source(S("url(x)")), {}, es);
  face->setWeight(S("700"), es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(face->weight(), S("700"));
  EXPECT_EQ(face->caps().weightMin, 700.f);
  face->setWeight(S("nonsense"), es);
  ASSERT_TRUE(es.hadException());
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  EXPECT_EQ(face->weight(), S("700"));  // unchanged
  face->setUnicodeRange(S("U+0-FF"), es);
  EXPECT_EQ(face->unicodeRanges().size(), 1u);
  EXPECT_EQ(face->unicodeRanges()[0].last, 0xFFu);
  face->setStretch(S("condensed"), es);
  EXPECT_EQ(face->caps().widthMin, 75.f);
  face->setFamily(S("B C"), es);
  EXPECT_EQ(face->familyName(), S("B C"));
  face->setDisplay(S("bogus"), es);
  EXPECT_TRUE(es.hadException());
}

TEST(FontFace, BufferSourceLoadsAtOnceAndRejectsGarbage) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  auto bytes = readFile(dataPath("colr-test.ttf"));
  ASSERT_TRUE(bytes.has_value());
  RefPtr<FontFace> ok = FontFace::create(*doc, S("Buf"), FontFace::Source(Bytes(bytes->begin(), bytes->end())), {}, es);
  EXPECT_TRUE(ok->status() == FontFace::Status::Loaded);
  EXPECT_TRUE(ok->loaded()->state() == Promise::State::Fulfilled);
  EXPECT_TRUE(ok->rawData());
  EXPECT_TRUE(ok->usable());
  RefPtr<FontFace> bad = FontFace::create(*doc, S("Buf"), FontFace::Source(Bytes{1, 2, 3, 4, 5}), {}, es);
  EXPECT_TRUE(bad->status() == FontFace::Status::Error);
  EXPECT_TRUE(bad->loaded()->rejection().code == DOMExceptionCode::SyntaxError);
  RefPtr<FontFace> empty = FontFace::create(*doc, S("Buf"), FontFace::Source(Bytes{}), {}, es);
  EXPECT_TRUE(empty->status() == FontFace::Status::Error);
}

TEST(FontFace, CorruptAndTruncatedFontDataNeverCrashes) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  for (const char* name : {"geist-latin.woff2", "geist-latin.woff", "colr-test.ttf"}) {
    auto bytes = readFile(dataPath(name));
    ASSERT_TRUE(bytes.has_value());
    size_t loaded = 0, total = 0;
    for (size_t cut = 0; cut < bytes->size(); cut += std::max<size_t>(1, bytes->size() / 40)) {
      Bytes part(bytes->begin(), bytes->begin() + static_cast<long>(cut));
      RefPtr<FontFace> f = FontFace::create(*doc, S("T"), FontFace::Source(std::move(part)), {}, es);
      ++total;
      loaded += f->status() == FontFace::Status::Loaded;
    }
    EXPECT_LT(loaded, total);  // a truncated font is not accepted as a whole
    uint32_t seed = 12345;
    for (int round = 0; round < 24; ++round) {  // single- and multi-byte corruption
      Bytes mutated(bytes->begin(), bytes->end());
      for (int k = 0; k < 1 + round % 4; ++k) {
        seed = seed * 1664525u + 1013904223u;
        mutated[(seed >> 8) % mutated.size()] ^= static_cast<uint8_t>(seed >> 24);
      }
      RefPtr<FontFace> f = FontFace::create(*doc, S("M"), FontFace::Source(std::move(mutated)), {}, es);
      EXPECT_TRUE(f->status() == FontFace::Status::Loaded || f->status() == FontFace::Status::Error);
    }
  }
}

TEST(FontFace, HostileDescriptorTextNeverCrashes) {
  RefPtr<dom::Document> doc = inertDocument();
  ExceptionState es;
  std::vector<std::string> inputs = {"", "url(", "url(\"", "local(", "local(\"\\", "url(x) format(", "url(x) tech(", ",,,", "url(a),,url(b)",
                                     "U+", "U+-", "U+1-", "oblique", "oblique 999deg", "100 200 300", std::string(5000, '('),
                                     std::string(5000, ','), "url(" + std::string(100000, 'a') + ")", "\xff\xfe", "local(\"\\0\")"};
  for (const std::string& text : inputs) {
    for (const char* idl : {"src", "family", "weight", "stretch", "style", "unicodeRange", "display", "ascentOverride", "featureSettings"}) {
      auto n = normalizeFaceDescriptor(idl, String::fromUtf8(text));
      if (n) parseSourceList(*n), parseUnicodeRanges(*n);
    }
    FontFaceDescriptors d;
    d.unicodeRange = String::fromUtf8(text);
    RefPtr<FontFace> f = FontFace::create(*doc, String::fromUtf8(text), FontFace::Source(String::fromUtf8(text)), d, es);
    EXPECT_TRUE(f != nullptr);
    parseSourceList(String::fromUtf8(text));
    parseUnicodeRanges(String::fromUtf8(text));
    unescapeCSSString(String::fromUtf8(text).view());
  }
  EXPECT_EQ(unescapeCSSString(u"a\\62 c\\\"d\\\n"), S("abc\"d"));
  EXPECT_EQ(unescapeCSSString(u"\\110000"), String::fromCodePoint(0xFFFD));
}

// --- loading from files ---------------------------------------------------------------------------------------

namespace {
const char* kGeistPage =
    "<style>@font-face{font-family:Geist;src:url(geist-latin.woff2) format('woff2')}"
    "p{font-family:Geist,serif;font-size:20px}</style><p id=p>Hello</p>";
}

TEST(FontFaceLoading, CssConnectedFaceLoadsLazilyAndTheFontListResolvesToIt) {
  Page page{S(kGeistPage)};
  FontFaceSet& set = page.fonts();
  ASSERT_EQ(set.faces().size(), 1u);
  RefPtr<FontFace> face = set.faces()[0];
  EXPECT_TRUE(face->isCSSConnected());
  EXPECT_TRUE(face->status() == FontFace::Status::Unloaded);
  EXPECT_EQ(face->fetchCount(), 0);  // nothing is fetched before a style needs the family
  EXPECT_EQ(face->familyName(), S("Geist"));
  // First FontList: the face is in its block period, so a stand-in with the fallback's metrics is invisible.
  fonts::FontList& first = page.list("p");
  EXPECT_TRUE(face->status() == FontFace::Status::Loading);
  EXPECT_EQ(face->fetchCount(), 1);
  EXPECT_TRUE(first.isLoadingFallback(first.primaryFont()));
  EXPECT_TRUE(page.doc->loadEventDelayCount() > 0);  // loads begun before the load event delay it
  uint32_t before = set.generation();
  page.settle();
  EXPECT_TRUE(face->status() == FontFace::Status::Loaded);
  EXPECT_TRUE(face->loaded()->state() == Promise::State::Fulfilled);
  EXPECT_GT(set.generation(), before);
  EXPECT_EQ(page.doc->loadEventDelayCount(), 0);
  fonts::FontList& second = page.list("p");
  EXPECT_FALSE(second.isLoadingFallback(second.primaryFont()));
  EXPECT_TRUE(second.primaryFont().dataRef().get() != nullptr);
  EXPECT_TRUE(second.primaryFont().dataRef().get() == face->fontDataFor(descriptionFor("Geist")).get() ||
              second.primaryFont().data().styleInfo().family == S("Geist"));
  EXPECT_EQ(second.primaryFont().data().styleInfo().family, S("Geist"));
  EXPECT_EQ(second.primaryFont().size(), 20.f);
}

TEST(FontFaceLoading, FailedSourceFallsThroughAndAllFailingIsAnError) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  RefPtr<FontFace> second = FontFace::create(*page.doc, S("Second"),
                                             FontFace::Source(S("url(missing.woff2), url(geist-latin.woff2) format('woff2')")), {}, es);
  RefPtr<FontFace> none = FontFace::create(*page.doc, S("None"), FontFace::Source(S("url(missing.woff2), url(also-missing.ttf)")), {}, es);
  RefPtr<FontFace> garbage = FontFace::create(*page.doc, S("Garbage"), FontFace::Source(S("url(geist-latin.expected.txt)")), {}, es);
  RefPtr<FontFace> skipped = FontFace::create(*page.doc, S("Skipped"),
                                              FontFace::Source(S("url(missing.eot) format('embedded-opentype'), url(colr-test.ttf)")), {}, es);
  for (auto* f : {second.get(), none.get(), garbage.get(), skipped.get()}) set.add(f, es);
  second->load();
  none->load();
  garbage->load();
  skipped->load();
  page.settle();
  EXPECT_TRUE(second->status() == FontFace::Status::Loaded);
  EXPECT_EQ(second->fetchCount(), 2);
  EXPECT_TRUE(none->status() == FontFace::Status::Error);
  EXPECT_TRUE(none->loaded()->state() == Promise::State::Rejected);
  EXPECT_TRUE(none->loaded()->rejection().code == DOMExceptionCode::NetworkError);
  EXPECT_TRUE(garbage->status() == FontFace::Status::Error);  // not a font: decoding fails
  EXPECT_TRUE(skipped->status() == FontFace::Status::Loaded);
  EXPECT_EQ(skipped->fetchCount(), 1);  // the unsupported format() was skipped without a fetch
  EXPECT_EQ(page.doc->loadEventDelayCount(), 0);
}

TEST(FontFaceLoading, LocalSourceUsesAnInstalledFont) {
  fonts::FontDatabase& db = fonts::FontDatabase::instance();
  const fonts::FaceRecord* record = nullptr;
  for (const fonts::FaceRecord& r : db.faces())
    if (!r.postScriptName.isEmpty() && !r.isHidden && r.renderable && db.findByPostScriptName(r.postScriptName)) {
      record = &r;
      break;
    }
  if (!record) return;  // no installed fonts on this machine
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  String src = String("local(\"") + record->postScriptName + "\")";
  RefPtr<FontFace> face = FontFace::create(*page.doc, S("Loc"), FontFace::Source(src), {}, es);
  face->load();
  EXPECT_TRUE(face->status() == FontFace::Status::Loaded);  // local fonts load synchronously
  EXPECT_EQ(face->fetchCount(), 0);
  RefPtr<FontFace> missing = FontFace::create(*page.doc, S("Loc2"), FontFace::Source(S("local(\"No Such Font Anywhere\")")), {}, es);
  missing->load();
  EXPECT_TRUE(missing->status() == FontFace::Status::Error);
}

TEST(FontFaceLoading, LocalSourceInTheFontListIsNotInvisible) {
  fonts::FontDatabase& db = fonts::FontDatabase::instance();
  String ps;
  for (const fonts::FaceRecord& r : db.faces())
    if (!r.postScriptName.isEmpty() && !r.isHidden && r.renderable && db.findByPostScriptName(r.postScriptName)) {
      ps = r.postScriptName;
      break;
    }
  if (ps.isEmpty()) return;
  String markup = String("<style>@font-face{font-family:L;src:local(\"") + ps + "\")}p{font-family:L}</style><p id=p>x</p>";
  Page page{markup};
  fonts::FontList& list = page.list("p");
  EXPECT_FALSE(list.isLoadingFallback(list.primaryFont()));  // no block period for a font that is already installed
  EXPECT_TRUE(page.fonts().faces()[0]->status() == FontFace::Status::Loaded);
}

TEST(FontFaceLoading, RebuildKeepsFacesOfUnchangedRules) {
  Page page{S(kGeistPage)};
  FontFaceSet& set = page.fonts();
  RefPtr<FontFace> face = set.faces()[0];
  page.doc->setStyleSheetsDirty(true);
  page.engine->recalcStyle();
  ASSERT_EQ(set.faces().size(), 1u);
  EXPECT_TRUE(set.faces()[0] == face);  // same rule, same face (state is kept)
  // A second style element adds a face; the first keeps its identity.
  ExceptionState es;
  RefPtr<dom::Element> style = page.doc->createElement(AtomicString("style"), es);
  style->setTextContent(S("@font-face{font-family:Other;src:url(colr-test.ttf)} @font-face{font-family:Broken}"), es);
  page.doc->head()->appendChild(style, es);
  page.engine->recalcStyle();
  ASSERT_EQ(set.faces().size(), 2u);  // the rule without src is ignored
  EXPECT_TRUE(set.faces()[0] == face);
  EXPECT_EQ(set.faces()[1]->familyName(), S("Other"));
  style->remove();
  page.engine->recalcStyle();
  EXPECT_EQ(set.faces().size(), 1u);
}

// --- the set API ---------------------------------------------------------------------------------------------

TEST(FontFaceSetApi, AddDeleteClearHasAndOrder) {
  Page page{S(kGeistPage)};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  RefPtr<FontFace> css = set.faces()[0];
  RefPtr<FontFace> a = FontFace::create(*page.doc, S("A"), FontFace::Source(S("url(a)")), {}, es);
  RefPtr<FontFace> b = FontFace::create(*page.doc, S("B"), FontFace::Source(S("url(b)")), {}, es);
  EXPECT_TRUE(set.add(a, es) == &set);
  set.add(b, es);
  set.add(a, es);  // already present: no change
  EXPECT_EQ(set.size(), 3u);
  auto entries = set.setlikeEntries();
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_TRUE(entries[0] == css && entries[1] == a && entries[2] == b);  // CSS-connected first, then insertion order
  EXPECT_TRUE(set.has(*css) && set.has(*a));
  // CSS-connected faces can be neither added to another position nor deleted (Font Loading §4.1).
  EXPECT_FALSE(set.deleteFace(css));
  EXPECT_EQ(set.size(), 3u);
  RefPtr<FontFaceSet> other = makeRef<FontFaceSet>(*page.doc);
  other->add(css, es);
  EXPECT_TRUE(es.hadException());
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidModificationError);
  es.clear();
  EXPECT_TRUE(set.deleteFace(a));
  EXPECT_FALSE(set.deleteFace(a));
  EXPECT_FALSE(set.has(*a));
  set.clear();
  EXPECT_EQ(set.size(), 1u);  // only the CSS-connected face stays
  EXPECT_TRUE(set.status() == FontFaceSet::LoadStatus::Loaded);
}

TEST(FontFaceSetApi, LoadCheckAndTextFilter) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  FontFaceDescriptors latin, cyrillic;
  latin.unicodeRange = "U+0-7F";
  cyrillic.unicodeRange = "U+400-4FF";
  RefPtr<FontFace> l = FontFace::create(*page.doc, S("Split"), FontFace::Source(S("url(geist-latin.woff2)")), latin, es);
  RefPtr<FontFace> c = FontFace::create(*page.doc, S("Split"), FontFace::Source(S("url(colr-test.ttf)")), cyrillic, es);
  set.add(l, es);
  set.add(c, es);
  EXPECT_FALSE(set.check(S("16px Split"), S("a"), es));  // matching face not loaded yet; check never starts a load
  EXPECT_EQ(l->fetchCount(), 0);
  EXPECT_TRUE(set.check(S("16px Nonexistent"), S("a"), es));  // no web face: nothing to wait for
  EXPECT_TRUE(set.check(S("16px Split"), S("\u0416"), es) == false);
  RefPtr<Promise> p = set.load(S("16px Split"), S("abc"), es);  // only the latin face covers "abc"
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(l->status() == FontFace::Status::Loading);
  EXPECT_TRUE(c->status() == FontFace::Status::Unloaded);
  page.settle();
  EXPECT_TRUE(p->state() == Promise::State::Fulfilled);
  const auto* faces = std::get_if<std::vector<WrappableRef>>(&p->value());
  ASSERT_TRUE(faces != nullptr);
  EXPECT_EQ(faces->size(), 1u);
  EXPECT_TRUE(set.check(S("16px Split"), S("abc"), es));
  EXPECT_FALSE(set.check(S("16px Split"), S("abc \u0416"), es));
  RefPtr<Promise> none = set.load(S("bold 12px Missing"), S(" "), es);
  EXPECT_TRUE(none->state() == Promise::State::Fulfilled);
  RefPtr<Promise> bad = set.load(S("not a font"), S(" "), es);
  EXPECT_TRUE(bad->state() == Promise::State::Rejected);
  EXPECT_TRUE(bad->rejection().code == DOMExceptionCode::SyntaxError);
  es.clear();
  set.check(S(""), S("x"), es);
  EXPECT_TRUE(es.hadException());
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
}

TEST(FontFaceSetApi, LoadRejectsWhenAFaceFails) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  set.add(FontFace::create(*page.doc, S("Bad"), FontFace::Source(S("url(missing.woff2)")), {}, es), es);
  RefPtr<Promise> p = set.load(S("12px Bad"), S("x"), es);
  page.settle();
  EXPECT_TRUE(p->state() == Promise::State::Rejected);
  EXPECT_TRUE(p->rejection().code == DOMExceptionCode::NetworkError);
}

TEST(FontFaceSetApi, EventsAndReady) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  std::vector<std::string> log;
  std::vector<size_t> counts;
  for (const char* type : {"loading", "loadingdone", "loadingerror"}) {
    std::string name = type;
    set.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([&log, &counts, name](dom::Event& e) {
                           log.push_back(name);
                           counts.push_back(static_cast<FontFaceSetLoadEvent&>(e).fontfaces().size());
                           EXPECT_TRUE(e.isTrusted());
                           EXPECT_FALSE(e.bubbles());
                         }),
                         false);
  }
  RefPtr<Promise> ready = set.ready();
  page.settle();
  EXPECT_TRUE(ready->isPending());  // a document that is still loading and was never laid out is not ready
  page.doc->setReadyState(dom::DocumentReadyState::Complete);
  page.settle();
  EXPECT_TRUE(ready->state() == Promise::State::Fulfilled);  // nothing loading, document complete
  EXPECT_TRUE(set.ready() == ready);                         // same promise while nothing changed
  RefPtr<FontFace> good = FontFace::create(*page.doc, S("G"), FontFace::Source(S("url(colr-test.ttf)")), {}, es);
  RefPtr<FontFace> bad = FontFace::create(*page.doc, S("B"), FontFace::Source(S("url(missing.ttf)")), {}, es);
  set.add(good, es);
  set.add(bad, es);
  good->load();
  EXPECT_TRUE(set.status() == FontFaceSet::LoadStatus::Loading);
  RefPtr<Promise> pending = set.ready();
  EXPECT_TRUE(pending != ready);  // a new loading episode makes a new pending promise
  EXPECT_TRUE(pending->isPending());
  bad->load();
  page.settle();
  EXPECT_TRUE(set.status() == FontFaceSet::LoadStatus::Loaded);
  EXPECT_TRUE(pending->state() == Promise::State::Fulfilled);
  ASSERT_EQ(log.size(), 3u);
  EXPECT_EQ(log[0], std::string("loading"));
  EXPECT_EQ(log[1], std::string("loadingdone"));
  EXPECT_EQ(log[2], std::string("loadingerror"));
  EXPECT_EQ(counts[1], 1u);
  EXPECT_EQ(counts[2], 1u);
}

TEST(FontFaceSetApi, DeletingTheLoadingFaceEndsTheEpisode) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  RefPtr<FontFace> f = FontFace::create(*page.doc, S("F"), FontFace::Source(S("url(colr-test.ttf)")), {}, es);
  set.add(f, es);
  f->load();
  EXPECT_TRUE(set.status() == FontFaceSet::LoadStatus::Loading);
  set.deleteFace(f);
  page.settle();
  EXPECT_TRUE(set.status() == FontFaceSet::LoadStatus::Loaded);
}

TEST(FontFaceSetApi, DocumentFontsWithoutAStyleEngine) {
  RefPtr<dom::Document> doc = inertDocument();
  FontFaceSet* a = documentFonts(*doc);
  ASSERT_TRUE(a != nullptr);
  EXPECT_TRUE(a == documentFonts(*doc));
  ExceptionState es;
  a->add(FontFace::create(*doc, S("X"), FontFace::Source(S("url(x)")), {}, es), es);
  EXPECT_EQ(a->size(), 1u);
}

TEST(FontFaceSetApi, DocumentFontsIsTheEnginesSet) {
  Page page{S("<p id=p>x</p>")};
  EXPECT_TRUE(documentFonts(*page.doc) == &page.fonts());
}

// --- matching: unicode-range, variable fonts, overrides, font-display ---------------------------------------------

TEST(FontFaceMatching, ProviderPicksTheStyleMatchedFaceAndItsMetrics) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  FontFaceDescriptors regular, bold;
  bold.weight = "700";
  bold.ascentOverride = "80%";
  bold.descentOverride = "20%";
  bold.lineGapOverride = "10%";
  RefPtr<FontFace> r = FontFace::create(*page.doc, S("Fam"), FontFace::Source(S("url(colr-test.ttf)")), regular, es);
  RefPtr<FontFace> b = FontFace::create(*page.doc, S("fam"), FontFace::Source(S("url(colr-test.ttf)")), bold, es);  // family names fold case
  set.add(r, es);
  set.add(b, es);
  EXPECT_TRUE(set.selectFace(descriptionFor("Fam", 400), S("Fam")) == r.get());
  EXPECT_TRUE(set.selectFace(descriptionFor("Fam", 700), S("FAM")) == b.get());
  EXPECT_TRUE(set.selectFace(descriptionFor("Fam", 650), S("Fam")) == b.get());
  EXPECT_TRUE(set.selectFace(descriptionFor("Nope", 400), S("Nope")) == nullptr);
  EXPECT_FALSE(set.metricsOverrideFor(descriptionFor("Fam", 400), S("Fam")).has_value());
  auto o = set.metricsOverrideFor(descriptionFor("Fam", 700), S("Fam"));
  ASSERT_TRUE(o.has_value());
  EXPECT_TRUE(o->ascent == std::optional<float>(0.8f));
  EXPECT_TRUE(o->descent == std::optional<float>(0.2f));
  EXPECT_TRUE(o->lineGap == std::optional<float>(0.1f));
  EXPECT_EQ(o->sizeAdjust, 1.f);
}

TEST(FontFaceMatching, UnicodeRangeFacePrefersTheLatinSubset) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  FontFaceDescriptors cyr, lat;
  cyr.unicodeRange = "U+400-4FF";
  lat.unicodeRange = "U+0-FF";
  RefPtr<FontFace> c = FontFace::create(*page.doc, S("Sub"), FontFace::Source(S("url(colr-test.ttf)")), cyr, es);
  RefPtr<FontFace> l = FontFace::create(*page.doc, S("Sub"), FontFace::Source(S("url(colr-test.ttf)")), lat, es);
  set.add(c, es);
  set.add(l, es);
  EXPECT_EQ(set.matchedFaces(descriptionFor("Sub"), S("Sub")).size(), 2u);
  EXPECT_TRUE(set.selectFace(descriptionFor("Sub"), S("Sub")) == l.get());
}

TEST(FontFaceMatching, SizeAdjustReachesTheFont) {
  Page page{S("<style>@font-face{font-family:Adj;src:url(colr-test.ttf);size-adjust:150%;ascent-override:50%}"
              "p{font-family:Adj;font-size:20px}</style><p id=p>x</p>")};
  page.list("p");
  page.settle();
  fonts::FontList& list = page.list("p");
  const fonts::Font& font = list.primaryFont();
  ASSERT_TRUE(font.metricsOverride().has_value());
  EXPECT_EQ(font.metricsOverride()->sizeAdjust, 1.5f);
  EXPECT_NEAR(*font.metricsOverride()->ascent, 0.5f, 1e-6);  // the descriptor as written; Font applies it to 20px * 150%
  EXPECT_EQ(font.metrics().ascent, 15.f);                     // what Chrome draws: 0.5 * 20 * 1.5
}

TEST(FontFaceMatching, VariableFaceIsPinnedToItsDescriptorRanges) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceDescriptors range;
  range.weight = "300 700";
  RefPtr<FontFace> ranged = FontFace::create(*page.doc, S("V1"), FontFace::Source(S("url(geist-latin.woff2)")), range, es);
  RefPtr<FontFace> pinned = FontFace::create(*page.doc, S("V2"), FontFace::Source(S("url(geist-latin.woff2)")), {}, es);
  page.fonts().add(ranged, es);
  page.fonts().add(pinned, es);
  ranged->load();
  pinned->load();
  page.settle();
  ASSERT_TRUE(ranged->status() == FontFace::Status::Loaded);
  auto wght = [](const RefPtr<fonts::FontData>& d) {
    for (const auto& c : d->coordinates())
      if (c.first == 0x77676874) return c.second;
    for (const auto& ax : d->variationAxes())  // the default master carries no explicit coordinates
      if (ax.tag == 0x77676874) return ax.defaultValue;
    return -1.f;
  };
  ASSERT_TRUE(ranged->rawData()->variationAxes().size() > 0);
  EXPECT_EQ(wght(ranged->fontDataFor(descriptionFor("V1", 500))), 500.f);
  EXPECT_EQ(wght(ranged->fontDataFor(descriptionFor("V1", 900))), 700.f);  // clamped to the descriptor range
  EXPECT_EQ(wght(ranged->fontDataFor(descriptionFor("V1", 100))), 300.f);
  EXPECT_EQ(wght(pinned->fontDataFor(descriptionFor("V2", 700))), 400.f);  // font-weight: normal pins wght to 400
  fonts::FontDescription withVariation = descriptionFor("V1", 500);
  withVariation.variations = {{0x77676874, 650.f}};
  EXPECT_EQ(wght(ranged->fontDataFor(withVariation)), 650.f);  // font-variation-settings wins
  EXPECT_TRUE(ranged->fontDataFor(descriptionFor("V1", 500)).get() == ranged->fontDataFor(descriptionFor("V1", 500)).get());  // cached
}

TEST(FontFaceMatching, VariableWeightIsNotSynthesized) {
  Page page{S("<style>@font-face{font-family:Var;src:url(geist-latin.woff2);font-weight:100 900}"
              "p{font-family:Var;font-size:20px;font-weight:700}</style><p id=p>Hello</p>")};
  page.list("p");
  page.settle();
  fonts::FontList& list = page.list("p");
  const fonts::Font& font = list.primaryFont();
  EXPECT_EQ(font.data().styleInfo().family, S("Geist"));
  EXPECT_FALSE(font.syntheticBold());  // the wght axis supplies the weight; emboldening it would double it
}

TEST(FontDisplay, PeriodsFollowTheTimeline) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  struct Case {
    const char* display;
    double at;
    FontFace::Period expected;
  };
  const Case cases[] = {
      {"auto", 0.0, FontFace::Period::Block},      {"auto", 2.9, FontFace::Period::Block},      {"auto", 3.1, FontFace::Period::Swap},
      {"block", 2.9, FontFace::Period::Block},     {"block", 100, FontFace::Period::Swap},      {"swap", 0.0, FontFace::Period::Swap},
      {"fallback", 0.05, FontFace::Period::Block}, {"fallback", 0.2, FontFace::Period::Swap},   {"fallback", 3.0, FontFace::Period::Swap},
      {"fallback", 3.2, FontFace::Period::Failure}, {"optional", 0.05, FontFace::Period::Block}, {"optional", 0.2, FontFace::Period::Failure}};
  for (const Case& c : cases) {
    FontFaceDescriptors d;
    d.display = c.display;
    RefPtr<FontFace> f = FontFace::create(*page.doc, S("P"), FontFace::Source(S("url(colr-test.ttf)")), d, es);
    f->load();  // loading, but the fetch's task has not run
    page.loop().advanceVirtualTime(c.at);
    EXPECT_TRUE(f->period() == c.expected);
    page.loop().runUntilIdle(100);
  }
}

TEST(FontDisplay, OptionalFaceFinishingLateIsNotUsed) {
  Page page{S("<style>@font-face{font-family:Opt;src:url(colr-test.ttf);font-display:optional}p{font-family:Opt}</style><p id=p>x</p>")};
  fonts::FontList& first = page.list("p");
  RefPtr<FontFace> face = page.fonts().faces()[0];
  EXPECT_TRUE(face->status() == FontFace::Status::Loading);
  EXPECT_TRUE(first.isLoadingFallback(first.primaryFont()));  // the short block period
  page.loop().advanceVirtualTime(0.5);                         // the load completes after the 100 ms block period
  page.settle();
  EXPECT_TRUE(face->status() == FontFace::Status::Loaded);
  EXPECT_FALSE(face->usable());
  fonts::FontList& list = page.list("p");
  EXPECT_FALSE(list.isLoadingFallback(list.primaryFont()));
  EXPECT_TRUE(list.primaryFont().dataRef().get() != face->rawData().get());  // the installed fallback is drawn
}

TEST(FontDisplay, SwapShowsTheFallbackAtOnceAndTheFontWhenItArrives) {
  Page page{S("<style>@font-face{font-family:Sw;src:url(colr-test.ttf);font-display:swap}p{font-family:Sw,serif}</style><p id=p>x</p>")};
  fonts::FontList& first = page.list("p");
  EXPECT_FALSE(first.isLoadingFallback(first.primaryFont()));
  EXPECT_TRUE(first.primaryFont().dataRef().get() != page.fonts().faces()[0]->rawData().get());
  page.settle();
  fonts::FontList& second = page.list("p");
  EXPECT_TRUE(second.primaryFont().dataRef().get() == page.fonts().faces()[0]->rawData().get());
}

TEST(FontDisplay, FinishedLoadsLeaveNoTimersAndBumpTheGeneration) {
  Page page{S("<style>@font-face{font-family:Blk;src:url(missing.ttf)}p{font-family:Blk}</style><p id=p>x</p>")};
  page.list("p");
  FontFaceSet& set = page.fonts();
  uint32_t before = set.generation();
  EXPECT_GT(page.loop().pendingTimerCount(), 0u);  // the 3 s block-period boundary
  page.settle();                                    // the load fails: the stand-in must give way to the fallback
  EXPECT_NE(set.generation(), before);
  EXPECT_EQ(page.loop().pendingTimerCount(), 0u);  // a settled face cancels its timers (headless quiescence)
  EXPECT_TRUE(set.faces()[0]->status() == FontFace::Status::Error);
  fonts::FontList& after = page.list("p");
  EXPECT_FALSE(after.isLoadingFallback(after.primaryFont()));
}

// --- robustness -----------------------------------------------------------------------------------------------

TEST(FontFaceSetApi, HostileFontStringsAndManyFaces) {
  Page page{S("<p id=p>x</p>")};
  ExceptionState es;
  FontFaceSet& set = page.fonts();
  for (int i = 0; i < 200; ++i) {
    std::string family = "Fam" + std::to_string(i % 7);
    set.add(FontFace::create(*page.doc, String::fromUtf8(family), FontFace::Source(S("url(missing.ttf)")), {}, es), es);
  }
  EXPECT_EQ(set.size(), 200u);
  std::vector<std::string> fontStrings = {"", "12px", "12px ", "bold", "\"", "12px \"Unclosed", std::string(10000, 'a'), "12px " + std::string(3000, ','),
                                          "calc(", "var(--x) 12px a", "12px Fam1, Fam2, 'Fam3'", "italic bold 12px/2 Fam1", "\xff\xff 12px a"};
  for (const std::string& s : fontStrings) {
    es.clear();
    set.check(String::fromUtf8(s), S("abc"), es);
    es.clear();
    RefPtr<Promise> p = set.load(String::fromUtf8(s), String(), es);
    EXPECT_TRUE(p != nullptr);
  }
  page.settle();
  set.clear();
  EXPECT_EQ(set.size(), 0u);
}

TEST(FontFaceLoading, DocumentGoingAwayDuringALoadIsSafe) {
  RefPtr<FontFace> face;
  {
    Page page{S(kGeistPage)};
    face = page.fonts().faces()[0];
    page.list("p");
    EXPECT_TRUE(face->status() == FontFace::Status::Loading);
  }  // the page, its engine and its set go away while the load is pending
  EXPECT_TRUE(face->status() == FontFace::Status::Loading || face->status() == FontFace::Status::Loaded);
}

// --- font-palette -----------------------------------------------------------------------------------------------

TEST(FontPalette, NormalLightDarkAndCustomPalettes) {
  Page page{S("<style>@font-palette-values --Mine { font-family: ColrFam; base-palette: 0; override-colors: 1 #ff0000, 2 rgb(0 0 255); }"
              "@font-palette-values --Other { font-family: Elsewhere; base-palette: 0; override-colors: 0 #00ff00 }</style><p id=p>x</p>")};
  auto bytes = readFile(dataPath("colr-test.ttf"));
  ASSERT_TRUE(bytes.has_value());
  RefPtr<fonts::FontData> data = fonts::FontData::loadFromMemory(SharedBuffer::create(ByteSpan(bytes->data(), bytes->size())));
  ASSERT_TRUE(data != nullptr);
  ASSERT_TRUE(data->colorGlyphs() != nullptr);
  ASSERT_TRUE(data->colorGlyphs()->palettes().has_value());
  fonts::FontDescription d = descriptionFor("ColrFam");
  auto opts = resolveFontPalette(*page.doc, d, S("ColrFam"), *data);
  EXPECT_EQ(opts.palette, 0);
  EXPECT_TRUE(opts.overrides.empty());
  d.paletteName = "light";
  opts = resolveFontPalette(*page.doc, d, S("ColrFam"), *data);
  EXPECT_EQ(opts.palette, 0);  // no CPAL v1 type flags: palette 0
  d.paletteName = "--Mine";
  opts = resolveFontPalette(*page.doc, d, S("ColrFam"), *data);
  ASSERT_EQ(opts.overrides.size(), 2u);
  EXPECT_EQ(opts.overrides[0].first, 1);
  EXPECT_NEAR(opts.overrides[0].second.r, 1.0, 0.01);
  EXPECT_EQ(opts.overrides[1].first, 2);
  EXPECT_NEAR(opts.overrides[1].second.b, 1.0, 0.01);
  opts = resolveFontPalette(*page.doc, d, S("Another"), *data);  // the rule names another family
  EXPECT_TRUE(opts.overrides.empty());
  d.paletteName = "--Missing";
  EXPECT_TRUE(resolveFontPalette(*page.doc, d, S("ColrFam"), *data).overrides.empty());
}

// --- Chrome parity: tests/probes/style-fontfaceset/api.chrome.json ----------------------------------------------------

namespace {

std::vector<std::vector<std::string>> probeRows() {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-fontfaceset/api.chrome.json");
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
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
    if (cells.size() == 4) rows.push_back(std::move(cells));
    start = end + 1;
  }
  return rows;
}

const char* statusName(FontFace::Status s) {
  switch (s) {
    case FontFace::Status::Unloaded: return "unloaded";
    case FontFace::Status::Loading: return "loading";
    case FontFace::Status::Loaded: return "loaded";
    case FontFace::Status::Error: return "error";
  }
  return "?";
}

String attribute(const FontFace& f, const std::string& name) {
  if (name == "style") return f.style();
  if (name == "weight") return f.weight();
  if (name == "stretch") return f.stretch();
  if (name == "unicodeRange") return f.unicodeRange();
  if (name == "featureSettings") return f.featureSettings();
  if (name == "variationSettings") return f.variationSettings();
  if (name == "display") return f.display();
  if (name == "ascentOverride") return f.ascentOverride();
  if (name == "descentOverride") return f.descentOverride();
  if (name == "lineGapOverride") return f.lineGapOverride();
  return f.family();
}

void setAttribute(FontFace& f, const std::string& name, const String& v, ExceptionState& es) {
  if (name == "style") f.setStyle(v, es);
  else if (name == "weight") f.setWeight(v, es);
  else if (name == "stretch") f.setStretch(v, es);
  else if (name == "unicodeRange") f.setUnicodeRange(v, es);
  else if (name == "featureSettings") f.setFeatureSettings(v, es);
  else if (name == "variationSettings") f.setVariationSettings(v, es);
  else if (name == "display") f.setDisplay(v, es);
  else if (name == "ascentOverride") f.setAscentOverride(v, es);
  else if (name == "descentOverride") f.setDescentOverride(v, es);
  else if (name == "lineGapOverride") f.setLineGapOverride(v, es);
}

}  // namespace

TEST(FontFaceChromeProbe, DescriptorsFamilySrcBufferAndCheck) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 200u);
  RefPtr<dom::Document> doc = inertDocument();
  auto fontBytes = readFile(dataPath("colr-test.ttf"));
  ASSERT_TRUE(fontBytes.has_value());
  size_t exact = 0, total = 0;
  std::vector<std::string> misses;
  auto expect = [&](const std::vector<std::string>& r, const std::string& got) {
    ++total;
    if (got == r[3]) ++exact;
    else misses.push_back(r[0] + " " + r[1] + " [" + r[2] + "]: got \"" + got + "\" chrome \"" + r[3] + "\"");
  };
  for (const auto& r : rows) {
    ExceptionState es;
    const String input = String::fromUtf8(r[2]);
    if (r[0] == "desc") {
      FontFaceDescriptors d;
      if (r[1] == "style") d.style = input;
      else if (r[1] == "weight") d.weight = input;
      else if (r[1] == "stretch") d.stretch = input;
      else if (r[1] == "unicodeRange") d.unicodeRange = input;
      else if (r[1] == "featureSettings") d.featureSettings = input;
      else if (r[1] == "variationSettings") d.variationSettings = input;
      else if (r[1] == "display") d.display = input;
      else if (r[1] == "ascentOverride") d.ascentOverride = input;
      else if (r[1] == "descentOverride") d.descentOverride = input;
      else if (r[1] == "lineGapOverride") d.lineGapOverride = input;
      RefPtr<FontFace> f = FontFace::create(*doc, S("F"), FontFace::Source(S("url(x)")), d, es);
      expect(r, std::string(statusName(f->status())) + "|" + attribute(*f, r[1]).toUtf8());
    } else if (r[0] == "set") {
      RefPtr<FontFace> f = FontFace::create(*doc, S("F"), FontFace::Source(S("url(x)")), {}, es);
      setAttribute(*f, r[1], input, es);
      expect(r, es.hadException() ? std::string("SyntaxError") : "ok|" + attribute(*f, r[1]).toUtf8());
    } else if (r[0] == "family") {
      RefPtr<FontFace> f = FontFace::create(*doc, input, FontFace::Source(S("url(x)")), {}, es);
      expect(r, std::string(statusName(f->status())) + "|" + f->family().toUtf8());
    } else if (r[0] == "src") {
      RefPtr<FontFace> f = FontFace::create(*doc, S("F"), FontFace::Source(input), {}, es);
      expect(r, statusName(f->status()));
    } else if (r[0] == "buffer") {
      size_t n = static_cast<size_t>(std::atoi(r[2].c_str()));
      Bytes bytes = r[1] == "empty" ? Bytes() : Bytes(fontBytes->begin(), fontBytes->begin() + static_cast<long>(std::min(n, fontBytes->size())));
      RefPtr<FontFace> f = FontFace::create(*doc, S("B"), FontFace::Source(std::move(bytes)), {}, es);
      expect(r, statusName(f->status()));
    } else if (r[0] == "check") {
      RefPtr<FontFaceSet> set = makeRef<FontFaceSet>(*doc);
      bool ok = set->check(input, S(" "), es);
      expect(r, es.hadException() ? std::string("SyntaxError") : (ok ? "true" : "false"));
    }
  }
  double pct = total ? 100.0 * double(exact) / double(total) : 0;
  std::fprintf(stderr, "style-fontfaceset Chrome probe: %zu/%zu rows equal (%.2f%%)\n", exact, total, pct);
  for (const std::string& m : misses) std::fprintf(stderr, "  %s\n", m.c_str());
  EXPECT_GE(pct, 99.0);  // the floor: only calc() in weight descriptors differs
}

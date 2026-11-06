// Line boxes (docs/design/layout.md §10): InlineLayoutAlgorithm against what Chrome 156 does. The pages in
// tests/probes/layout-inline-lines were captured from it (extract_expected.py there says how); the other tests hold the
// parts of the contract with the block flow and with paint that the layout JSON does not show.
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>

#include "base/json.h"
#include "base/utf.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/cssom_view.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/inline/inline_layout_algorithm.h"
#include "layout/inline/lines/inline_box_state.h"
#include "layout/inline/lines/inline_lines.h"
#include "layout/inline/lines/justification.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/layout_json.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

std::string readFile(const std::string& path) {
  std::ifstream in(path);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

std::string probePath(const std::string& name) {
  return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-inline-lines/" + name;
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(StringView markup, int width = 1280, int height = 720) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(String(markup), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(width), LayoutUnit(height)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  LayoutBox& box(const char* id) { return static_cast<LayoutBox&>(*el(id).layoutObject()); }
  LayoutInline& inlineBox(const char* id) { return static_cast<LayoutInline&>(*el(id).layoutObject()); }
  // The LayoutText of the first Text child.
  LayoutText& text(const char* id) {
    dom::Node* c = el(id).firstChild();
    while (c && !c->isTextNode()) c = c->nextSibling();
    return static_cast<LayoutText&>(*c->layoutObject());
  }
  std::vector<PhysicalRect> rects(const char* id) {
    std::vector<PhysicalRect> out;
    // Of an inline box its own; of a block, or for what else has no rectangle of its own, those of the Text in it.
    const LayoutObject* o = el(id).layoutObject();
    if (o->isBox()) o = &text(id);
    std::span<const InlineFragmentRef> refs = o->isText() ? static_cast<const LayoutText*>(o)->fragmentRefs()
                                              : static_cast<const LayoutInline*>(o)->fragmentRefs();
    for (const InlineFragmentRef& ref : refs) {
      PhysicalRect r;
      if (resolveInlineFragmentRef(ref, &r)) out.push_back(r);
    }
    return out;
  }
  std::vector<const PhysicalLineBoxFragment*> lines(const char* id) {
    std::vector<const PhysicalLineBoxFragment*> out;
    for (const PhysicalFragmentLink& link : box(id).firstFragment()->children())
      if (link.fragment->isLineBox()) out.push_back(static_cast<const PhysicalLineBoxFragment*>(link.fragment.get()));
    return out;
  }
  std::vector<const PhysicalTextFragment*> textFragments(const char* id) {
    std::vector<const PhysicalTextFragment*> out;
    for (const PhysicalLineBoxFragment* line : lines(id)) {
      for (const PhysicalFragmentLink& child : line->children())
        if (child.fragment->isText()) out.push_back(static_cast<const PhysicalTextFragment*>(child.fragment.get()));
    }
    return out;
  }
};

std::u16string toUtf16(const std::string& s) { return std::u16string(String::fromUtf8(s).view()); }

std::string describeRect(const JsonValue& r) {
  std::string out = "[";
  for (size_t i = 0; i < r.size(); ++i) out += (i ? "," : "") + r[i].serialize();
  return out + "]";
}

// ARCHITECTURE.md §14.4: every number of a rectangle within 1px of Chrome's.
bool sameRect(const JsonValue& a, const JsonValue& b) {
  if (a.size() < 4 || b.size() < 4) return false;
  for (size_t i = 0; i < 4; ++i)
    if (std::abs(a[i].asNumber() - b[i].asNumber()) > 1) return false;
  return true;
}

// The differences between the page's Chrome reference and what we do, for paths not in `skip`. Offsets of text are the
// layout JSON's business (layout-cssom-view-json), so only rectangles count. With `firstFragmentIsLetter`, Chrome's
// first fragment of a Text is its ::first-letter text, which ours dumps elsewhere for now (same owner).
std::vector<std::string> compareWithChrome(const std::string& name, const std::set<std::string>& skip = {},
                                           bool firstFragmentIsLetter = false) {
  std::vector<std::string> out;
  std::string error;
  std::optional<JsonValue> expected = JsonValue::parse(readFile(probePath(name + ".expected.json")), &error);
  if (!expected) return {"cannot read the probe " + name + ": " + error};
  Page page(toUtf16(readFile(probePath(name + ".html"))));
  LayoutJsonPageInfo info;
  LayoutJsonOptions options;
  options.includeStyle = false;
  const JsonValue dump = dumpLayoutJson(*page.doc, *page.view, info, options);
  std::map<std::string, const JsonValue*> nodes;
  const std::string body = "/html[1]/body[1]";
  for (const JsonValue& n : dump["nodes"].asArray()) {
    const std::string& path = n["path"].asString();
    if (path.rfind(body, 0) == 0) nodes[path.size() == body.size() ? "/" : path.substr(body.size())] = &n;
  }
  for (const auto& [path, e] : expected->asObject()) {
    if (path == "#document" || skip.count(path)) continue;
    const auto found = nodes.find(path);
    if (found == nodes.end()) {
      out.push_back(path + ": missing");
      continue;
    }
    const JsonValue& ours = *found->second;
    if (e["box"].isNull() != ours["box"].isNull() || (!e["box"].isNull() && !sameRect(e["box"], ours["box"])))
      out.push_back(path + ": box " + describeRect(ours["box"]) + " Chrome " + describeRect(e["box"]));
    const JsonValue& rects = e.has("rects") ? e["rects"] : JsonValue::array();
    const JsonValue& ourRects = ours.has("rects") ? ours["rects"] : JsonValue::array();
    if (rects.size() != ourRects.size()) {
      out.push_back(path + ": " + std::to_string(ourRects.size()) + " rects, Chrome " + std::to_string(rects.size()));
    } else {
      for (size_t i = 0; i < rects.size(); ++i)
        if (!sameRect(rects[i], ourRects[i])) out.push_back(path + ": rect " + std::to_string(i));
    }
    std::map<std::string, const JsonValue*> ourText;
    if (ours.has("text")) {
      for (const JsonValue& t : ours["text"].asArray()) ourText[std::to_string(t["child"].asInt())] = &t["fragments"];
    }
    if (!e.has("text")) continue;
    for (const auto& [child, fragments] : e["text"].asObject()) {
      const size_t first = firstFragmentIsLetter ? 1 : 0;
      const auto theirs = ourText.find(child);
      const size_t ourCount = theirs == ourText.end() ? 0 : theirs->second->size();
      if (ourCount + first != fragments.size()) {
        out.push_back(path + " text " + child + ": " + std::to_string(ourCount) + " fragments, Chrome " +
                      std::to_string(fragments.size()));
        continue;
      }
      for (size_t i = 0; i < ourCount; ++i) {
        if (!sameRect(fragments[i + first], (*theirs->second)[i])) {
          out.push_back(path + " text " + child + " fragment " + std::to_string(i) + ": " +
                        describeRect((*theirs->second)[i]) + " Chrome " + describeRect(fragments[i + first]));
        }
      }
    }
  }
  return out;
}

void expectNoDifferences(const std::vector<std::string>& differences) {
  for (const std::string& d : differences) ADD_FAILURE() << d;
}

ConstraintSpace spaceFor(LayoutUnit inlineSize, WritingDirectionMode wd = {}) {
  ConstraintSpaceBuilder b(wd.mode, wd, true);
  b.setAvailableSize({inlineSize, kIndefiniteSize});
  b.setPercentageResolutionSize({inlineSize, kIndefiniteSize});
  return b.toConstraintSpace();
}

// A block flow in miniature: floats as rectangles at the line edges, and everything it is told, to check.
class FakeBlockFlow final : public InlineLayoutClient {
 public:
  struct Exclusion {
    LayoutUnit blockStart, blockEnd, left;
  };
  std::vector<Exclusion> exclusions;
  std::vector<std::pair<const LayoutBox*, LayoutUnit>> placedAfterLine;
  std::vector<const LayoutBox*> placedOnLine;
  bool acceptOnLine = true;

  std::vector<LineOpportunityBand> lineOpportunities(LayoutUnit blockOffset, LayoutUnit available) override {
    // As ExclusionSpace::allLayoutOpportunities: the largest rectangles. Beside a left float goes on down for ever.
    std::vector<LineOpportunityBand> bands;
    LayoutUnit top = blockOffset;
    for (const Exclusion& e : exclusions) {
      if (e.blockEnd <= top) continue;
      if (e.blockStart > top) bands.push_back({{LayoutUnit(), available, LayoutUnit(), available}, top, e.blockStart});
      bands.push_back({{e.left, available, e.left, available}, std::max(top, e.blockStart), LayoutUnit::max()});
      top = e.blockEnd;
    }
    bands.push_back({{LayoutUnit(), available, LayoutUnit(), available}, top, LayoutUnit::max()});
    return bands;
  }
  void placeFloatAfterLine(LayoutBox& box, LayoutUnit blockOffset) override { placedAfterLine.push_back({&box,
      blockOffset}); }
  LayoutUnit floatInlineSize(LayoutBox&) override { return LayoutUnit(30); }
  std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox& box, LayoutUnit,
                                                        const LineLayoutOpportunity& current) override {
    if (!acceptOnLine) return std::nullopt;
    placedOnLine.push_back(&box);
    LineLayoutOpportunity narrower = current;
    narrower.lineLeftOffset += LayoutUnit(30);
    return narrower;
  }
};

// Runs the lines of a box through the line-by-line interface, into a fragment of its own.
struct DrivenLines {
  ConstraintSpace space;
  BoxFragmentBuilder builder;
  InlineLinesLayouter lines;
  std::vector<InlineLineResult> results;
  DrivenLines(LayoutBox& box, LayoutUnit width, InlineLayoutClient* client, WritingDirectionMode wd = {})
      : space(spaceFor(width, wd)),
        builder(BlockNode(&box), space, wd),
        lines((builder.setInlineSize(width), InlineNode(&box)), space, nullptr, builder, client) {}
  void run(LayoutUnit blockOffset = LayoutUnit()) {
    LayoutUnit at = blockOffset;
    while (!lines.isFinished() && results.size() < 10000) {
      results.push_back(lines.layoutNextLine(at));
      if (!results.back().isEmptyLine && !results.back().isHiddenByLineClamp) at = results.back().blockEnd();
    }
  }
};

}  // namespace

// --- Chrome's geometry for whole pages -------------------------------------------------------------------------------

TEST(InlineLinesProbe, VerticalAlign) { expectNoDifferences(compareWithChrome("vertical-align")); }

TEST(InlineLinesProbe, VerticalAlignInQuirksMode) {
  // The root boxes differ by the body filling the viewport in quirks mode (layout-block-sizing).
  expectNoDifferences(compareWithChrome("vertical-align-quirks", {"/"}));
}

TEST(InlineLinesProbe, InlineBoxesAndBidi) { expectNoDifferences(compareWithChrome("inline-boxes-bidi")); }

TEST(InlineLinesProbe, BoxMetricsForTopAndBottomAlign) { expectNoDifferences(compareWithChrome("box-metrics")); }

TEST(InlineLinesProbe, TextAlignJustifyIndentAndHanging) {
  // div[7]: one ideograph more or less per line, because PingFang cannot be loaded and a font of other widths stands
  // in.
  expectNoDifferences(compareWithChrome("alignment", {"/div[7]"}));
}

TEST(InlineLinesProbe, WritingModes) { expectNoDifferences(compareWithChrome("writing-modes")); }

TEST(InlineLinesProbe, Ellipsis) { expectNoDifferences(compareWithChrome("ellipsis")); }

TEST(InlineLinesProbe, FirstLineAndMarkers) { expectNoDifferences(compareWithChrome("first-line-markers")); }

TEST(InlineLinesProbe, RelativePositioningBlocksInInlinesAndClamping) {
  expectNoDifferences(compareWithChrome(
      "positioned-clamp",
      {"/div[6]/div[1]",   // TEST_SKIP_UNTIL below: the static position's inline edge is layout-positioned's
       // decorated boxes have no fragment for the block inside them (see below)
       "/div[10]/span[1]", "/div[11]/span[1]",
       "/", "/div[10]", "/div[11]", "/div[12]"}));
}

TEST(InlineLinesProbe, RtlBlockLevelStaticPosition) {
  TEST_SKIP_UNTIL("layout-positioned");
  // StaticPositionEdges::Inline::End goes unread by the wave-0 OutOfFlowLayoutPart.
  const std::vector<std::string> differences = compareWithChrome("positioned-clamp");
  for (const std::string& d : differences)
    if (d.find("/div[6]/div[1]") != std::string::npos) ADD_FAILURE() << d;
}

TEST(InlineLinesProbe, TextCombine) {
  // div[15]: lang=ja reaches a different fallback font than Chrome's for now (see the report).
  expectNoDifferences(compareWithChrome("text-combine", {"/div[15]", "/div[15]/span[1]", "/div[15]/span[2]"}));
}

TEST(InlineLinesProbe, InitialLetterLinesBesideTheLetter) {
  // After a letter that overhangs its paragraph the next block clears it (layout-block-sizing), which is all p[9] to
  // p[11] differ by; those paragraphs are on their own in InitialLetter tests below.
  expectNoDifferences(compareWithChrome(
      "initial-letter", {"/", "/p[9]", "/p[10]", "/p[11]", "/p[10]/", "/p[11]/"}, true));
}

// --- Line height -----------------------------------------------------------------------------------------------------

TEST(InlineLines, LineHeightNormalIsEnlargedByEveryFontUsed) {
  // CSS Inline 3 §2, layout.md §10: Apple Color Emoji at 16px has a height of 26 for what CoreText draws.
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a>a</div><div id=b>a\U0001F600</div>"
         u"<div id=c style='line-height:20px'>a\U0001F600</div>");
  EXPECT_EQ(p.box("a").size().height, LayoutUnit(18));
  EXPECT_EQ(p.box("b").size().height, LayoutUnit(26));
  // The text box stays the primary font's, on the line's baseline.
  EXPECT_EQ(p.rects("b")[0].offset.top, LayoutUnit(6));
  EXPECT_EQ(p.rects("b")[0].size.height, LayoutUnit(18));
  // Not with a line-height of its own.
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(20));
}

TEST(InlineLines, QuirksModeBoxesWithoutTextAddNoStrut) {
  // HTML "line height calculation quirk": in the quirks modes, a line with only an atomic inline in an empty box.
  const char16_t* body = u"<style>div{font:16px Helvetica}img,i{display:inline-block;width:5px;height:5px}</style>"
                         u"<div id=a><i></i></div><div id=b><span><i></i></span></div><div id=c>x<br><i></i></div>";
  Page quirks(body);
  EXPECT_EQ(quirks.box("a").size().height, LayoutUnit(5));
  EXPECT_EQ(quirks.box("b").size().height, LayoutUnit(5));
  EXPECT_EQ(quirks.box("c").size().height, LayoutUnit(18 + 5));
  Page strict((std::u16string(u"<!doctype html>") + body).c_str());
  EXPECT_EQ(strict.box("a").size().height, LayoutUnit(18));
  EXPECT_EQ(strict.box("b").size().height, LayoutUnit(18));
  EXPECT_EQ(strict.box("c").size().height, LayoutUnit(18 * 2));
  Page limited((std::u16string(u"<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\" "
                               u"\"http://www.w3.org/TR/html4/loose.dtd\">") + body).c_str());
  EXPECT_EQ(limited.box("a").size().height, LayoutUnit(5));
}

TEST(InlineLines, LeadingFloorsTheOverSide) {
  // Blink's CalculateLeadingSpace: (19 - 18) / 2 goes under; a smaller line-height moves the text out of the line.
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a style='line-height:19px'>x</div>"
         u"<div id=b style='line-height:5px'>x</div><div id=c style='line-height:1.5'>x</div>");
  EXPECT_EQ(p.rects("a")[0].offset.top, LayoutUnit());
  EXPECT_EQ(p.box("b").size().height, LayoutUnit(5));
  EXPECT_EQ(p.rects("b")[0].offset.top, LayoutUnit(-7));
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(24));
  EXPECT_EQ(p.rects("c")[0].offset.top, LayoutUnit(3));
}

TEST(InlineLines, MetricsOfBaselines) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a>x</div>"
         u"<div id=b style='writing-mode:vertical-rl'>x</div>"
         u"<div id=c style='writing-mode:vertical-rl;text-orientation:sideways'>x</div>"
         u"<div id=d style='writing-mode:sideways-lr'>x</div>");
  EXPECT_TRUE(fontBaselineOf(p.box("a").style()) == FontBaseline::Alphabetic);
  EXPECT_TRUE(fontBaselineOf(p.box("b").style()) == FontBaseline::Central);
  EXPECT_TRUE(fontBaselineOf(p.box("c").style()) == FontBaseline::Alphabetic);
  EXPECT_TRUE(fontBaselineOf(p.box("d").style()) == FontBaseline::Alphabetic);
  const fonts::Font* font = primaryFontOf(p.box("a").style());
  ASSERT_OR_RETURN(font != nullptr);
  EXPECT_EQ(fontHeightOf(*font, FontBaseline::Alphabetic), (FontHeight{LayoutUnit(14), LayoutUnit(4)}));
  EXPECT_EQ(fontHeightOf(*font, FontBaseline::Central), (FontHeight{LayoutUnit(9), LayoutUnit(9)}));
  EXPECT_EQ(leadingSpaceFor(LayoutUnit(19), {LayoutUnit(14), LayoutUnit(4)}), (FontHeight{LayoutUnit(0), LayoutUnit(
      1)}));
  EXPECT_EQ(leadingSpaceFor(LayoutUnit(17), {LayoutUnit(14), LayoutUnit(4)}), (FontHeight{LayoutUnit(-1), LayoutUnit(
      0)}));
}

TEST(InlineLines, VerticalAlignOfAStyle) {
  Page p(u"<!doctype html><div id=a></div><div id=b style='vertical-align:sub'></div>"
         u"<div id=c style='vertical-align:super'></div><div id=d style='vertical-align:text-top'></div>"
         u"<div id=e style='vertical-align:text-bottom'></div><div id=f style='vertical-align:middle'></div>"
         u"<div id=g style='vertical-align:top'></div><div id=h style='vertical-align:bottom'></div>"
         u"<div id=i style='vertical-align:-webkit-baseline-middle'></div><div id=j style='vertical-align:3px'></div>"
         u"<div id=k style='vertical-align:50%'></div><div id=l style='vertical-align:calc(10% + 1px)'></div>"
         u"<div id=m style='vertical-align:0'></div>");
  const auto align = [&](const char* id) { return verticalAlignOf(p.box(id).style()); };
  EXPECT_TRUE(align("a") == VerticalAlign::Baseline);
  EXPECT_TRUE(align("b") == VerticalAlign::Sub);
  EXPECT_TRUE(align("c") == VerticalAlign::Super);
  EXPECT_TRUE(align("d") == VerticalAlign::TextTop);
  EXPECT_TRUE(align("e") == VerticalAlign::TextBottom);
  EXPECT_TRUE(align("f") == VerticalAlign::Middle);
  EXPECT_TRUE(align("g") == VerticalAlign::Top);
  EXPECT_TRUE(align("h") == VerticalAlign::Bottom);
  EXPECT_TRUE(align("i") == VerticalAlign::BaselineMiddle);
  EXPECT_TRUE(align("j") == VerticalAlign::Length);
  EXPECT_TRUE(align("k") == VerticalAlign::Length);
  EXPECT_TRUE(align("m") == VerticalAlign::Baseline);
  EXPECT_EQ(verticalAlignLength(p.box("j").style(), LayoutUnit(100)), LayoutUnit(3));
  EXPECT_EQ(verticalAlignLength(p.box("k").style(), LayoutUnit(100)), LayoutUnit(50));
  EXPECT_EQ(verticalAlignLength(p.box("l").style(), LayoutUnit(100)), LayoutUnit(11));
  EXPECT_FALSE(verticalAlignHasPercent(p.box("j").style()));
  EXPECT_TRUE(verticalAlignHasPercent(p.box("k").style()));
}

// --- Fragments -------------------------------------------------------------------------------------------------------

TEST(InlineLines, FragmentRefsOfTextAndInlineBoxes) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:100px}span{background:red}</style>"
         u"<div id=a>before <span id=s>wrapping across lines of text</span> after</div>");
  LayoutText& text = p.text("s");
  EXPECT_GE(text.fragmentRefs().size(), 2u);
  EXPECT_EQ(p.inlineBox("s").fragmentRefs().size(), text.fragmentRefs().size());
  for (const InlineFragmentRef& ref : text.fragmentRefs()) {
    PhysicalRect rect;
    const PhysicalFragment* f = resolveInlineFragmentRef(ref, &rect);
    ASSERT_OR_RETURN(f && f->isText());
    EXPECT_EQ(f->layoutObject(), &text);
    EXPECT_EQ(ref.containingBox, &p.box("a"));
  }
  // The box slices over the lines: edges on the first and last piece only.
  const auto boxAt = [&](size_t i) {
    return static_cast<const PhysicalBoxFragment*>(resolveInlineFragmentRef(p.inlineBox("s").fragmentRefs()[i],
        nullptr));
  };
  const size_t last = p.inlineBox("s").fragmentRefs().size() - 1;
  EXPECT_TRUE(boxAt(0)->isFirstForNode());
  EXPECT_FALSE(boxAt(0)->isLastForNode());
  EXPECT_FALSE(boxAt(last)->isFirstForNode());
  EXPECT_TRUE(boxAt(last)->isLastForNode());
  EXPECT_TRUE(boxAt(0)->isInlineBox());
}

TEST(InlineLines, SliceAndCloneEdges) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:120px}span{border:2px solid;padding:0 3px}"
         u".c{box-decoration-break:clone}</style><div id=a><span id=s>first second third</span></div>"
         u"<div id=b><span id=c class=c>first second third</span></div>");
  const auto piece = [&](const char* id, size_t i) {
    return static_cast<const PhysicalBoxFragment*>(resolveInlineFragmentRef(p.inlineBox(id).fragmentRefs()[i],
        nullptr));
  };
  ASSERT_OR_RETURN(p.inlineBox("s").fragmentRefs().size() >= 2);
  EXPECT_EQ(piece("s", 0)->borders().left, LayoutUnit(2));
  EXPECT_EQ(piece("s", 0)->borders().right, LayoutUnit());
  EXPECT_EQ(piece("s", 1)->borders().left, LayoutUnit());
  EXPECT_EQ(piece("s", 1)->borders().right, LayoutUnit(2));
  EXPECT_EQ(piece("s", 0)->padding().left, LayoutUnit(3));
  EXPECT_EQ(piece("s", 0)->padding().right, LayoutUnit());
  // Block sides are always there, and clone keeps all of them.
  EXPECT_EQ(piece("s", 1)->borders().top, LayoutUnit(2));
  EXPECT_EQ(piece("c", 0)->borders().right, LayoutUnit(2));
  EXPECT_EQ(piece("c", 1)->borders().left, LayoutUnit(2));
  EXPECT_EQ(piece("c", 1)->padding().left, LayoutUnit(3));
}

TEST(InlineLines, BoxWithoutDecorationsIsCulled) {
  // Blink's ShouldCreateBoxFragment: getClientRects answers with what is inside.
  Page p(u"<!doctype html><style>div{font:16px Helvetica}img{display:inline-block;width:30px;height:40px}</style>"
         u"<div id=d><span id=a>one<b>two</b>three</span> <a id=l><img id=i></a> <span id=m>x<big>y</big>z</span></div>"
         u"<div id=e><span id=f style='background:red'>one<b>two</b>three</span></div>");
  EXPECT_EQ(p.rects("a").size(), 3u);
  EXPECT_EQ(p.rects("f").size(), 1u);
  // Around an atomic inline a box has a rectangle of its own: the font's height, on the baseline.
  ASSERT_OR_RETURN(p.rects("l").size() == 1);
  const PhysicalRect link = p.rects("l")[0];
  EXPECT_EQ(link.size.height, LayoutUnit(18));
  EXPECT_EQ(link.size.width, LayoutUnit(30));
  // A child with other metrics: the parent has a box of its own.
  EXPECT_EQ(p.rects("m").size(), 1u);
  // Culled pieces are boxes of that inline, as consumers of fragmentRefs() expect.
  const InlineFragmentRef ref = p.inlineBox("a").fragmentRefs()[0];
  const PhysicalFragment* f = resolveInlineFragmentRef(ref, nullptr);
  ASSERT_OR_RETURN(f && f->isBox());
  EXPECT_EQ(f->layoutObject(), &p.inlineBox("a"));
  // Through the CSSOM as well.
  RefPtr<dom::DOMRectList> list = getClientRects(p.el("a"));
  EXPECT_EQ(list->length(), 3u);
}

TEST(InlineLines, CulledBoxWithOnlyABreak) {
  // Chrome: a rectangle without width where the <br> is.
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a><span id=s><br></span></div>");
  ASSERT_OR_RETURN(p.rects("s").size() == 1);
  EXPECT_EQ(p.rects("s")[0].size.width, LayoutUnit());
  EXPECT_EQ(p.rects("s")[0].size.height, LayoutUnit(18));
}

TEST(InlineLines, BidiReordersFragmentsPerLine) {
  // UAX #9 L2: logical "abc DEF ghi" with DEF right-to-left stays visually abc DEF ghi at level 0/1/0; in an RTL
  // paragraph the runs go right to left.
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:400px}</style><div id=a>abc אבג ghi</div>"
         u"<div id=b dir=rtl>abc אבג ghi</div>"
         u"<div id=c dir=rtl>abc <b id=i>אבג def</b> ghi</div>");
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() == 3);
  std::vector<PhysicalRect> rects = p.rects("a");
  ASSERT_OR_RETURN(rects.size() == 3);
  EXPECT_LT(rects[0].offset.left, rects[1].offset.left);
  EXPECT_LT(rects[1].offset.left, rects[2].offset.left);
  rects = p.rects("b");
  ASSERT_OR_RETURN(rects.size() == 3);
  // The fragments are in visual order: "ghi" of the logical end comes first in the line.
  EXPECT_LT(rects[0].offset.left, rects[1].offset.left);
  EXPECT_LT(rects[1].offset.left, rects[2].offset.left);
  const auto b = p.textFragments("b");
  EXPECT_EQ(b.front()->startOffset(), 8u);
  EXPECT_EQ(b.back()->startOffset(), 0u);
  EXPECT_EQ(b.back()->endOffset(), 3u);
  EXPECT_TRUE(p.lines("b")[0]->baseDirection() == TextDirection::Rtl);
  EXPECT_TRUE(p.lines("a")[0]->baseDirection() == TextDirection::Ltr);
  // A box split by reordering: one fragment per contiguous range, edges only on the outer ones.
  EXPECT_GE(p.inlineBox("i").fragmentRefs().size(), 1u);
}

TEST(InlineLines, BoxSplitByBidiHasItsEdgesOnTheOuterPieces) {
  // Logical ALEF-BET <b>GIMEL abc</b> ghi: visually GIMEL ALEF-BET abc ghi, with the box in two pieces around ALEF-BET.
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:400px}b{border:0 solid;border-width:0 4px}</style>"
         u"<div id=c>\u05D0\u05D1 <b id=i>\u05D2\u05D3 abc</b> ghi</div>");
  std::span<const InlineFragmentRef> refs = p.inlineBox("i").fragmentRefs();
  ASSERT_OR_RETURN(refs.size() == 2);
  PhysicalRect left, right;
  const auto* first = static_cast<const PhysicalBoxFragment*>(resolveInlineFragmentRef(refs[0], &left));
  const auto* second = static_cast<const PhysicalBoxFragment*>(resolveInlineFragmentRef(refs[1], &right));
  EXPECT_LT(left.offset.left + left.size.width, right.offset.left);
  EXPECT_EQ(first->borders().left, LayoutUnit(4));
  EXPECT_EQ(first->borders().right, LayoutUnit());
  EXPECT_EQ(second->borders().left, LayoutUnit());
  EXPECT_EQ(second->borders().right, LayoutUnit(4));
}

TEST(InlineLines, LineBoxHasTheInlineExtentOfItsContent) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px;white-space:nowrap}</style>"
         u"<div id=a>short</div><div id=b style='text-align:right'>short</div>"
         u"<div id=c>a text that does not fit in the box it is in at all</div>"
         u"<div id=d dir=rtl>a text that does not fit in the box it is in at all</div>");
  const auto lineRect = [&](const char* id) {
    for (const PhysicalFragmentLink& link : p.box(id).firstFragment()->children())
      if (link.fragment->isLineBox()) return PhysicalRect{link.offset, link.fragment->size()};
    return PhysicalRect();
  };
  EXPECT_LT(lineRect("a").size.width, LayoutUnit(100));
  EXPECT_EQ(lineRect("a").offset.left, LayoutUnit());
  EXPECT_EQ(lineRect("b").offset.left + lineRect("b").size.width, LayoutUnit(200));
  // Overflow shows in the fragment's scrollable overflow, to the side the direction says.
  EXPECT_GT(lineRect("c").size.width, LayoutUnit(200));
  EXPECT_EQ(lineRect("c").offset.left, LayoutUnit());
  EXPECT_LT(lineRect("d").offset.left, LayoutUnit());
  EXPECT_EQ(lineRect("d").offset.left + lineRect("d").size.width, LayoutUnit(200));
}

TEST(InlineLines, Baselines) {
  Page p(u"<!doctype html><style>body{font:16px Helvetica;margin:0}div{width:40px}</style>"
         u"<div id=a>one two three</div>"
         u"<span id=s style='display:inline-block;width:40px'>one two three</span>"
         u"<div id=v style='writing-mode:vertical-lr;height:100px'>one</div>");
  const PhysicalBoxFragment& f = *p.box("a").firstFragment();
  ASSERT_OR_RETURN(f.firstBaseline() && f.lastBaseline());
  EXPECT_EQ(*f.firstBaseline(), LayoutUnit(14));
  EXPECT_EQ(*f.lastBaseline(), LayoutUnit(18 * 2 + 14));
  // An inline-block sits on its last line's baseline (CSS 2.1 §10.8.1).
  const PhysicalBoxFragment& ib = *p.box("s").firstFragment();
  ASSERT_OR_RETURN(ib.lastBaseline().has_value());
  EXPECT_EQ(*ib.lastBaseline(), LayoutUnit(18 * 2 + 14));
  // Vertical-lr: the block side of the baseline is its descent (Blink's flipped lines).
  const PhysicalBoxFragment& v = *p.box("v").firstFragment();
  ASSERT_OR_RETURN(v.firstBaseline());
  EXPECT_EQ(*v.firstBaseline(), LayoutUnit(9));
}

TEST(InlineLines, RelativeOffsets) {
  Page p(u"<!doctype html><div id=a style='position:relative;left:5px;top:7px'></div>"
         u"<div id=b style='position:relative;right:5px;bottom:7px'></div>"
         u"<div id=c style='position:relative;left:5px;right:9px;top:7px;bottom:9px'></div>"
         u"<div id=d style='position:relative;left:10%;top:10%'></div><div id=e></div>");
  const LogicalSize available{LayoutUnit(100), LayoutUnit(200)};
  const WritingDirectionMode ltr(WritingMode::HorizontalTb, TextDirection::Ltr), rtl(WritingMode::HorizontalTb,
      TextDirection::Rtl);
  const WritingDirectionMode vrl(WritingMode::VerticalRl, TextDirection::Ltr), vlr(WritingMode::VerticalLr,
      TextDirection::Ltr);
  const WritingDirectionMode slr(WritingMode::SidewaysLr, TextDirection::Ltr);
  const auto offset = [&](const char* id, WritingDirectionMode wd) {
    return relativeOffsetForInline(p.box(id).style(), wd, available);
  };
  EXPECT_EQ(offset("a", ltr), (LogicalOffset{LayoutUnit(5), LayoutUnit(7)}));
  EXPECT_EQ(offset("b", ltr), (LogicalOffset{LayoutUnit(-5), LayoutUnit(-7)}));
  // left wins in LTR, right in RTL; top always (CSS Position 3 §3.3). In line coordinates, left is left anyway.
  EXPECT_EQ(offset("c", ltr), (LogicalOffset{LayoutUnit(5), LayoutUnit(7)}));
  EXPECT_EQ(offset("c", rtl), (LogicalOffset{LayoutUnit(-9), LayoutUnit(7)}));
  EXPECT_EQ(offset("d", ltr), (LogicalOffset{LayoutUnit(10), LayoutUnit(20)}));
  EXPECT_EQ(offset("e", ltr), LogicalOffset());
  // Vertical: inline is the page's y, block towards line-under: from the right in vertical-rl and vertical-lr alike.
  EXPECT_EQ(offset("a", vrl), (LogicalOffset{LayoutUnit(7), LayoutUnit(-5)}));
  EXPECT_EQ(offset("a", vlr), (LogicalOffset{LayoutUnit(7), LayoutUnit(-5)}));
  EXPECT_EQ(offset("a", slr), (LogicalOffset{LayoutUnit(-7), LayoutUnit(5)}));
  // An indefinite block size leaves percentages out.
  EXPECT_EQ(relativeOffsetForInline(p.box("d").style(), ltr, {LayoutUnit(100), kIndefiniteSize}),
            (LogicalOffset{LayoutUnit(10), LayoutUnit()}));
}

// --- Justification ---------------------------------------------------------------------------------------------------

TEST(InlineLines, JustifiedTextFillsTheLineAtItsOpportunities) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px;text-align:justify}</style>"
         u"<div id=a>The quick brown fox jumps over the lazy dog and keeps going.</div>");
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() >= 2);
  const ShapeResultView& shape = fragments[0]->shape();
  EXPECT_NEAR(shape.width, 200.f, 1.f);
  // The extra space is on the spaces; the shared shape result of the item did not change.
  float spaceAdvance = 0, letterAdvance = 0;
  const StringView text = fragments[0]->itemsData()->textContent.view();
  for (uint32_t i = shape.startGlyph; i < shape.endGlyph; ++i) {
    const fonts::ShapedGlyph& g = shape.result->glyphs[i];
    if (text[g.cluster] == ' ') spaceAdvance = std::max(spaceAdvance, g.advance);
    else letterAdvance = std::max(letterAdvance, g.advance);
  }
  EXPECT_GT(spaceAdvance, 4.45f);
  // The last line stays as it is: text-align-last auto.
  const float lastWidth = fragments.back()->shape().width;
  EXPECT_LT(lastWidth, 200.f);
  const auto& glyphs = fragments.back()->shape();
  float sum = 0;
  for (uint32_t i = glyphs.startGlyph; i < glyphs.endGlyph; ++i) sum += glyphs.result->glyphs[i].advance;
  EXPECT_NEAR(sum, lastWidth, 0.01f);
}

TEST(InlineLines, JustifyCountsCjkAndAtomicInlines) {
  // CSS Text 3 §7.3: both sides of an ideograph, not at the line edges.
  EXPECT_TRUE(isCjkIdeographOrSymbol(0x65E5));
  EXPECT_TRUE(isCjkIdeographOrSymbol(0x3042));
  EXPECT_TRUE(isCjkIdeographOrSymbol(0xFF01));
  EXPECT_TRUE(isCjkIdeographOrSymbol(0x1F600));
  EXPECT_FALSE(isCjkIdeographOrSymbol('a'));
  EXPECT_FALSE(isCjkIdeographOrSymbol(0x5D0));
  // A line of one word has no opportunity and aligns to the start.
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px;text-align:justify}</style>"
         u"<div id=a>word<br>word word</div><div id=b style='text-justify:none'>none none none none none none none "
             u"none "
         u"none none none none</div>");
  const auto a = p.textFragments("a");
  ASSERT_OR_RETURN(a.size() >= 2);
  EXPECT_LT(p.rects("a")[0].size.width, LayoutUnit(60));
  const auto b = p.textFragments("b");
  EXPECT_LT(b[0]->shape().width, 199.f);
}

// --- Truncation ------------------------------------------------------------------------------------------------------

TEST(InlineLines, EllipsisKeepsTheWholeTextHiddenAndAddsAVisibleCopy) {
  // CSS Overflow 3 §3 and Blink's LineTruncator: what layout queries see is untouched.
  Page p(u"<!doctype html><style>p{font:16px Helvetica;width:150px;white-space:nowrap;overflow:hidden;"
         u"text-overflow:ellipsis}</style><p id=a>A long text that does not fit the box</p><p id=b>short</p>");
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() == 3);
  const PhysicalTextFragment* whole = fragments[0];
  const PhysicalTextFragment* visible = fragments[1];
  const PhysicalTextFragment* ellipsis = fragments[2];
  EXPECT_TRUE(whole->shape().isEmpty());
  EXPECT_EQ(whole->startOffset(), 0u);
  EXPECT_EQ(whole->endOffset(), 37u);
  EXPECT_GT(whole->size().width, LayoutUnit(200));
  EXPECT_FALSE(visible->shape().isEmpty());
  EXPECT_LT(visible->endOffset(), 37u);
  EXPECT_FALSE(visible->isEllipsis());
  EXPECT_TRUE(ellipsis->isEllipsis());
  EXPECT_TRUE(ellipsis->textType() == PhysicalTextFragment::TextType::Generated);
  // The visible part with the ellipsis fits.
  EXPECT_LE(visible->size().width + ellipsis->size().width, LayoutUnit(150));
  // fragmentRefs(): only the whole text.
  ASSERT_EQ(p.text("a").fragmentRefs().size(), 1u);
  EXPECT_EQ(resolveInlineFragmentRef(p.text("a").fragmentRefs()[0], nullptr), whole);
  // What fits has no ellipsis.
  ASSERT_EQ(p.textFragments("b").size(), 1u);
  EXPECT_FALSE(p.textFragments("b")[0]->shape().isEmpty());
}

TEST(InlineLines, EllipsisInRtlGoesOnTheLeft) {
  Page p(u"<!doctype html><style>p{font:16px Helvetica;width:150px;white-space:nowrap;overflow:hidden;"
         u"text-overflow:ellipsis}</style><p id=a dir=rtl>אבג דהו זחט "
         u"יכל מנס עפצ קרש תאב גדה"
         u" וזח טיכ</p>");
  const auto lines = p.lines("a");
  ASSERT_OR_RETURN(lines.size() == 1);
  const std::vector<PhysicalFragmentLink>& children = lines[0]->children();
  PhysicalOffset ellipsis, visible;
  LayoutUnit visibleWidth;
  bool found = false;
  for (const PhysicalFragmentLink& child : children) {
    if (!child.fragment->isText()) continue;
    const auto& t = static_cast<const PhysicalTextFragment&>(*child.fragment);
    if (t.isEllipsis()) {
      ellipsis = child.offset;
      found = true;
    } else if (!t.shape().isEmpty()) {
      visible = child.offset;
      visibleWidth = t.size().width;
    }
  }
  ASSERT_OR_RETURN(found);
  EXPECT_LE(ellipsis.left, visible.left);
  // The visible text keeps its right edge at the box's right edge.
  PhysicalOffset lineOffset;
  for (const PhysicalFragmentLink& link : p.box("a").firstFragment()->children())
    if (link.fragment->isLineBox()) lineOffset = link.offset;
  EXPECT_EQ(lineOffset.left + visible.left + visibleWidth, LayoutUnit(150));
}

TEST(InlineLines, FirstCharacterIsClippedRatherThanEllipsed) {
  Page p(u"<!doctype html><style>p{font:16px Helvetica;width:5px;white-space:nowrap;overflow:hidden;"
         u"text-overflow:ellipsis}</style><p id=a>WWW</p>");
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() == 3);
  EXPECT_EQ(fragments[1]->endOffset() - fragments[1]->startOffset(), 1u);
}

TEST(InlineLines, LineClampCutsTheLastLineAndKeepsTheOthersInTheOverflow) {
  Page p(u"<!doctype html><style>p{font:16px Helvetica;width:150px;overflow:hidden;display:-webkit-box;"
         u"-webkit-line-clamp:2;-webkit-box-orient:vertical}</style>"
         u"<p id=a>The quick brown fox jumps over the lazy dog and keeps running through the wide green meadow.</p>"
         u"<p id=b>short</p>");
  EXPECT_EQ(p.box("a").size().height, LayoutUnit(36));
  EXPECT_EQ(p.box("b").size().height, LayoutUnit(18));
  EXPECT_GT(p.box("a").firstFragment()->scrollableOverflow().size.height, LayoutUnit(36));
  bool hasEllipsis = false;
  for (const LayoutObject* o = p.box("a").firstChild(); o; o = o->nextInPreOrder(&p.box("a"))) {
    if (!o->isBox()) continue;
    const PhysicalBoxFragment* f = static_cast<const LayoutBox*>(o)->firstFragment();
    if (!f) continue;
    for (const PhysicalFragmentLink& link : f->children()) {
      if (!link.fragment->isLineBox()) continue;
      for (const PhysicalFragmentLink& c : static_cast<const PhysicalLineBoxFragment&>(*link.fragment).children()) {
        if (c.fragment->isText() && static_cast<const PhysicalTextFragment&>(*c.fragment).isEllipsis(
            )) hasEllipsis = true;
      }
    }
  }
  EXPECT_TRUE(hasEllipsis);
  for (const PhysicalTextFragment* f : p.textFragments("b")) EXPECT_FALSE(f->isEllipsis());
}

TEST(InlineLines, HangingSpacesStayOutOfTheLineBox) {
  // CSS Text 3 §4.1.3: preserved spaces at the end of a wrapped line hang; text-align does not see them.
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:100px;white-space:pre-wrap}</style>"
         u"<div id=a style='text-align:right'>aaaaaaaa          bbbbb</div>"
         u"<div id=b dir=rtl>aaaaaaaa          bbbbb</div>");
  const std::vector<PhysicalRect> rects = p.rects("a");
  ASSERT_OR_RETURN(rects.size() >= 2);
  // The text proper ends at the box's right edge; the spaces go past it.
  EXPECT_NEAR((rects[0].offset.left + rects[0].size.width).toFloat(), 100.f, 1.f);
  const std::vector<PhysicalRect> rtl = p.rects("b");
  ASSERT_OR_RETURN(rtl.size() >= 2);
  // In an RTL line they are on the left of the box.
  EXPECT_LT(rtl[0].offset.left, LayoutUnit());
}

// --- ::first-line ----------------------------------------------------------------------------------------------------

TEST(InlineLines, FirstLineStyleMakesTheFirstLineItsOwn) {
  Page p(u"<!doctype html><style>p{font:16px Helvetica;width:200px;margin:0}p::first-line{font-size:32px}</style>"
         u"<p id=a>first line big and the rest of the text is smaller</p>");
  const auto lines = p.lines("a");
  ASSERT_OR_RETURN(lines.size() >= 2);
  EXPECT_TRUE(lines[0]->isFirstLineStyle());
  EXPECT_FALSE(lines[1]->isFirstLineStyle());
  EXPECT_EQ(lines[0]->size().height, LayoutUnit(37));
  EXPECT_EQ(lines[1]->size().height, LayoutUnit(18));
  const auto fragments = p.textFragments("a");
  EXPECT_TRUE(fragments[0]->isFirstLineStyle());
  EXPECT_FALSE(fragments[1]->isFirstLineStyle());
}

// --- text-combine-upright --------------------------------------------------------------------------------------------

TEST(InlineLines, CombinedTextTakesOneEmAcrossTheLine) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;writing-mode:vertical-rl;height:200px}"
         u"span{text-combine-upright:all}</style><div id=a>ab<span id=c>12</span>cd</div>"
         u"<div id=e>ab<span id=s>  </span>cd</div>");
  const PhysicalRect box = p.rects("c")[0];
  // Its box: 1em along the line, the font's height across it.
  EXPECT_EQ(box.size.height, LayoutUnit(16));
  EXPECT_EQ(box.size.width, LayoutUnit(18));
  // The text inside has the width of the text, centered: squeezing it is for the painter.
  const std::vector<PhysicalRect> text = p.rects("a");
  ASSERT_OR_RETURN(!text.empty());
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() == 3);
  EXPECT_EQ(fragments[1]->size().height, LayoutUnit(16));
  EXPECT_GT(fragments[1]->size().width, LayoutUnit(17));
  // All spaces: no text, the room stays.
  const auto spaces = p.textFragments("e");
  ASSERT_OR_RETURN(spaces.size() == 2);
  std::vector<PhysicalOffset> offsets;
  for (const PhysicalFragmentLink& child : p.lines("e")[0]->children())
    if (child.fragment->isText()) offsets.push_back(child.offset);
  EXPECT_NEAR((offsets[1].top - offsets[0].top).toFloat(), spaces[0]->size().height.toFloat() + 16.f, 1.f);
}

// --- initial-letter --------------------------------------------------------------------------------------------------

TEST(InitialLetter, ScalesToTheLinesItSpansAndLinesWrapAroundIt) {
  Page p(u"<!doctype html><style>p{font:16px/20px "
      u"Helvetica;width:200px;margin:0}p::first-letter{initial-letter:3}</style>"
         u"<p id=a>Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut "
             u"labore et "
         u"dolore magna aliqua.</p>");
  const auto fragments = p.textFragments("a");
  ASSERT_OR_RETURN(fragments.size() >= 6);
  const PhysicalTextFragment* letter = fragments[0];
  EXPECT_EQ(letter->endOffset() - letter->startOffset(), 1u);
  // CSS Inline 3 §5.2: from the cap height of the first line to the baseline of the third: (2 x 20 + capHeight) /
  // capHeight.
  ASSERT_OR_RETURN(letter->shape().result);
  EXPECT_NEAR(letter->shape().result->font->size(), 71.8f, 0.6f);
  // Its text box as Chrome's: the ink width, the height of the unscaled font.
  EXPECT_NEAR(letter->size().width.toFloat(), 33.06f, 0.1f);
  EXPECT_EQ(letter->size().height, LayoutUnit(18));
  // Three lines beside it.
  const std::vector<PhysicalRect> rects = p.rects("a");
  ASSERT_OR_RETURN(rects.size() >= 5);
  EXPECT_NEAR(rects[0].offset.left.toFloat(), 33.06f, 0.1f);
  EXPECT_NEAR(rects[2].offset.left.toFloat(), 33.06f, 0.1f);
  EXPECT_EQ(rects[3].offset.left, LayoutUnit());
  EXPECT_EQ(p.box("a").size().height, LayoutUnit(20 * 6));
}

TEST(InitialLetter, RaisedLetterMovesTheLinesDown) {
  Page p(u"<!doctype html><style>p{font:16px/20px Helvetica;width:200px;margin:0}#a::first-letter{initial-letter:3 2}"
         u"#b::first-letter{initial-letter:3 1}#c::first-letter{initial-letter:3 "
             u"raise}#d::first-letter{initial-letter:2.5}"
         u"</style><p id=a>Lorem ipsum dolor sit amet, consectetur adipiscing elit</p>"
         u"<p id=b>Lorem ipsum dolor sit amet, consectetur adipiscing elit</p>"
         u"<p id=c>Lorem ipsum dolor sit amet, consectetur adipiscing elit</p>"
         u"<p id=d>Lorem ipsum dolor sit amet, consectetur adipiscing elit</p>");
  EXPECT_EQ(p.rects("a")[0].offset.top, LayoutUnit(21));
  EXPECT_EQ(p.rects("b")[0].offset.top, LayoutUnit(41));
  EXPECT_EQ(p.rects("c")[0].offset.top, LayoutUnit(41));
  // A size between lines takes the line it reaches, with nothing moved.
  EXPECT_EQ(p.rects("d")[0].offset.top, LayoutUnit(1));
}

TEST(InitialLetter, DecorationsWidenTheBoxLinesWrapAround) {
  Page p(u"<!doctype html><style>p{font:16px/20px Helvetica;width:200px;margin:0}"
         u"p::first-letter{initial-letter:3;margin-right:5px;padding-left:3px;border-left:2px solid}</style>"
         u"<p id=a dir=rtl>Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor "
             u"incididunt</p>"
         u"<p id=b>Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt</p>");
  EXPECT_NEAR(p.rects("b")[0].offset.left.toFloat(), 43.06f, 0.1f);
  const PhysicalRect first = p.rects("a")[0];
  EXPECT_NEAR((first.offset.left + first.size.width).toFloat(), 156.94f, 1.f);
}

TEST(InitialLetter, OnlyOnFirstLetter) {
  // Chrome: an inline-block ::before with initial-letter is an ordinary atomic inline.
  Page p(u"<!doctype html><style>p{font:16px/20px Helvetica;margin:0}p::before{content:'Z';display:inline-block;"
         u"initial-letter:3}</style><p id=a>text</p>");
  EXPECT_EQ(p.box("a").size().height, LayoutUnit(20));
}

// --- Line by line, for the block flow --------------------------------------------------------------------------------

TEST(InlineLinesClient, LinesTakeTheOpportunityAtTheirBlockOffset) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px}</style>"
         u"<div id=a>The quick brown fox jumps over the lazy dog and keeps running through the wide green "
             u"meadow.</div>");
  FakeBlockFlow flow;
  flow.exclusions.push_back({LayoutUnit(), LayoutUnit(30), LayoutUnit(100)});
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  ASSERT_OR_RETURN(driven.results.size() >= 3);
  EXPECT_EQ(driven.results[0].blockOffset, LayoutUnit());
  EXPECT_EQ(driven.results[0].blockSize, LayoutUnit(18));
  // Second line top at 18 < 30: still beside the float; third below it, at the full width.
  EXPECT_EQ(driven.results[1].blockOffset, LayoutUnit(18));
  EXPECT_EQ(driven.results[2].blockOffset, LayoutUnit(36));
  RefPtr<const LayoutResult> result = driven.builder.toBoxFragment();
  std::vector<PhysicalFragmentLink> lines;
  for (const PhysicalFragmentLink& link : result->fragment().children())
    if (link.fragment->isLineBox()) lines.push_back(link);
  ASSERT_OR_RETURN(lines.size() >= 3);
  EXPECT_EQ(lines[0].offset.left, LayoutUnit(100));
  EXPECT_LE(lines[0].fragment->size().width, LayoutUnit(100));
  EXPECT_EQ(lines[2].offset.left, LayoutUnit());
  EXPECT_GT(lines[2].fragment->size().width, LayoutUnit(100));
}

TEST(InlineLinesClient, ALineThatDoesNotFitBesideAFloatMovesBelowIt) {
  Page p(
      u"<!doctype html><style>div{font:16px Helvetica;width:200px}</style><div id=a>Incomprehensibilities one</div>");
  FakeBlockFlow flow;
  flow.exclusions.push_back({LayoutUnit(), LayoutUnit(50), LayoutUnit(150)});
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  ASSERT_OR_RETURN(!driven.results.empty());
  EXPECT_EQ(driven.results[0].blockOffset, LayoutUnit(50));
}

TEST(InlineLinesClient, FloatsOnTheLineAndAfterIt) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:100px}i{float:left;width:30px;height:30px}</style>"
         u"<div id=a>one <span><i id=f></i></span>two three four five six</div>");
  {
    FakeBlockFlow flow;
    DrivenLines driven(p.box("a"), LayoutUnit(100), &flow);
    driven.run();
    EXPECT_EQ(flow.placedOnLine.size(), 1u);
    EXPECT_EQ(flow.placedAfterLine.size(), 0u);
  }
  {
    FakeBlockFlow flow;
    flow.acceptOnLine = false;
    DrivenLines driven(p.box("a"), LayoutUnit(100), &flow);
    driven.run();
    EXPECT_EQ(flow.placedOnLine.size(), 0u);
    ASSERT_OR_RETURN(flow.placedAfterLine.size() == 1);
    EXPECT_EQ(flow.placedAfterLine[0].first, &p.box("f"));
    // CSS 2.1 §9.5.1 rule 6: not higher than the next line.
    EXPECT_EQ(flow.placedAfterLine[0].second, LayoutUnit(18));
  }
}

TEST(InlineLinesClient, AFloatIsAskedForOnceWhenALineIsBrokenAgain) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px}i{float:left;width:30px;height:30px}</style>"
         u"<div id=a><span><i id=f></i></span>Incomprehensibilities</div>");
  FakeBlockFlow flow;
  flow.exclusions.push_back({LayoutUnit(), LayoutUnit(50), LayoutUnit(150)});
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  EXPECT_EQ(flow.placedOnLine.size(), 1u);
}

TEST(InlineLinesClient, AFloatPlacedOnABrokenLineMakesItAskForOpportunitiesAgain) {
  // Beside a left float the word does not fit once another float went on the line: the line moves down, and the first
  // float's opportunities are out of date there.
  class FlowWithFloat final : public InlineLayoutClient {
   public:
    int queries = 0;
    std::vector<LineOpportunityBand> lineOpportunities(LayoutUnit from, LayoutUnit available) override {
      ++queries;
      std::vector<LineOpportunityBand> bands;
      if (from < LayoutUnit(30)) {
        bands.push_back({{LayoutUnit(120), available, LayoutUnit(120), available}, from, LayoutUnit::max()});
        from = LayoutUnit(30);
      }
      bands.push_back({{LayoutUnit(), available, LayoutUnit(), available}, from, LayoutUnit::max()});
      return bands;
    }
    void placeFloatAfterLine(LayoutBox&, LayoutUnit) override {}
    LayoutUnit floatInlineSize(LayoutBox&) override { return LayoutUnit(20); }
    std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox&, LayoutUnit,
                                                          const LineLayoutOpportunity& o) override {
      return o;
    }
  };
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:200px}i{float:left}</style>"
         u"<div id=a><span><i id=f></i></span>Incomprehensibilities</div>");
  FlowWithFloat flow;
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  EXPECT_EQ(flow.queries, 2);
  size_t nonEmpty = 0;
  for (const InlineLineResult& r : driven.results) {
    if (r.isEmptyLine) continue;
    ++nonEmpty;
    EXPECT_EQ(r.blockOffset, LayoutUnit(30));
  }
  EXPECT_EQ(nonEmpty, 1u);
}

TEST(InlineLinesClient, EmptyLinesTakeNoRoomAndHaveBoxesWithoutSize) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a><span id=s></span></div><div id=b> </div>");
  {
    FakeBlockFlow flow;
    DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
    driven.run(LayoutUnit(7));
    ASSERT_OR_RETURN(driven.results.size() == 1);
    EXPECT_TRUE(driven.results[0].isEmptyLine);
    EXPECT_EQ(driven.results[0].blockSize, LayoutUnit());
    EXPECT_FALSE(driven.results[0].baseline.has_value());
    EXPECT_EQ(driven.builder.childCount(), 1u);
    EXPECT_EQ(p.inlineBox("s").fragmentRefs().size(), 1u);
  }
  // InlineLayoutAlgorithm's caller of today takes any child for content: there the box waits for a line, in vain here.
  EXPECT_EQ(p.box("a").size().height, LayoutUnit());
  EXPECT_EQ(p.box("a").firstFragment()->children().size(), 0u);
}

TEST(InlineLinesClient, BlockInInlineIsTheCallersToLayOut) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a>before<span>in<p "
      u"id=p>para</p>after</span>end</div>");
  FakeBlockFlow flow;
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  size_t blocks = 0, lines = 0;
  for (const InlineLineResult& r : driven.results) {
    if (r.blockInInline) ++blocks;
    else if (!r.isEmptyLine) ++lines;
  }
  EXPECT_EQ(blocks, 1u);
  EXPECT_EQ(lines, 2u);
}

TEST(InlineLinesClient, ReportsBaselineAndClearOfAForcedBreak) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica}</style><div id=a>one<br "
      u"style='clear:left'>two<br>three</div>");
  FakeBlockFlow flow;
  DrivenLines driven(p.box("a"), LayoutUnit(200), &flow);
  driven.run();
  ASSERT_OR_RETURN(driven.results.size() == 3);
  ASSERT_OR_RETURN(driven.results[0].baseline.has_value());
  EXPECT_EQ(*driven.results[0].baseline, LayoutUnit(14));
  EXPECT_EQ(*driven.results[1].baseline, LayoutUnit(18 + 14));
  EXPECT_TRUE(driven.results[0].clearAfter == style::EClear::Left);
  EXPECT_TRUE(driven.results[1].clearAfter == style::EClear::None);
  EXPECT_EQ(driven.lines.linesPlaced(), 3u);
}

TEST(InlineLinesClient, AMeasuringPassLeavesTheFragmentRefsAlone) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:100px}</style><div id=a>one two three four five "
      u"six</div>");
  const size_t before = p.text("a").fragmentRefs().size();
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, {}, true);
  b.setAvailableSize({LayoutUnit(1000), kIndefiniteSize});
  b.setCacheSlot(CacheSlot::Measure);
  const ConstraintSpace space = b.toConstraintSpace();
  BoxFragmentBuilder builder(BlockNode(&p.box("a")), space, {});
  builder.setInlineSize(LayoutUnit(1000));
  InlineLayoutAlgorithm algorithm(InlineNode(&p.box("a")), space, nullptr, builder);
  algorithm.layout();
  EXPECT_EQ(builder.childCount(), 1u);
  EXPECT_EQ(p.text("a").fragmentRefs().size(), before);
}

TEST(InlineLinesClient, ALaterLayoutReplacesTheFragmentRefs) {
  Page p(u"<!doctype html><style>div{font:16px Helvetica;width:100px}</style><div id=a>one two three four five "
      u"six</div>");
  const size_t before = p.text("a").fragmentRefs().size();
  EXPECT_GT(before, 1u);
  FakeBlockFlow flow;
  DrivenLines wide(p.box("a"), LayoutUnit(1000), &flow);
  wide.run();
  EXPECT_EQ(p.text("a").fragmentRefs().size(), 1u);
}

// --- Hostile input ---------------------------------------------------------------------------------------------------

namespace {

std::u16string repeat(const std::u16string& s, size_t n) {
  std::u16string out;
  out.reserve(s.size() * n);
  for (size_t i = 0; i < n; ++i) out += s;
  return out;
}

void layOut(const std::u16string& markup) {
  Page p(markup);
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

}  // namespace

TEST(InlineLinesHostile, DeepNesting) {
  const size_t depth = 400;
  layOut(u"<!doctype html><div style='width:50px'>" + repeat(u"<span>", depth) + u"text that wraps over lines" +
         repeat(u"</span>", depth) + u"</div>");
  layOut(u"<!doctype html><div style='width:50px;direction:rtl'>" +
         repeat(u"<span style='padding:1px;unicode-bidi:isolate;direction:ltr'>", depth / 2) + u"abc אב def" +
         repeat(u"</span>", depth / 2) + u"</div>");
  layOut(u"<!doctype html><div>" + repeat(u"<span style='vertical-align:top'>", depth) + u"x" + repeat(u"</span>",
      depth) +
         u"</div>");
  layOut(u"<!doctype html><div>" + repeat(u"<span style='vertical-align:text-bottom;font-size:150%'>", 30) + u"x" +
         repeat(u"</span>", 30) + u"</div>");
}

TEST(InlineLinesHostile, ManyBoxesOnOneBidiLine) {
  // Past the limit a bidi line goes without inline box fragments, in linear time.
  layOut(u"<!doctype html><div style='white-space:nowrap'>" +
         repeat(u"<b style='padding:1px'>א</b><i style='margin:1px'>a</i>", 3000) + u"</div>");
}

TEST(InlineLinesHostile, ManyBoxesOnOneLine) {
  layOut(u"<!doctype html><div style='white-space:nowrap'>" + repeat(u"<b style='padding:1px'>a</b>", 20000) + u"</div"
      u">");
}

TEST(InlineLinesHostile, ExtremeValues) {
  for (const char16_t* css : {u"line-height:1e30px", u"line-height:0", u"font-size:0", u"font-size:1e6px",
                              u"letter-spacing:1e30px", u"word-spacing:-1e30px", u"text-indent:1e30px", u"text-indent:"
                                  u"-1e30px",
                              u"vertical-align:1e30px", u"vertical-align:-1e30%", u"text-align:justify;width:0",
                              u"text-align:justify;width:1e30px", u"padding:0 1e30px", u"margin:0 -1e30px",
                              u"white-space:nowrap;overflow:hidden;text-overflow:ellipsis;width:0",
                              u"white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-size:0",
                              u"position:relative;left:1e30px;top:-1e30px", u"box-decoration-break:clone;padding:1e30p"
                                  u"x"}) {
    const std::u16string style(css);
    layOut(u"<!doctype html><div style='" + style + u"'>some <span style='" + style +
           u"'>text <i style='display:inline-block;" + style + u"'>x</i></span> אב here<br>and more</div>");
    layOut(u"<!doctype html><div style='writing-mode:vertical-rl;" + style + u"'>some <span style='" + style +
           u"'>text</span> here</div>");
  }
}

TEST(InlineLinesHostile, InitialLetterValues) {
  for (const char16_t* value : {u"1", u"1000000", u"1e30", u"0.5", u"1 1000000", u"1000 1", u"3 raise", u"2147483647 "
      u"2147483647"}) {
    const std::u16string v(value);
    layOut(u"<!doctype html><style>p::first-letter{initial-letter:" + v
        + u"}</style><p>Lorem ipsum dolor sit amet</p>");
    layOut(u"<!doctype html><style>p::first-letter{initial-letter:" + v + u";padding:1e30px}</style><p dir=rtl>L</p>");
    layOut(u"<!doctype html><style>p::first-letter{initial-letter:" + v +
           u"}p{writing-mode:vertical-lr;font-size:0}</style><p>Lorem</p>");
  }
}

TEST(InlineLinesHostile, RtlOverrideOfFallbackTextInVerticalMode) {
  TEST_SKIP_UNTIL("layout-inline-breaking");
  // Glyphs of a vertical run come in logical order with the direction saying RTL: TextPositions::create writes past the
  // end of positions_ and flags_ (heap-buffer-overflow, found by RandomMarkup below under AddressSanitizer).
  layOut(u"<!doctype html><p style='font:16px Helvetica;writing-mode:vertical-rl'><s style='unicode-bidi:bidi-override;"
         u"direction:rtl'>\u672C\u8A9E</s></p>");
}

TEST(InlineLinesHostile, RandomMarkup) {
  // Every piece, in every order, at many widths: nothing may crash and every reference must resolve to its object.
  const std::vector<std::u16string> open = {
      u"<span>", u"<b style='padding:0 2px;border:1px solid'>", u"<i style='vertical-align:top'>",
      u"<u style='vertical-align:middle;font-size:30px'>", u"<a style='position:relative;left:3px'>",
      u"<s style='unicode-bidi:bidi-override;direction:rtl'>", u"<q style='unicode-bidi:isolate;direction:rtl'>",
      u"<em style='box-decoration-break:clone;padding:3px'>", u"<small style='line-height:0'>",
      u"<code style='white-space:pre'>", u"<kbd style='white-space:pre-wrap'>"};
  const std::vector<std::u16string> close = {u"</span>", u"</b>", u"</i>", u"</u>", u"</a>", u"</s>", u"</q>", u"</em>",
                                             u"</small>", u"</code>", u"</kbd>"};
  const std::vector<std::u16string> leaves = {
      u"word ", u"two words ", u"  ", u"אבג ", u"ابت ", u"日本語", u"<br>", u"<wbr>",
      u"a­b", u"\t", u"<img style='width:10px;height:10px'>", u"<x style='display:inline-block;width:10px'>y</x>",
      u"<f style='float:left;width:5px;height:5px'></f>", u"<o style='position:absolute'>z</o>", u"<d "
          u"style='display:block'>d</d>",
      u"\U0001F600", u"<x style='text-combine-upright:all'>12</x>", u"\n"};
  const std::vector<std::u16string> blocks = {
      u"", u"text-align:justify", u"text-align:center", u"direction:rtl", u"white-space:nowrap;overflow:hidden;text-ov"
          u"erflow:ellipsis",
      u"writing-mode:vertical-rl;height:100px", u"writing-mode:vertical-lr;height:100px", u"writing-mode:sideways-lr;h"
          u"eight:100px",
      u"text-indent:20px hanging", u"display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hid"
          u"den"};
  std::mt19937 random(12345);
  for (int round = 0; round < 200; ++round) {
    std::u16string body;
    std::vector<size_t> stack;
    const int pieces = 3 + static_cast<int>(random() % 40);
    for (int i = 0; i < pieces; ++i) {
      const uint32_t what = random() % 10;
      if (what < 3) {
        const size_t k = random() % open.size();
        body += open[k];
        stack.push_back(k);
      } else if (what < 5 && !stack.empty()) {
        body += close[stack.back()];
        stack.pop_back();
      } else {
        body += leaves[random() % leaves.size()];
      }
    }
    while (!stack.empty()) {
      body += close[stack.back()];
      stack.pop_back();
    }
    const std::u16string block = blocks[random() % blocks.size()];
    // TextPositions::create writes past its arrays for this (the test below): not a matter of lines.
    if (block.find(u"vertical") != std::u16string::npos) {
      for (size_t at; (at = body.find(u"bidi-override")) != std::u16string::npos;) body.replace(at, 13, u"embed");
    }
    const int width = static_cast<int>(random() % 300);
    std::u16string markup = u"<!doctype html><style>p::first-line{font-size:20px}</style><p id=p style='font:16px "
        u"Helvetica;width:";
    for (char c : std::to_string(width)) markup.push_back(static_cast<char16_t>(c));
    markup += u"px;" + block + u"'>" + body + u"</p>";
    Page p(markup);
    for (const LayoutObject* o = p.view->firstChild(); o; o = o->nextInPreOrder()) {
      std::span<const InlineFragmentRef> refs;
      if (o->isText()) refs = static_cast<const LayoutText*>(o)->fragmentRefs();
      else if (o->isInline()) refs = static_cast<const LayoutInline*>(o)->fragmentRefs();
      for (const InlineFragmentRef& ref : refs) {
        const PhysicalFragment* f = resolveInlineFragmentRef(ref, nullptr);
        EXPECT_TRUE(f != nullptr);
        if (f) EXPECT_EQ(f->layoutObject(), o);
      }
    }
  }
}

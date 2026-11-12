// Inline items, offset mapping and line breaking (docs/design/layout.md §10), against what Chrome 156 does: the probes
// in tests/probes/layout-inline-breaking were captured from it. Tests that do not name a font measure with the text
// itself.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>

#include "base/exception_state.h"
#include "base/json.h"
#include "base/utf.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/items/break_opportunities.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;
using Type = InlineItem::Type;
using UnitType = OffsetMapping::UnitType;
using Mode = LineBreaker::Mode;

namespace {

std::string readProbe(const std::string& name) {
  std::ifstream in(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-inline-breaking/" + name);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

std::u16string fromHex(const std::string& hex) {
  std::u16string out;
  appendUtf16(out, static_cast<uint32_t>(std::stoul(hex, nullptr, 16)));
  return out;
}

std::string utf8(StringView text) { return String(text).toUtf8(); }

ConstraintSpace spaceFor(float width) {
  const WritingDirectionMode wd(WritingMode::HorizontalTb, TextDirection::Ltr);
  ConstraintSpaceBuilder b(wd.mode, wd, true);
  b.setAvailableSize({LayoutUnit(width), kIndefiniteSize});
  b.setPercentageResolutionSize({LayoutUnit(width), kIndefiniteSize});
  return b.toConstraintSpace();
}

LineLayoutOpportunity opportunityFor(float width) {
  const LayoutUnit w(width);
  return {LayoutUnit(), w, LayoutUnit(), w};
}

std::vector<LineInfo> breakLines(InlineNode node, float width, Mode mode = Mode::Content, LineFloatHandler* handler =
                                 nullptr) {
  const ConstraintSpace space = spaceFor(width);
  ExclusionSpace exclusions;
  LineBreaker breaker(node, mode, space, opportunityFor(width), nullptr, &exclusions);
  breaker.setFloatHandler(handler);
  std::vector<LineInfo> lines;
  while (!breaker.isFinished() && lines.size() < 100000) {
    lines.emplace_back();
    breaker.nextLine(&lines.back());
  }
  return lines;
}

// A new breaker per line, from the break token of the line before: how a block flow with floats works.
std::vector<LineInfo> breakLinesOneByOne(InlineNode node, float width) {
  const ConstraintSpace space = spaceFor(width);
  ExclusionSpace exclusions;
  std::vector<LineInfo> lines;
  RefPtr<const InlineBreakToken> token;
  while (lines.size() < 100000) {
    LineBreaker breaker(node, Mode::Content, space, opportunityFor(width), token.get(), &exclusions);
    if (breaker.isFinished()) break;
    lines.emplace_back();
    breaker.nextLine(&lines.back());
    token = lines.back().breakToken;
    if (!token) break;
  }
  return lines;
}

// The lines as "aa bb|cc": text results as they are, a tab as <t>, a forced break as <n>, atomic inlines as <a>.
std::string describe(const std::vector<LineInfo>& lines, const InlineItemsData& d) {
  std::string out;
  const StringView text = d.textContent.view();
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i) out += '|';
    for (const InlineItemResult& r : lines[i].results) {
      switch (r.item->type) {
        case Type::Text: out += utf8(text.substr(r.startOffset, r.endOffset - r.startOffset)); break;
        case Type::Control: out += r.item->isForcedBreak
            ? "<n>" : text[r.item->startOffset] == '\t' ? "<t>" : "<c>"; break;
        case Type::AtomicInline: out += "<a>"; break;
        case Type::BlockInInline: out += "<block>"; break;
        default: break;
      }
    }
  }
  return out;
}

struct Fixture {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Fixture(StringView markup, bool layout = true) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(String(markup), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(800), LayoutUnit(600)});
    view->treeBuilder().rebuildAll(*doc);
    if (layout) view->layout();
  }
  ~Fixture() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  LayoutBox& box(const char* id) { return static_cast<LayoutBox&>(*doc->getElementById(AtomicString(id))->layoutObject()); }
  InlineNode node(const char* id) { return InlineNode(&box(id)); }
  RefPtr<const InlineItemsData> data(const char* id) { return node(id).itemsData(); }
  std::string lines(const char* id, float width, Mode mode = Mode::Content) {
    return describe(breakLines(node(id), width, mode), *data(id));
  }
};

// One block: <!doctype html> and the UA's body margin do not matter here.
std::u16string page(const std::u16string& body) {
  return u"<!doctype html><html lang=en><meta charset=utf-8><style>body{margin:0;font:16px sans-serif}</style><body>" +
      body;
}
std::u16string block(const std::u16string& style, const std::u16string& content) {
  return page(u"<div id=t style=\"" + style + u"\">" + content + u"</div>");
}

// The item that starts at text offset `start`, of the type.
const InlineItem* findItem(const InlineItemsData& d, Type type, size_t nth = 0) {
  for (const InlineItem& item : d.items)
    if (item.type == type && !nth--) return &item;
  return nullptr;
}
std::vector<Type> itemTypes(const InlineItemsData& d) {
  std::vector<Type> out;
  for (const InlineItem& item : d.items) out.push_back(item.type);
  return out;
}
float positionIn(const InlineItemsData& d, uint32_t offset) {
  const InlineItem* item = findItem(d, Type::Text);
  return item && item->positions ? item->positions->position(offset) : 0;
}
dom::Node* firstTextOf(Fixture& f, const char* id) {
  for (dom::Node* n = f.doc->getElementById(AtomicString(id))->firstChild(); n; n = n->nextSibling())
    if (n->isTextNode()) return n;
  return nullptr;
}

}  // namespace

// --- Soft wrap opportunities -----------------------------------------------------------------------------------------

// The opportunity between two characters of many line break classes, per mode and language, as Chrome has it. What is
// left is `loose`, whose classes ICU's rule file decides pair by pair, and a few break-all rows; the floors keep it
// there.
TEST(BreakOpportunities, PairsAsChrome) {
  std::string error;
  auto probe = JsonValue::parse(readProbe("pairs.chrome.json"), &error);
  ASSERT_OR_RETURN(probe.has_value());
  std::vector<std::u16string> samples;
  for (const JsonValue& s : (*probe)["samples"].asArray()) samples.push_back(fromHex(s.asString("")));
  ASSERT_OR_RETURN((samples.size()) > (50u));
  struct ModeRow {
    const char* name;
    const char* lang;
    LineBreakType type;
    style::ELineBreak strictness;
    size_t floor;
  };
  const ModeRow modes[] = {
      {"normal", nullptr, LineBreakType::Normal, style::ELineBreak::Auto, 1},
      {"normal", "ja", LineBreakType::Normal, style::ELineBreak::Auto, 1},
      {"loose", "ja", LineBreakType::Normal, style::ELineBreak::Loose, 182},
      {"strict", "ja", LineBreakType::Normal, style::ELineBreak::Strict, 1},
      {"lnormal", "ja", LineBreakType::Normal, style::ELineBreak::Normal, 32},
      {"loosezh", "zh", LineBreakType::Normal, style::ELineBreak::Loose, 182},
      {"breakAll", nullptr, LineBreakType::BreakAll, style::ELineBreak::Auto, 65},
      {"keepAll", nullptr, LineBreakType::KeepAll, style::ELineBreak::Auto, 1},
      {"anywhere", nullptr, LineBreakType::BreakCharacter, style::ELineBreak::Anywhere, 6},
  };
  for (const ModeRow& mode : modes) {
    const auto& rows = (*probe)[mode.name].asArray();
    size_t different = 0;
    for (size_t a = 0; a < samples.size(); ++a) {
      // These have no box of their own to read the line from: the probe says nothing about what follows them.
      if (samples[a][0] == 0xAD || samples[a][0] == 0x200B || samples[a][0] == 0x2060) continue;
      const std::string row = rows[a].asString("");
      for (size_t b = 0; b < samples.size(); ++b) {
        const std::u16string text = u"x" + samples[a] + samples[b] + u"x";
        const BreakOpportunities breaks(text, mode.type, mode.strictness, false, mode.lang);
        // The probe reads lines of a block of width 0: each starts where the opportunity after the one before it was.
        const uint32_t target = static_cast<uint32_t>(1 + samples[a].size());
        uint32_t lineStart = 0;
        while (lineStart < target) lineStart = breaks.next(lineStart + 1);
        different += (lineStart == target) != (row[b] == '1');
      }
    }
    EXPECT_LE(different, mode.floor) << mode.name << " " << (mode.lang ? mode.lang : "");
  }
}

TEST(BreakOpportunities, AsciiPairsAsChrome) {
  std::string error;
  auto probe = JsonValue::parse(readProbe("ascii-pairs.chrome.json"), &error);
  ASSERT_OR_RETURN(probe.has_value());
  const std::pair<const char*, LineBreakType> modes[] = {{"normal", LineBreakType::Normal},
                                                         {"breakAll", LineBreakType::BreakAll},
                                                         {"keepAll", LineBreakType::KeepAll}};
  for (const auto& [name, type] : modes) {
    const auto& rows = (*probe)[name].asArray();
    ASSERT_OR_RETURN((rows.size()) == (94u));
    size_t different = 0;
    for (char16_t a = 0x21; a < 0x7F; ++a) {
      const std::string row = rows[a - 0x21].asString("");
      for (char16_t b = 0x21; b < 0x7F; ++b) {
        const char16_t text[] = {u'x', a, b, u'x'};
        const BreakOpportunities breaks(StringView(text, 4), type, style::ELineBreak::Auto, false, nullptr);
        different += breaks.isBreakable(2) != (row[b - 0x21] == '1');
      }
    }
    EXPECT_EQ(different, 0u) << name;
  }
}

// What pairs.chrome.json hides behind its `x`: the start of a word, where UAX #14 LB20a looks one more character back.
TEST(BreakOpportunities, WordInitialAsChrome) {
  std::string error;
  auto probe = JsonValue::parse(readProbe("word-initial.chrome.json"), &error);
  ASSERT_OR_RETURN(probe.has_value());
  std::vector<std::u16string> samples;
  for (const JsonValue& s : (*probe)["samples"].asArray()) samples.push_back(fromHex(s.asString("")));
  struct Context {
    const char* name;
    std::u16string before;
    size_t floor;
  };
  // The floors: U+FFFC then U+3000 and U+3000 then U+05BE, whose first character is a line end rather than a table
  // entry (it hangs, or a bidi level change splits the item). The Hebrew rows add LB21a for U+2012 and U+2013 before
  // U+2011, which only a Hebrew letter before a dash before a no-break hyphen can show.
  const Context contexts[] = {{"start", u"", 2},        {"space", u"x ", 2},          {"nbsp", u"x\u00a0", 1},
                              {"newline", u"x\n", 2},   {"zwsp", u"x\u200b", 2},      {"ideograph", u"日", 1},
                              {"hebrew", u"א", 3}};
  for (const Context& context : contexts) {
    const auto& rows = (*probe)[context.name].asArray();
    ASSERT_OR_RETURN((rows.size()) == (samples.size()));
    size_t different = 0;
    for (size_t a = 0; a < samples.size(); ++a) {
      // These have no box of their own to read the line from: a space that collapsed included.
      if (samples[a][0] == 0xAD || samples[a][0] == 0x200B || samples[a][0] == 0x2060 || samples[a][0] == ' ') continue;
      // After U+200B, U+3000 hangs at the end of the line before: that is the line breaker's (U3000 tests).
      if (samples[a][0] == 0x3000 && context.before == u"x\u200b") continue;
      const std::string row = rows[a].asString("");
      for (size_t b = 0; b < samples.size(); ++b) {
        const std::u16string text = context.before + samples[a] + samples[b] + u"x";
        const BreakOpportunities breaks(text, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
        different += breaks.isBreakable(static_cast<uint32_t>(context.before.size() + samples[a].size())) !=
                     (row[b] == '1');
      }
    }
    EXPECT_LE(different, context.floor) << context.name;
  }
}

TEST(BreakOpportunities, SpaceRuns) {
  const std::u16string text = u"aa  bb cc";
  const BreakOpportunities run(text, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
  EXPECT_FALSE(run.isBreakable(2));
  EXPECT_FALSE(run.isBreakable(3));
  EXPECT_TRUE(run.isBreakable(4));
  EXPECT_TRUE(run.isBreakable(7));
  EXPECT_TRUE(run.isBreakable(9));  // the end of the text
  EXPECT_EQ(run.next(1), 4u);
  EXPECT_EQ(run.next(5), 7u);
  EXPECT_EQ(run.previous(6, 0), 4u);
  EXPECT_EQ(run.previous(3, 1), 1u);  // not before the minimum
  const BreakOpportunities every(text, LineBreakType::Normal, style::ELineBreak::Auto, true, nullptr);
  EXPECT_TRUE(every.isBreakable(3));
  EXPECT_TRUE(every.isBreakable(4));
  EXPECT_FALSE(every.isBreakable(2));
}

TEST(BreakOpportunities, Modes) {
  // A soft hyphen breaks after it also at the start of a word (Chrome's ICU has U+00AD as BA, without LB20a).
  const std::u16string shy = u"cc ­dd­­ee";
  const BreakOpportunities soft(shy, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
  EXPECT_TRUE(soft.isBreakable(3));
  EXPECT_TRUE(soft.isBreakable(4));
  EXPECT_FALSE(soft.isBreakable(7));
  EXPECT_TRUE(soft.isBreakable(8));
  const std::u16string cjk = u"日本語 abc";
  const BreakOpportunities normal(cjk, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
  EXPECT_TRUE(normal.isBreakable(1));
  EXPECT_TRUE(normal.isBreakable(4));
  const BreakOpportunities keep(cjk, LineBreakType::KeepAll, style::ELineBreak::Auto, false, nullptr);
  EXPECT_FALSE(keep.isBreakable(1));
  EXPECT_TRUE(keep.isBreakable(4));
  EXPECT_FALSE(keep.isBreakable(5));
  const BreakOpportunities all(cjk, LineBreakType::BreakAll, style::ELineBreak::Auto, false, nullptr);
  EXPECT_TRUE(all.isBreakable(5));
  // After a combining mark with break-all: an opportunity for a scan from before the mark only (as measured: at a width
  // that fits the mark but not what follows, `x\u0301aa` keeps `a` on the line and overflows).
  const std::u16string mark = u"x\u0301aa";
  const BreakOpportunities markAll(mark, LineBreakType::BreakAll, style::ELineBreak::Auto, false, nullptr);
  EXPECT_EQ(markAll.next(1), 2u);
  EXPECT_EQ(markAll.next(2), 3u);
  EXPECT_EQ(markAll.previous(2, 0), 0u);
  EXPECT_FALSE(markAll.isBreakable(2));
  EXPECT_TRUE(markAll.isBreakable(3));
  // `line-break: anywhere`: between grapheme clusters only.
  const std::u16string marks = u"éx\U0001F600y";
  const BreakOpportunities any(marks, LineBreakType::BreakCharacter, style::ELineBreak::Anywhere, false, nullptr);
  EXPECT_FALSE(any.isBreakable(1));
  EXPECT_TRUE(any.isBreakable(2));
  EXPECT_TRUE(any.isBreakable(3));
  EXPECT_FALSE(any.isBreakable(4));
  EXPECT_TRUE(any.isBreakable(5));
  // CJ takes the class of ideographs unless line-break: strict (U+3041 small a).
  const std::u16string kana = u"あぁ";
  EXPECT_TRUE(BreakOpportunities(kana, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr).isBreakable(1));
  EXPECT_FALSE(BreakOpportunities(kana, LineBreakType::Normal, style::ELineBreak::Strict, false, "ja").isBreakable(1));
  // Empty text.
  const BreakOpportunities empty(StringView(), LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
  EXPECT_FALSE(empty.isBreakable(0));
  EXPECT_FALSE(empty.isBreakable(5));
  EXPECT_EQ(empty.next(0), 0u);
}

// --- Items and white space -------------------------------------------------------------------------------------------

TEST(InlineItems, CollapsesWhiteSpace) {
  Fixture f(block(u"", u"  a   b \n c  "));
  const auto d = f.data("t");
  EXPECT_EQ(utf8(d->textContent.view()), "a b c");
  ASSERT_OR_RETURN((d->items.size()) == (1u));
  EXPECT_EQ(d->items[0].endOffset, 5u);
  EXPECT_EQ(d->items[0].endCollapseType, InlineItem::Collapsed);
  EXPECT_FALSE(d->isEmptyInline);
  const dom::Node& text = *firstTextOf(f, "t");
  const OffsetMapping& m = *d->offsetMapping;
  EXPECT_EQ(m.textContentOffset(text, 0), 0u);  // leading spaces collapse to the start
  EXPECT_EQ(m.textContentOffset(text, 2), 0u);
  EXPECT_EQ(m.textContentOffset(text, 3), 1u);
  EXPECT_EQ(m.textContentOffset(text, 4), 2u);  // the first space of the run stays
  EXPECT_EQ(m.textContentOffset(text, 6), 2u);  // collapsed: the character after it
  EXPECT_EQ(m.textContentOffset(text, 13), 5u);
  EXPECT_EQ(m.domPosition(0, false).node, &text);
  EXPECT_EQ(m.domPosition(1, false).offset, 3u);
  const auto range = m.textContentRange(*text.layoutObject());
  EXPECT_EQ(range.first, 0u);
  EXPECT_EQ(range.second, 5u);
  // A fragment over the whole text: one piece per unit that is not collapsed, in DOM offsets.
  const auto pieces = m.textBoxPieces(*text.layoutObject(), 0, 5);
  ASSERT_OR_RETURN((pieces.size()) >= (2u));
  EXPECT_EQ(pieces.front().domStart, 2u);
  EXPECT_EQ(pieces.back().domEnd, 11u);
  // Outside the text: nothing crashes, offsets stay in range.
  EXPECT_FALSE(m.textContentOffset(*f.doc->documentElement(), 0).has_value());
  EXPECT_LE(m.domPosition(1000, true).offset, 13u);
  EXPECT_LE(m.domOffsetFor(*text.layoutObject(), 1000, true), 13u);
}

TEST(InlineItems, SegmentBreaks) {
  const auto contentOf = [](const std::u16string& content, const std::u16string& style = u"") {
    Fixture f(block(style, content));
    return utf8(f.data("t")->textContent.view());
  };
  EXPECT_EQ(contentOf(u"a\nb"), "a b");
  // CSS Text 3 §4.1.3 asks to remove it between CJK, Chrome keeps the space: as measured, in every language.
  EXPECT_EQ(contentOf(u"日\n本"), "日 本");
  // Only a zero width space on either side removes it.
  EXPECT_EQ(contentOf(u"a​\nb"), "a​b");
  EXPECT_EQ(contentOf(u"a\n​b"), "a​b");
  EXPECT_EQ(contentOf(u"a \n b"), "a b");
  // U+000D collapses like a space, U+000C does not (it is shaped).
  EXPECT_EQ(contentOf(u"a&#13;b"), "a b");
  EXPECT_EQ(contentOf(u"a&#12;b"), "a\fb");
  EXPECT_EQ(contentOf(u"a\tb"), "a b");
  EXPECT_EQ(contentOf(u"a  \n  b", u"white-space:pre-line"), "a\nb");
  EXPECT_EQ(contentOf(u"a  b", u"white-space:nowrap"), "a b");
}

TEST(InlineItems, PreservedWhiteSpace) {
  Fixture f(block(u"white-space:pre", u"a\n b\tc&#13;&#12;d"));
  const auto d = f.data("t");
  EXPECT_EQ(utf8(d->textContent.view()), "a\n b\tc\r\fd");
  const std::vector<Type> expected = {Type::Text, Type::Control, Type::Text, Type::Control, Type::Text,
                                      Type::Control, Type::Control, Type::Text};
  EXPECT_TRUE(itemTypes(*d) == expected);
  EXPECT_TRUE(d->items[1].isForcedBreak);
  EXPECT_FALSE(d->items[3].isForcedBreak);
  EXPECT_TRUE(d->items[5].isEmptyItem);
  EXPECT_TRUE(d->hasForcedBreak);
  // Control characters are not shaped in text results and are not in any glyph run of the text items.
  EXPECT_EQ(d->items[2].startOffset, 2u);
  EXPECT_EQ(d->items[2].endOffset, 4u);
}

TEST(InlineItems, BreaksAndOpportunities) {
  {
    Fixture f(block(u"", u"a<br>b"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "a\nb");
    const std::vector<Type> expected = {Type::Text, Type::Control, Type::Text};
    EXPECT_TRUE(itemTypes(*d) == expected);
    EXPECT_TRUE(d->items[1].isForcedBreak);
  }
  {
    // Spaces next to a forced break are gone: phase I for the one after it, the line end for the one before it.
    Fixture f(block(u"", u"a <br> b"));
    EXPECT_EQ(f.lines("t", 1000), "a<n>|b");
  }
  {
    Fixture f(block(u"", u"a<wbr>b"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "a​b");
    ASSERT_OR_RETURN((d->items.size()) == (3u));
    EXPECT_EQ(d->items[1].type, Type::Control);
    EXPECT_TRUE(d->items[1].isGeneratedBreak);
  }
  {
    // U+200B in the text is plain text.
    Fixture f(block(u"", u"a​b"));
    EXPECT_EQ(f.data("t")->items.size(), 1u);
  }
}

TEST(InlineItems, CollapsesAcrossBoxes) {
  Fixture f(block(u"", u"a <b id=b> b</b>"));
  const auto d = f.data("t");
  EXPECT_EQ(utf8(d->textContent.view()), "a b");
  const std::vector<Type> expected = {Type::Text, Type::OpenTag, Type::Text, Type::CloseTag};
  EXPECT_TRUE(itemTypes(*d) == expected);
  EXPECT_EQ(d->items[0].endCollapseType, InlineItem::Collapsible);
  EXPECT_EQ(d->items[1].endCollapseType, InlineItem::OpaqueToCollapsing);
  dom::Node& second = *f.doc->getElementById(AtomicString("b"))->firstChild();
  EXPECT_EQ(d->offsetMapping->textContentOffset(second, 0), 2u);
  EXPECT_EQ(d->offsetMapping->textContentOffset(second, 1), 2u);
  EXPECT_EQ(d->offsetMapping->units().front().type, UnitType::Identity);
}

TEST(InlineItems, OpaqueItems) {
  Fixture f(block(u"",
                  u"a <span style=\"position:absolute\"></span> b <span style=\"float:left\"></span> c <img width=5 height=5> d"));
  const auto d = f.data("t");
  // Out-of-flow and float items: U+FFFC that collapsing looks through; an image stops it.
  EXPECT_EQ(utf8(d->textContent.view()), "a ￼b ￼c ￼ d");
  EXPECT_TRUE(d->hasFloats);
  const InlineItem* oof = findItem(*d, Type::OutOfFlowPositioned);
  ASSERT_OR_RETURN(oof != nullptr);
  EXPECT_EQ(oof->endCollapseType, InlineItem::OpaqueToCollapsing);
  EXPECT_TRUE(oof->isEmptyItem);
  const InlineItem* atomic = findItem(*d, Type::AtomicInline);
  ASSERT_OR_RETURN(atomic != nullptr);
  EXPECT_FALSE(atomic->isEmptyItem);
  EXPECT_EQ(atomic->endCollapseType, InlineItem::NotCollapsible);
}

TEST(InlineItems, EmptyInlines) {
  const auto empty = [](const std::u16string& content) {
    Fixture f(block(u"", content));
    return f.data("t")->isEmptyInline;
  };
  EXPECT_TRUE(empty(u"   \n  "));
  EXPECT_TRUE(empty(u"<span></span>"));
  EXPECT_TRUE(empty(u"<span> </span> <b></b>"));
  EXPECT_TRUE(empty(u"<span style=\"position:absolute\">x</span>"));
  EXPECT_FALSE(empty(u"<span style=\"padding-left:1px\"></span>"));
  EXPECT_FALSE(empty(u"x"));
  EXPECT_FALSE(empty(u"<br>"));
  EXPECT_FALSE(empty(u"<img width=1 height=1>"));
}

TEST(InlineItems, TextTransformOffsetMapping) {
  {
    Fixture f(block(u"text-transform:uppercase", u"ßaﬁ"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "SSAFI");
    const dom::Node& text = *firstTextOf(f, "t");
    const OffsetMapping& m = *d->offsetMapping;
    EXPECT_EQ(m.textContentOffset(text, 0), 0u);
    EXPECT_EQ(m.textContentOffset(text, 1), 2u);
    EXPECT_EQ(m.textContentOffset(text, 2), 3u);
    EXPECT_EQ(m.textContentOffset(text, 3), 5u);
    ASSERT_OR_RETURN((m.units().size()) == (3u));
    EXPECT_EQ(m.units()[0].type, UnitType::Variable);
    EXPECT_EQ(m.units()[0].contentEnd, 2u);
    EXPECT_EQ(m.units()[1].type, UnitType::Identity);
    EXPECT_EQ(m.units()[2].type, UnitType::Variable);
    // Inside a variable unit: the unit as a whole.
    EXPECT_EQ(m.domOffsetFor(*text.layoutObject(), 1, false), 0u);
    EXPECT_EQ(m.domOffsetFor(*text.layoutObject(), 1, true), 1u);
    const auto pieces = m.textBoxPieces(*text.layoutObject(), 0, 5);
    ASSERT_OR_RETURN((pieces.size()) == (3u));  // as Chrome's text boxes: a box per variable unit
    EXPECT_EQ(pieces[0].contentEnd, 2u);
    EXPECT_EQ(pieces[0].domEnd, 1u);
    EXPECT_EQ(pieces[1].domEnd, 2u);
  }
  {
    Fixture f(block(u"text-transform:lowercase", u"İA"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "i̇a");
    EXPECT_EQ(d->offsetMapping->units()[0].type, UnitType::Variable);
  }
  {
    // capitalize: simple title case on word starts, also with the character before it in another box, never longer.
    Fixture f(block(u"text-transform:capitalize", u"hello wORLD-foo bar's ﬁne a<b>b</b> <b>c</b>"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "Hello WORLD-Foo Bar's ﬁne Ab C");
    EXPECT_EQ(d->offsetMapping->units().size(), 4u);
  }
  {
    Fixture f(block(u"text-transform:full-size-kana", u"a"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "a");
  }
}

TEST(InlineItems, TextTransformByLanguage) {
  const auto transformed = [](const char16_t* lang, const char16_t* transform, const std::u16string& text) {
    Fixture f(page(std::u16string(u"<div id=t lang=") + lang + u" style=\"text-transform:" + transform + u"\">" +
                   text + u"</div>"));
    return std::u16string(f.data("t")->textContent.view());
  };
  EXPECT_TRUE(transformed(u"tr", u"uppercase", u"i\u0131") == u"\u0130I");
  EXPECT_TRUE(transformed(u"az", u"lowercase", u"I\u0130") == u"\u0131i");
  EXPECT_TRUE(transformed(u"en", u"lowercase", u"I") == u"i");
  EXPECT_TRUE(transformed(u"lt", u"lowercase", u"\u00CC") == u"i\u0307\u0300");
}

// With a length-changing transform the layout JSON's reference finds DOM offsets from Range rectangles, so characters
// of no width count with the box they touch; the units themselves stay what Range sees (Chrome: the first of a
// collapsed run has the width of the space, the others none).
TEST(InlineItems, TextBoxPiecesOfVariableText) {
  const auto pieces = [](Fixture& f, const InlineItemsData& d, uint32_t start, uint32_t end) {
    const dom::Node& text = *firstTextOf(f, "t");
    std::string out;
    for (const auto& p : d.offsetMapping->textBoxPieces(*text.layoutObject(), start, end))
      out += std::to_string(p.domStart) + "-" + std::to_string(p.domEnd) + " ";
    return out;
  };
  {
    Fixture f(block(u"text-transform:uppercase", u"ß\n  ß  \n  ß"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "SS SS SS");
    EXPECT_EQ(pieces(f, *d, 0, 8), "0-1 1-4 4-5 5-10 10-11 ");
    // One line each: what is dropped at the end of a line counts with it, what collapsed after that with the next.
    EXPECT_EQ(pieces(f, *d, 0, 2), "0-2 ");
    EXPECT_EQ(pieces(f, *d, 3, 5), "2-6 ");
    EXPECT_EQ(pieces(f, *d, 6, 8), "6-11 ");
    const dom::Node& text = *firstTextOf(f, "t");
    const auto& units = d->offsetMapping->units();
    EXPECT_EQ(units[0].type, UnitType::Variable);
    EXPECT_EQ(units[1].type, UnitType::Identity);  // the \n, as Range sees it
    EXPECT_EQ(units[2].type, UnitType::Collapsed);
    EXPECT_EQ(d->offsetMapping->textContentOffset(text, 1), 2u);
    EXPECT_EQ(d->offsetMapping->textContentOffset(text, 2), 3u);
  }
  {
    Fixture f(block(u"text-transform:uppercase", u"straße x"));
    const auto d = f.data("t");
    EXPECT_EQ(pieces(f, *d, 0, 7), "0-4 4-5 5-7 ");
    EXPECT_EQ(pieces(f, *d, 8, 9), "7-8 ");
  }
  {
    // Preserved spaces are a fragment of their own at a line end.
    Fixture f(block(u"text-transform:uppercase;white-space:pre-wrap", u"straße x"));
    EXPECT_EQ(pieces(f, *f.data("t"), 0, 7), "0-4 4-5 5-6 ");
  }
  {
    // Without a length change: the units, as DOMSnapshot reports them.
    Fixture f(block(u"", u"ab  cd ef"));
    EXPECT_EQ(pieces(f, *f.data("t"), 0, 2), "0-2 ");
    EXPECT_EQ(pieces(f, *f.data("t"), 0, 5), "0-3 4-6 ");
  }
}

TEST(InlineItems, TextSecurity) {
  {
    Fixture f(block(u"-webkit-text-security:disc", u"a b"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "•••");  // spaces too: before white-space processing
  }
  {
    Fixture f(block(u"-webkit-text-security:circle;white-space:pre", u"a\nb"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "◦◦◦");
  }
  {
    Fixture f(block(u"-webkit-text-security:square", u"éx"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "■■");  // per grapheme cluster
    const dom::Node& text = *firstTextOf(f, "t");
    EXPECT_EQ(d->offsetMapping->units()[0].type, UnitType::Variable);
    EXPECT_EQ(d->offsetMapping->textContentOffset(text, 2), 1u);
  }
  {
    // A transform that lengthens: a mask per transformed cluster (Chrome's widths), and one unit for them: a DOM
    // character never ends up with no text, nor text with no DOM character.
    Fixture f(block(u"-webkit-text-security:disc;text-transform:uppercase", u"aßb"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "••••");
    const dom::Node& text = *firstTextOf(f, "t");
    const auto pieces = d->offsetMapping->textBoxPieces(*text.layoutObject(), 0, 4);
    ASSERT_OR_RETURN((pieces.size()) == (3u));
    for (const auto& p : pieces) EXPECT_GT(p.domEnd, p.domStart);
    EXPECT_EQ(pieces[1].domStart, 1u);
    EXPECT_EQ(pieces[1].domEnd, 2u);
    EXPECT_EQ(pieces[1].contentEnd - pieces[1].contentStart, 2u);
  }
}

TEST(InlineItems, FirstLetterAndGeneratedText) {
  {
    Fixture f(page(u"<style>#t::first-letter{color:red}</style><div id=t>abc</div>"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "abc");
    const dom::Node& text = *firstTextOf(f, "t");
    const OffsetMapping& m = *d->offsetMapping;
    EXPECT_EQ(m.textContentOffset(text, 0), 0u);
    EXPECT_EQ(m.textContentOffset(text, 1), 1u);
    EXPECT_EQ(m.textContentOffset(text, 3), 3u);
    EXPECT_EQ(m.domPosition(2, false).offset, 2u);
    EXPECT_EQ(m.domPosition(2, false).node, &text);
    const auto range = m.textContentRange(*text.layoutObject());
    EXPECT_EQ(range.first, 1u);
    EXPECT_EQ(range.second, 3u);
  }
  {
    Fixture f(page(u"<style>#t::before{content:'xy'}</style><div id=t>a</div>"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "xya");
    const OffsetMapping& m = *d->offsetMapping;
    EXPECT_EQ(m.units().front().node, nullptr);
    EXPECT_EQ(m.textContentOffset(*firstTextOf(f, "t"), 0), 2u);
  }
}

TEST(InlineItems, BidiLevels) {
  {
    Fixture f(block(u"", u"abc אבג def"));
    const auto d = f.data("t");
    ASSERT_OR_RETURN((d->items.size()) == (3u));
    EXPECT_EQ(d->items[0].bidiLevel, 0);
    EXPECT_EQ(d->items[1].bidiLevel, 1);
    EXPECT_EQ(d->items[2].bidiLevel, 0);
    EXPECT_EQ(d->items[0].endOffset, 4u);  // the neutral space takes the embedding direction
    EXPECT_EQ(d->items[1].direction(), TextDirection::Rtl);
    EXPECT_TRUE(d->isBidiEnabled);
    EXPECT_EQ(d->baseDirection, TextDirection::Ltr);
  }
  {
    Fixture f(block(u"direction:rtl", u"abc"));
    const auto d = f.data("t");
    EXPECT_EQ(d->items[0].bidiLevel, 2);
    EXPECT_TRUE(d->isBidiEnabled);
    EXPECT_EQ(d->baseDirection, TextDirection::Rtl);
  }
  {
    Fixture f(block(u"", u"abc def"));
    EXPECT_FALSE(f.data("t")->isBidiEnabled);
  }
  {
    // Script and font changes split no item, only bidi levels do (as Chrome's text boxes show).
    Fixture f(block(u"", u"abc 日本語 \U0001F600 def"));
    EXPECT_EQ(f.data("t")->items.size(), 1u);
  }
}

TEST(InlineItems, UnicodeBidiControls) {
  const auto contentOf = [](const std::u16string& span) {
    Fixture f(block(u"", u"a<span style=\"" + span + u"\">b</span>c"));
    return std::u16string(f.data("t")->textContent.view());
  };
  EXPECT_TRUE(contentOf(u"unicode-bidi:normal;direction:rtl") == u"abc");
  EXPECT_TRUE(contentOf(u"unicode-bidi:embed") == u"a‪b‬c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:embed;direction:rtl") == u"a‫b‬c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:bidi-override") == u"a‭b‬c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:bidi-override;direction:rtl") == u"a‮b‬c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:isolate") == u"a⁦b⁩c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:isolate;direction:rtl") == u"a⁧b⁩c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:plaintext") == u"a⁨b⁩c");
  EXPECT_TRUE(contentOf(u"unicode-bidi:isolate-override;direction:rtl") == u"a⁨‮b‬⁩c");
  {
    Fixture f(block(u"", u"a<bdi>א</bdi>b<bdo dir=rtl>cd</bdo>"));
    const auto d = f.data("t");
    const InlineItem* control = findItem(*d, Type::BidiControl);
    ASSERT_OR_RETURN(control != nullptr);
    EXPECT_EQ(control->endCollapseType, InlineItem::OpaqueToCollapsing);
    // Levels: the isolate does not change the text around it, override makes `cd` odd (FSI then RLO around it).
    EXPECT_EQ(d->items[0].bidiLevel, 0);
    bool overridden = false;
    for (const InlineItem& item : d->items)
      overridden = overridden ||
          (item.type == Type::Text && d->textContent.view().substr(item.startOffset, 2) == u"cd" &&
           (item.bidiLevel & 1));
    EXPECT_TRUE(overridden);
  }
  {
    // On the block: the override covers everything without controls around each box.
    Fixture f(block(u"unicode-bidi:bidi-override;direction:rtl", u"ab"));
    const auto d = f.data("t");
    bool odd = false;
    for (const InlineItem& item : d->items) odd = odd || (item.type == Type::Text && (item.bidiLevel & 1));
    EXPECT_TRUE(odd);
  }
  {
    // plaintext on the block: every paragraph finds its direction (P2, P3), on the lines as well.
    Fixture f(block(u"unicode-bidi:plaintext;white-space:pre", u"אa\nbא"));
    const auto d = f.data("t");
    EXPECT_TRUE(d->hasUnicodeBidiPlainText);
    EXPECT_EQ(d->baseDirection, TextDirection::Rtl);
    const auto lines = breakLines(f.node("t"), 1000);
    ASSERT_OR_RETURN((lines.size()) == (2u));
    EXPECT_EQ(lines[0].baseDirection, TextDirection::Rtl);
    EXPECT_EQ(lines[1].baseDirection, TextDirection::Ltr);
  }
}

TEST(InlineItems, BlockInInline) {
  Fixture f(block(u"", u"aa<span><div>x</div></span>bb"));
  const auto d = f.data("t");
  EXPECT_TRUE(d->hasBlockInInline);
  ASSERT_OR_RETURN(findItem(*d, Type::BlockInInline) != nullptr);
  const auto lines = breakLines(f.node("t"), 1000);
  ASSERT_OR_RETURN((lines.size()) == (3u));
  EXPECT_EQ(describe(lines, *d), "aa|<block>|bb");
  EXPECT_FALSE(lines[0].isBlockInInline);
  EXPECT_TRUE(lines[1].isBlockInInline);
  EXPECT_FALSE(lines[2].isBlockInInline);
  // It only pretends to end with a collapsible space: the end of the block does not take its character.
  Fixture alone(block(u"", u"<span><div>x</div></span> "));
  const auto aloneData = alone.data("t");
  EXPECT_EQ(utf8(aloneData->textContent.view()), "\xEF\xBF\xBC");
  EXPECT_FALSE(aloneData->isEmptyInline);
  EXPECT_EQ(findItem(*aloneData, Type::BlockInInline)->length(), 1u);
}

// A segment break removed next to U+200B is no space: what came before it stays, at the end of the block, before <br>
// and before a block in an inline. Chrome: height 18 and a text box (0,1) for the first, (1,2) for the second.
TEST(InlineItems, RemovedSegmentBreakIsNoTrailingSpace) {
  const auto pieces = [](Fixture& f) {
    const auto d = f.data("t");
    const dom::Node& text = *firstTextOf(f, "t");
    std::string out;
    for (const auto& p : d->offsetMapping->textBoxPieces(*text.layoutObject(), 0, d->textContent.length()))
      out += std::to_string(p.domStart) + "-" + std::to_string(p.domEnd) + " ";
    return out;
  };
  {
    Fixture f(block(u"", u"&#x200b;\n"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "\xE2\x80\x8B");
    EXPECT_FALSE(d->isEmptyInline);
    EXPECT_EQ(d->items[0].endCollapseType, InlineItem::NotCollapsible);
    const auto lines = breakLines(f.node("t"), 100);
    ASSERT_OR_RETURN((lines.size()) == (1u));
    EXPECT_FALSE(lines[0].isEmptyLine);
    EXPECT_EQ(pieces(f), "0-1 ");
  }
  {
    Fixture f(block(u"", u"\n&#x200b;\n"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "\xE2\x80\x8B");
    EXPECT_EQ(pieces(f), "1-2 ");
  }
  {
    Fixture f(block(u"", u"a&#x200b;\n<br>b"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "a\xE2\x80\x8B\nb");
  }
  {
    Fixture f(block(u"", u"<span>a&#x200b;\n<div>b</div></span>"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "a\xE2\x80\x8B\xEF\xBF\xBC");
  }
  {
    // A space that did come out of the run still goes.
    Fixture f(block(u"", u"a \n"));
    EXPECT_EQ(utf8(f.data("t")->textContent.view()), "a");
    EXPECT_EQ(f.data("t")->items[0].endCollapseType, InlineItem::Collapsed);
  }
}

TEST(InlineItems, DataIsImmutableAndRebuiltAsNewObject) {
  Fixture f(block(u"", u"hello"));
  InlineNode node = f.node("t");
  const RefPtr<const InlineItemsData> first = node.itemsData();
  // Kept on the box from one layout to the next, whichever InlineNode asks.
  EXPECT_EQ(first.get(), f.node("t").itemsData().get());
  auto& text = static_cast<LayoutText&>(*firstTextOf(f, "t")->layoutObject());
  text.setText(String(u"changed text"), true);
  const RefPtr<const InlineItemsData> second = f.node("t").itemsData();
  EXPECT_NE(first.get(), second.get());
  EXPECT_EQ(utf8(second->textContent.view()), "changed text");
  // The old object is intact for the fragments that still point at it.
  EXPECT_EQ(utf8(first->textContent.view()), "hello");
  EXPECT_EQ(first->items[0].endOffset, 5u);
}

TEST(InlineItems, FirstLineVariant) {
  {
    Fixture f(page(u"<style>#t::first-line{font-size:32px;text-transform:uppercase}</style><div id=t>abc def <b>ghi</b></div>"));
    InlineNode node = f.node("t");
    const auto normal = node.itemsData(false);
    const auto firstLine = node.itemsData(true);
    EXPECT_NE(normal.get(), firstLine.get());
    EXPECT_EQ(utf8(normal->textContent.view()), "abc def ghi");
    EXPECT_EQ(utf8(firstLine->textContent.view()), "ABC DEF GHI");
    ASSERT_OR_RETURN((normal->items.size()) == (firstLine->items.size()));
    for (size_t i = 0; i < normal->items.size(); ++i) {
      EXPECT_EQ(normal->items[i].type, firstLine->items[i].type);
      EXPECT_EQ(normal->items[i].startOffset, firstLine->items[i].startOffset);
    }
    EXPECT_EQ(firstLine->items[0].style->computedFontSize(), 32);
    EXPECT_EQ(normal->items[0].style->computedFontSize(), 16);
    // The first line in the big font is the first line that wraps.
    const float wide = firstLine->items[0].positions->position(7) + 1;
    const auto lines = breakLines(node, wide);
    ASSERT_OR_RETURN((lines.size()) >= (2u));
    EXPECT_TRUE(lines[0].isFirstLine);
    EXPECT_FALSE(lines[1].isFirstLine);
    EXPECT_EQ(lines[0].results[0].item->style->computedFontSize(), 32);
    EXPECT_EQ(lines[1].results[0].item->style->computedFontSize(), 16);
    EXPECT_EQ(lines[0].lineStyle->computedFontSize(), 32);
    EXPECT_EQ(lines[1].lineStyle->computedFontSize(), 16);
  }
  {
    // What changes neither the layout nor an inherited property needs no second set of items.
    Fixture f(page(u"<style>#t::first-line{background:red}</style><div id=t>abc</div>"));
    EXPECT_EQ(f.node("t").itemsData(true).get(), f.node("t").itemsData(false).get());
  }
  {
    // The colour of the first line is painted from the first-line items (PhysicalFragment::style()): the variant keeps the shaping.
    Fixture f(page(u"<style>#t::first-line{color:red}</style><div id=t>abc</div>"));
    const RefPtr<const InlineItemsData> first = f.node("t").itemsData(true), plain = f.node("t").itemsData(false);
    EXPECT_TRUE(first.get() != plain.get());
    ASSERT_OR_RETURN((first->items.size()) >= (1u));
    EXPECT_TRUE(first->items[0].style->color() != plain->items[0].style->color());
  }
}

// --- Shaping ---------------------------------------------------------------------------------------------------------

TEST(InlineShaping, SharesResultsThroughTheCache) {
  clearInlineShapeCache();
  Fixture f(page(u"<div id=a>same words</div><div id=b>same words</div><div id=c>other words</div>"));
  const auto a = f.data("a"), b = f.data("b"), c = f.data("c");
  EXPECT_EQ(a->items[0].shapeResult.get(), b->items[0].shapeResult.get());
  EXPECT_NE(a->items[0].shapeResult.get(), c->items[0].shapeResult.get());
  const std::shared_ptr<const fonts::ShapeResult> kept = a->items[0].shapeResult;
  clearInlineShapeCache();
  // Results stay alive for who holds them; the same text shapes to the same advances afterwards.
  Fixture again(page(u"<div id=a>same words</div>"));
  EXPECT_NE(again.data("a")->items[0].shapeResult.get(), kept.get());
  EXPECT_NEAR(again.data("a")->items[0].shapeResult->width, kept->width, 0.001);
}

TEST(InlineShaping, ShapesAcrossBoxesWithTheSameFont) {
  // CSS Text 3 §7.3: inline boxes do not break shaping when they do not change the font; a change of size does.
  Fixture f(page(u"<div id=a>AV</div><div id=b>A<span>V</span></div><div id=c>A<span style=\"padding-left:0\">V</span></div>"));
  const auto a = f.data("a"), b = f.data("b");
  const float whole = a->items[0].positions->width();
  const float split = findItem(*b, Type::Text, 0)->positions->width() + findItem(*b, Type::Text, 1)->positions->width();
  EXPECT_NEAR(whole, split, 0.01);
}

TEST(InlineShaping, LetterAndWordSpacing) {
  Fixture f(page(u"<div id=a>ab cd</div><div id=b style=\"letter-spacing:2px\">ab cd</div>"
                 u"<div id=c style=\"word-spacing:5px\">ab cd</div><div id=d style=\"letter-spacing:10%;word-spacing:50%\">ab cd</div>"
                 u"<div id=e style=\"word-spacing:5px\">a&nbsp;b</div><div id=g>a&nbsp;b</div>"));
  const float base = f.data("a")->items[0].positions->width();
  EXPECT_NEAR(f.data("b")->items[0].positions->width(), base + 10, 0.01);
  EXPECT_NEAR(f.data("c")->items[0].positions->width(), base + 5, 0.01);
  // Percentages of the font size: Chrome 156.
  EXPECT_NEAR(f.data("d")->items[0].positions->width(), base + 5 * 1.6f + 8, 0.01);
  EXPECT_NEAR(f.data("e")->items[0].positions->width(), f.data("g")->items[0].positions->width() + 5, 0.01);
  EXPECT_NEAR(usedLetterSpacing(*f.data("b")->items[0].style), 2, 0.001);
}

// CSS Text 3 §8.2: no letter-spacing in cursive scripts, by script run. Each text once as it is and once spaced, what
// that adds against Chrome: it counts clusters, so another fallback font here makes no difference.
TEST(InlineShaping, LetterSpacingSkipsCursiveScripts) {
  std::string error;
  auto probe = JsonValue::parse(readProbe("letter-spacing-cursive.chrome.json"), &error);
  ASSERT_OR_RETURN(probe.has_value());
  std::u16string body;
  std::vector<std::string> names;
  for (const auto& [name, entry] : probe->asObject()) {
    const std::u16string text = utf8ToUtf16(entry["text"].asString(""));
    const std::u16string index = utf8ToUtf16(std::to_string(names.size()));
    body += u"<div id=a" + index + u" style=\"white-space:nowrap\">" + text + u"</div><div id=b" + index +
            u" style=\"white-space:nowrap;letter-spacing:2px\">" + text + u"</div>";
    names.push_back(name);
  }
  ASSERT_OR_RETURN((names.size()) > (50u));
  Fixture f(page(body));
  const auto widthOf = [&](const std::string& id) {
    const auto lines = breakLines(f.node(id.c_str()), 100000);
    return lines.empty() ? 0.f : lines[0].width.toFloat();
  };
  for (size_t i = 0; i < names.size(); ++i) {
    const float added = widthOf("b" + std::to_string(i)) - widthOf("a" + std::to_string(i));
    EXPECT_NEAR(added, (*probe)[names[i]]["added"].asNumber(-1), 0.05) << names[i];
  }
}

TEST(InlineShaping, FontRunsOfAView) {
  Fixture f(block(u"", u"x"));
  const auto d = f.data("t");
  const RefPtr<fonts::Font> font = d->items[0].shapeResult->font;
  ShapeResultView view;
  view.result = d->items[0].shapeResult;
  auto runs = std::make_shared<GlyphFontRuns>();
  for (const uint32_t start : {0u, 10u, 20u, 30u}) runs->push_back({start, font});
  view.fontRuns = runs;
  const auto rangesOf = [&](uint32_t a, uint32_t b) {
    view.startGlyph = a;
    view.endGlyph = b;
    std::string out;
    view.forEachFontRun([&](const fonts::Font*, uint32_t from, uint32_t to) {
      out += std::to_string(from) + "-" + std::to_string(to) + " ";
    });
    return out;
  };
  EXPECT_EQ(rangesOf(0, 40), "0-10 10-20 20-30 30-40 ");
  EXPECT_EQ(rangesOf(12, 18), "12-18 ");
  EXPECT_EQ(rangesOf(10, 20), "10-20 ");
  EXPECT_EQ(rangesOf(5, 25), "5-10 10-20 20-25 ");
  EXPECT_EQ(rangesOf(35, 36), "35-36 ");
  EXPECT_EQ(rangesOf(7, 7), "");
}

TEST(InlineShaping, TextPositions) {
  Fixture f(page(u"<div id=a>hello world</div><div id=r style=\"direction:rtl\">אבג דה</div>"));
  for (const char* id : {"a", "r"}) {
    const auto d = f.data(id);
    const InlineItem& item = d->items[0];
    const TextPositions& p = *item.positions;
    EXPECT_NEAR(p.width(), item.shapeResult->width, 0.01);
    EXPECT_EQ(p.position(item.startOffset), 0);
    EXPECT_NEAR(p.position(item.endOffset), p.width(), 0.01);
    for (uint32_t o = item.startOffset; o < item.endOffset; ++o) {
      EXPECT_LE(p.position(o), p.position(o + 1));
      EXPECT_LE(p.previousSafe(o), o);
      EXPECT_GE(p.nextSafe(o), o);
    }
    EXPECT_TRUE(p.isSafeToBreak(item.startOffset));
    EXPECT_TRUE(p.isSafeToBreak(item.endOffset));
    EXPECT_EQ(p.offsetForDistance(item.startOffset, p.position(3) + 0.001f), 3u);
    EXPECT_EQ(p.offsetForDistance(item.startOffset, 1e6f), item.endOffset);
    EXPECT_EQ(p.offsetForDistance(item.startOffset, -5), item.startOffset);
  }
}

TEST(InlineShaping, FontsPerLine) {
  Fixture f(block(u"", u"abc 日本語 def"));
  const auto d = f.data("t");
  const InlineItem& item = d->items[0];
  if (!item.fontRuns) return;  // no font fallback on this machine for Han
  ShapeResultView whole;
  whole.result = item.shapeResult;
  whole.fontRuns = item.fontRuns;
  whole.endGlyph = static_cast<uint32_t>(item.shapeResult->glyphs.size());
  EXPECT_GE(whole.usedFonts().size(), 2u);
  unsigned runs = 0;
  whole.forEachFontRun([&](const fonts::Font* font, uint32_t first, uint32_t last) {
    ++runs;
    EXPECT_TRUE(font != nullptr);
    EXPECT_LT(first, last);
    EXPECT_EQ(whole.fontForGlyph(first), font);
  });
  EXPECT_GE(runs, 2u);
  // A line of only the Latin word has only its font: line-height counts what is on the line (layout.md §10).
  const auto lines = breakLines(f.node("t"), item.positions->position(3) + 1);
  ASSERT_OR_RETURN((lines.size()) >= (2u));
  EXPECT_EQ(lines[0].results[0].shape.usedFonts().size(), 1u);
}

TEST(InlineShaping, Tabs) {
  Fixture f(page(u"<div id=a style=\"white-space:pre;tab-size:4\">a\tb</div><div id=w>a b</div>"
                 u"<div id=c style=\"white-space:pre;tab-size:20px\">a\tb</div>"
                 u"<div id=z style=\"white-space:pre;tab-size:0\">a\tb</div>"
                 u"<div id=s style=\"white-space:pre;tab-size:4\"><span style=\"font-size:32px\">a\tb</span></div>"
                 u"<div id=l style=\"white-space:pre;tab-size:4;letter-spacing:3px\">a\tb</div>"));
  const auto w = f.data("w");
  const float a = w->items[0].positions->position(1), space = w->items[0].positions->position(2) - a;
  const auto tabWidth = [&](const char* id) {
    const auto lines = breakLines(f.node(id), 1000);
    for (const InlineItemResult& r : lines[0].results)
      if (r.item->type == Type::Control) return r.inlineSize.toFloat();
    return -1.0f;
  };
  EXPECT_NEAR(tabWidth("a"), 4 * space - a, 0.05);
  EXPECT_NEAR(tabWidth("c"), 20 - a, 0.05);
  EXPECT_NEAR(tabWidth("z"), 0, 0.05);
  // The stops of a tab in a span of another size follow the font of the block (as measured).
  const auto big = f.data("s");
  const float bigA = findItem(*big, Type::Text)->positions->position(1);
  const float base = 4 * space;
  float expected = base - std::fmod(bigA, base);
  if (expected < space / 2) expected += base;
  EXPECT_NEAR(tabWidth("s"), expected, 0.05);
  // Letter spacing counts in the spaces of tab-size.
  EXPECT_NEAR(tabWidth("l"), 4 * (space + 3) - (a + 3), 0.05);
}

// --- The line breaker ------------------------------------------------------------------------------------------------

// CSS Text 3 §4: a line is shaped as a line. Where a break cuts what the shaper made depend on the other side, the edge
// is shaped again: the line measures what its text measures on its own.
TEST(LineBreaking, ReshapesAtLineEdges) {
  for (const char16_t* text
       : {u"AVAVAVAVAV", u"fifififififi", u"ToToToToTo", u"\u0627\u0644\u0639\u0631\u0628\u064A\u0629"}) {
    Fixture f(block(u"word-break:break-all", text));
    const auto d = f.data("t");
    const InlineItem& whole = d->items[0];
    const auto lines = breakLines(f.node("t"), whole.positions->width() * 0.4f);
    ASSERT_OR_RETURN(lines.size() >= 2u);
    for (const LineInfo& line : lines) {
      const InlineItemResult& r = line.results[0];
      const std::u16string piece(d->textContent.view().substr(r.startOffset, r.endOffset - r.startOffset));
      Fixture alone(block(u"white-space:nowrap", piece));
      EXPECT_NEAR(r.shape.width, alone.data("t")->items[0].positions->width(), 0.02) << utf8(piece);
      EXPECT_NEAR(r.inlineSize.toFloat(), r.shape.width, 1.f / 32);
      EXPECT_EQ(r.shape.isEmpty(), false);
    }
  }
}

// Fullwidth punctuation loses half its width next to other punctuation (`text-spacing-trim: normal`), not at the start
// of a line: the 16px font has opening brackets of 16px.
TEST(LineBreaking, ContextualSpacingAtLineStart) {
  Fixture f(block(u"font-family:'Hiragino Sans';width:50px", u"\u300C\u3042\u300D\u3001\u300C\u3044\u300D\u3002"));
  const auto lines = breakLines(f.node("t"), 50);
  ASSERT_OR_RETURN(lines.size() == 2u);
  Fixture alone(block(u"font-family:'Hiragino Sans';white-space:nowrap", u"\u300C\u3044\u300D\u3002"));
  EXPECT_NEAR(lines[1].results[0].shape.width, alone.data("t")->items[0].positions->width(), 0.02);
}

TEST(LineBreaking, WrapsAtSpaces) {
  Fixture f(block(u"", u"aaaa bbbb cccc"));
  const auto d = f.data("t");
  const float nine = positionIn(*d, 9);
  const auto lines = breakLines(f.node("t"), nine + 1);
  ASSERT_OR_RETURN((lines.size()) == (2u));
  EXPECT_EQ(describe(lines, *d), "aaaa bbbb|cccc");
  const InlineItemResult& r = lines[0].results[0];
  EXPECT_EQ(r.startOffset, 0u);
  EXPECT_EQ(r.endOffset, 9u);
  EXPECT_TRUE(r.canBreakAfter);
  EXPECT_GT(r.trailingSpaceWidth, LayoutUnit());
  EXPECT_NEAR(r.inlineSize.toFloat(), nine, 0.05);
  EXPECT_EQ(r.shape.width, r.shape.width);
  EXPECT_NEAR(r.shape.width, nine, 0.05);
  EXPECT_NEAR(lines[0].width.toFloat(), nine, 0.05);
  EXPECT_NEAR(lines[0].availableWidth.toFloat(), nine + 1, 0.05);
  EXPECT_FALSE(lines[0].isLastLine);
  EXPECT_FALSE(lines[0].hasOverflow);
  EXPECT_TRUE(lines[0].isFirstLine);
  EXPECT_FALSE(lines[0].isEmptyLine);
  EXPECT_EQ(lines[0].startOffset, 0u);
  EXPECT_EQ(lines[0].endOffset, 10u);
  ASSERT_OR_RETURN(lines[0].breakToken);
  EXPECT_EQ(lines[0].breakToken->textOffset(), 10u);
  EXPECT_EQ(lines[1].startOffset, 10u);
  EXPECT_FALSE(lines[1].isFirstLine);
  EXPECT_TRUE(lines[1].isLastLine);
  EXPECT_FALSE(lines[1].breakToken);
  // Exactly the width fits; the width less a little does not.
  EXPECT_EQ(f.lines("t", nine), "aaaa bbbb|cccc");
  EXPECT_EQ(f.lines("t", nine - 0.5f), "aaaa|bbbb cccc");
}

TEST(LineBreaking, OverflowsAtTheFirstOpportunity) {
  Fixture f(block(u"", u"aaaa bbbb cccc"));
  const auto lines = breakLines(f.node("t"), 1);
  EXPECT_EQ(describe(lines, *f.data("t")), "aaaa|bbbb|cccc");
  EXPECT_TRUE(lines[0].hasOverflow);
  Fixture zero(block(u"", u"a"));
  EXPECT_EQ(zero.lines("t", 0), "a");
  EXPECT_EQ(zero.lines("t", -5), "a");
}

TEST(LineBreaking, WhiteSpaceModes) {
  {
    Fixture f(block(u"white-space:nowrap", u"aaaa bbbb"));
    EXPECT_EQ(f.lines("t", 1), "aaaa bbbb");
  }
  {
    Fixture f(block(u"white-space:pre", u"aa  bb\ncc \n"));
    const auto lines = breakLines(f.node("t"), 1);
    EXPECT_EQ(describe(lines, *f.data("t")), "aa  bb<n>|cc <n>");
    EXPECT_TRUE(lines[0].hasForcedBreak);
    EXPECT_TRUE(lines[0].isLastLine);  // of its paragraph
    EXPECT_TRUE(lines[0].results.back().isForcedBreak);
    ASSERT_OR_RETURN(lines[0].breakToken);
    EXPECT_TRUE(lines[0].breakToken->isForcedBreak());
    // A line feed that ends the block makes no line after it.
    EXPECT_EQ(lines.size(), 2u);
  }
  {
    Fixture f(block(u"white-space:pre-line", u"aa  bb\ncc dd"));
    const auto d = f.data("t");
    EXPECT_EQ(f.lines("t", positionIn(*d, 2) + 1), "aa|bb<n>|cc|dd");
  }
}

TEST(LineBreaking, PreservedSpacesHang) {
  Fixture f(block(u"white-space:pre-wrap", u"aa   bb"));
  const auto d = f.data("t");
  const float two = positionIn(*d, 2);
  const auto lines = breakLines(f.node("t"), two + 1);
  ASSERT_OR_RETURN((lines.size()) == (2u));
  EXPECT_EQ(describe(lines, *d), "aa   |bb");
  ASSERT_OR_RETURN((lines[0].results.size()) == (2u));
  const InlineItemResult& spaces = lines[0].results[1];
  EXPECT_TRUE(spaces.hasOnlyTrailingSpaces);
  EXPECT_TRUE(spaces.hasHangingTrailingSpace);
  EXPECT_EQ(spaces.startOffset, 2u);
  EXPECT_EQ(spaces.endOffset, 5u);
  EXPECT_EQ(lines[0].hangWidth, spaces.inlineSize);
  EXPECT_TRUE(lines[0].hasTrailingSpaces);
  EXPECT_FALSE(lines[0].hasOverflow);
  // All fits: one fragment; at the end of the text they are in the word's result.
  EXPECT_EQ(breakLines(f.node("t"), 1000)[0].results.size(), 1u);
}

// CSS Text 3 §4.1.3, as measured: hangWidth is what is left out of min-content; text-align leaves it out on lines that
// wrap.
TEST(LineBreaking, HangWidth) {
  const auto hang = [](const std::u16string& style, const std::u16string& content, float width) {
    Fixture f(block(style, content));
    return breakLines(f.node("t"), width)[0].hangWidth.toFloat();
  };
  Fixture f(block(u"white-space:pre-wrap", u"aaaa   "));
  const float word = positionIn(*f.data("t"), 4), all = positionIn(*f.data("t"), 7);
  EXPECT_NEAR(hang(u"white-space:pre-wrap", u"aaaa   ", 1000), all - word, 0.05);
  EXPECT_NEAR(hang(u"white-space:pre-wrap", u"aaaa   ", word + 1), all - word, 0.05);
  EXPECT_NEAR(hang(u"white-space:pre-wrap", u"aaaa   bb", word + 1), all - word, 0.05);
  EXPECT_EQ(hang(u"white-space:pre", u"aaaa   ", 1000), 0);
  EXPECT_EQ(hang(u"white-space:break-spaces", u"aaaa   ", 1000), 0);
  EXPECT_EQ(hang(u"", u"aaaa   ", 1000), 0);
  EXPECT_NEAR(hang(u"white-space:pre-wrap", u"aaaa   <br>", 1000), all - word, 0.05);
  EXPECT_NEAR(hang(u"white-space:pre-wrap", u"<b>aaaa</b><i>   </i>", 1000), all - word, 0.1);
}

TEST(LineBreaking, Wbr) {
  // An opportunity whatever white-space says, without fragments, with a line box of its own at the start (as measured).
  Fixture nowrap(block(u"white-space:nowrap", u"aaaa<wbr>bbbb"));
  const auto d = nowrap.data("t");
  const auto lines = breakLines(nowrap.node("t"), positionIn(*d, 4) + 1);
  EXPECT_EQ(describe(lines, *d), "aaaa|bbbb");
  ASSERT_OR_RETURN((lines[0].results.size()) == (1u));
  EXPECT_EQ(lines[0].results[0].item->type, Type::Text);
  Fixture first(block(u"", u"<wbr>aaaa"));
  const auto firstLines = breakLines(first.node("t"), 0);
  EXPECT_EQ(describe(firstLines, *first.data("t")), "|aaaa");
  EXPECT_FALSE(firstLines[0].isEmptyLine);
  Fixture alone(block(u"", u"<wbr>"));
  const auto aloneLines = breakLines(alone.node("t"), 0);
  ASSERT_OR_RETURN((aloneLines.size()) == (1u));
  EXPECT_FALSE(aloneLines[0].isEmptyLine);
  EXPECT_FALSE(alone.data("t")->isEmptyInline);
  Fixture two(block(u"", u"aa<wbr><wbr>bb"));
  EXPECT_EQ(two.lines("t", 0), "aa|bb");
  // In text that does not wrap, the second <wbr> is the first thing on a line of its own (as measured).
  Fixture twoNowrap(block(u"white-space:nowrap", u"aa<wbr><wbr>bb"));
  EXPECT_EQ(twoNowrap.lines("t", 0), "aa||bb");
  Fixture twoAcrossTags(block(u"white-space:pre", u"aa<wbr><b><wbr></b>bb"));
  EXPECT_EQ(twoAcrossTags.lines("t", 0), "aa||bb");
  // A <wbr> inside a box that opens at the end of the line: the tag and the <wbr> stay, no empty line comes of them.
  Fixture inBox(block(u"white-space:nowrap", u"aa<span><wbr>bb</span>"));
  const auto inBoxLines = breakLines(inBox.node("t"), 0);
  EXPECT_EQ(describe(inBoxLines, *inBox.data("t")), "aa|bb");
}

TEST(LineBreaking, BreakSpaces) {
  Fixture f(block(u"white-space:break-spaces", u"aa  aa"));
  const auto d = f.data("t");
  const float three = positionIn(*d, 3);
  // Spaces do not hang: the second wraps.
  EXPECT_EQ(f.lines("t", three + 0.5f), "aa | aa");
  EXPECT_EQ(f.lines("t", 0), "aa | |aa");
  // Tabs wrap like text: those that fit are one result, a tab that does not fit starts the next line (as measured).
  Fixture tabs(block(u"white-space:break-spaces;tab-size:10px", u"\t\t\t"));
  const auto tabLines = breakLines(tabs.node("t"), 25);
  ASSERT_OR_RETURN((tabLines.size()) == (2u));
  EXPECT_EQ(tabLines[0].results[0].endOffset, 2u);
  EXPECT_EQ(tabLines[1].results[0].startOffset, 2u);
  EXPECT_EQ(tabLines[1].results[0].endOffset, 3u);
  const auto narrow = breakLines(tabs.node("t"), 5);
  ASSERT_OR_RETURN((narrow.size()) == (3u));
  EXPECT_EQ(narrow[0].results[0].endOffset, 1u);
}

TEST(LineBreaking, LeadingPreservedSpaces) {
  Fixture f(block(u"white-space:pre-wrap", u"  aa bb"));
  const auto d = f.data("t");
  // A wrap opportunity after them: at the start of the text or after a line feed only.
  const auto lines = breakLines(f.node("t"), positionIn(*d, 2) + 1);
  ASSERT_OR_RETURN((lines.size()) >= (2u));
  EXPECT_EQ(lines[0].results[0].endOffset, 2u);
  EXPECT_TRUE(lines[0].results[0].canBreakAfter);
  Fixture g(block(u"white-space:pre-wrap", u"aa\n  bb"));
  const auto gd = g.data("t");
  EXPECT_EQ(describe(breakLines(g.node("t"), 0), *gd), "aa<n>|  |bb");
  Fixture h(block(u"white-space:pre-wrap", u"aa  "));
  EXPECT_EQ(describe(breakLines(h.node("t"), 1000), *h.data("t")), "aa  ");
}

TEST(LineBreaking, CollapsedTrailingSpaceAcrossBoxes) {
  Fixture f(block(u"", u"aa <b>bb </b>cc"));
  const auto d = f.data("t");
  const float bb = positionIn(*d, 3) + findItem(*d, Type::Text, 1)->positions->position(5);
  const auto lines = breakLines(f.node("t"), bb + 1);
  EXPECT_EQ(describe(lines, *d), "aa bb|cc");
  // The open tag of a box whose text goes on the next line goes with it.
  const auto narrow = breakLines(f.node("t"), positionIn(*d, 2) + 1);
  ASSERT_OR_RETURN((narrow.size()) >= (2u));
  EXPECT_EQ(narrow[0].results.back().item->type, Type::Text);
  EXPECT_EQ(narrow[1].results.front().item->type, Type::OpenTag);
}

TEST(LineBreaking, MixedWrapModes) {
  // CSS Text 3 §5.1: an opportunity at a space belongs to the box of the space.
  const auto at0 = [](const std::u16string& style, const std::u16string& content) {
    Fixture f(block(style, content));
    return f.lines("t", 0);
  };
  EXPECT_EQ(at0(u"white-space:nowrap", u"aa <span style=\"white-space:normal\">bb cc</span>"), "aa bb|cc");
  EXPECT_EQ(at0(u"", u"aa <span style=\"white-space:nowrap\">bb cc</span>"), "aa|bb cc");
  EXPECT_EQ(at0(u"", u"<span style=\"white-space:nowrap\">aa </span>bb"), "aa bb");
  // Wrapping text then a space that does not wrap: as measured.
  EXPECT_EQ(at0(u"white-space:nowrap", u"<span style=\"white-space:normal\">aa</span> bb"), "aa|bb");
  // A collapsed space in text that wraps after one that does not: a generated opportunity (Blink's).
  EXPECT_EQ(at0(u"white-space:nowrap", u"aa <span style=\"white-space:normal\"> bb cc</span>"), "aa|bb|cc");
  // The opportunity is not on the final result, it only served the rewind.
  Fixture f(block(u"white-space:nowrap", u"aa <span style=\"white-space:normal\"> bb</span>"));
  for (const LineInfo& line : breakLines(f.node("t"), 0))
    for (const InlineItemResult& r : line.results) EXPECT_FALSE(r.item->isGeneratedBreak);
  // After a wrapping box, text that does not wrap can make the line overflow back to an opportunity in that box.
  Fixture g(block(u"white-space:nowrap", u"<span style=\"white-space:normal\">aa bb</span>cc dd"));
  const float width = findItem(*g.data("t"), Type::Text)->positions->position(5);
  EXPECT_EQ(g.lines("t", width + 1), "aa|bbcc dd");
}

TEST(LineBreaking, WordBreakAndOverflowWrap) {
  {
    Fixture f(block(u"overflow-wrap:break-word", u"aaaaaaaa aa"));
    const auto d = f.data("t");
    EXPECT_EQ(f.lines("t", positionIn(*d, 4) + 0.5f), "aaaa|aaaa|aa");
    EXPECT_EQ(f.lines("t", 1000), "aaaaaaaa aa");
  }
  {
    Fixture f(block(u"word-break:break-word", u"aaaaaaaa"));
    EXPECT_EQ(f.lines("t", positionIn(*f.data("t"), 4) + 0.5f), "aaaa|aaaa");
  }
  {
    Fixture f(block(u"word-break:break-all", u"aaaa bbbb"));
    const auto d = f.data("t");
    EXPECT_EQ(f.lines("t", positionIn(*d, 2) + 0.5f), "aa|aa|bb|bb");
  }
  {
    Fixture f(block(u"word-break:keep-all", u"日本語 日本"));
    EXPECT_EQ(f.lines("t", 1), "日本語|日本");
  }
  {
    Fixture f(block(u"word-break:auto-phrase", u"aa bb"));  // without a phrase segmenter: as normal, as the plan says
    EXPECT_EQ(f.lines("t", 1), "aa|bb");
  }
  {
    Fixture f(block(u"line-break:anywhere", u"aaaa"));
    EXPECT_EQ(f.lines("t", positionIn(*f.data("t"), 2) + 0.5f), "aa|aa");
  }
  {
    // Word first where it fits, then anywhere: the whole line is broken again.
    Fixture f(block(u"overflow-wrap:anywhere", u"aa aaaaaaaa"));
    const auto d = f.data("t");
    EXPECT_EQ(f.lines("t", positionIn(*d, 5) + 0.5f), "aa|aaaa|aaaa");
  }
}

TEST(LineBreaking, SoftHyphens) {
  Fixture f(block(u"", u"aaa­bbb"));
  const auto d = f.data("t");
  const float three = positionIn(*d, 3);
  {
    const auto lines = breakLines(f.node("t"), three + 10);
    ASSERT_OR_RETURN((lines.size()) == (2u));
    const InlineItemResult& r = lines[0].results[0];
    EXPECT_TRUE(r.isHyphenated);
    EXPECT_GT(r.hyphenInlineSize, LayoutUnit());
    EXPECT_TRUE(r.hyphenShape != nullptr);
    EXPECT_NEAR(r.inlineSize.toFloat(), three, 0.05);  // the hyphen apart
    EXPECT_EQ(lines[0].width, r.inlineSize + r.hyphenInlineSize);
    EXPECT_FALSE(lines[1].results[0].isHyphenated);
  }
  {
    // The hyphen must fit too: when it does not, the line overflows with it anyway, at the only opportunity.
    const auto lines = breakLines(f.node("t"), three + 0.5f);
    ASSERT_OR_RETURN((lines.size()) == (2u));
    EXPECT_TRUE(lines[0].results[0].isHyphenated);
    EXPECT_TRUE(lines[0].hasOverflow);
  }
  {
    // Everything fits: no hyphen.
    const auto lines = breakLines(f.node("t"), 1000);
    ASSERT_OR_RETURN((lines.size()) == (1u));
    EXPECT_FALSE(lines[0].results[0].isHyphenated);
    EXPECT_EQ(lines[0].results[0].hyphenInlineSize, LayoutUnit());
  }
  Fixture none(block(u"hyphens:none", u"aaa­bbb"));
  EXPECT_EQ(none.lines("t", 1), "aaa­bbb");
  Fixture custom(block(u"hyphenate-character:'XYZ'", u"aaa­bbb"));
  const auto customLines = breakLines(custom.node("t"), 1);
  EXPECT_GT(customLines[0].results[0].hyphenInlineSize, breakLines(f.node("t"), 1)[0].results[0].hyphenInlineSize);
}

// U+3000 at the end of a line, in collapsible text (as measured, tests/probes/layout-inline-breaking/line-ends.html has
// the rest): it hangs in a result of its own, a space after it goes with it when text came before it on the line and is
// dropped when not.
TEST(LineBreaking, IdeographicSpaceHangs) {
  const auto offsets = [](Fixture& f, float width) {
    std::string out;
    for (const LineInfo& line : breakLines(f.node("t"), width)) {
      if (!out.empty()) out += '|';
      for (const InlineItemResult& r : line.results) {
        if (r.endOffset > r.startOffset) out += std::to_string(r.startOffset) + "-" + std::to_string(r.endOffset) + " ";
      }
    }
    return out;
  };
  Fixture after(block(u"", u"aa\u3000 bb"));
  EXPECT_EQ(offsets(after, positionIn(*after.data("t"), 2) + 1), "0-2 2-4 |4-6 ");
  EXPECT_EQ(offsets(after, 0), "0-2 2-4 |4-6 ");
  Fixture alone(block(u"", u"\u3000 aa"));
  EXPECT_EQ(offsets(alone, 0), "0-1 |2-4 ");
  Fixture two(block(u"", u"\u3000\u3000 aa"));
  EXPECT_EQ(offsets(two, 0), "0-2 |3-5 ");
  // In a new item after a space: it goes on the line that ended there if an opportunity follows.
  Fixture nextItem(block(u"", u"aa <b>\u3000 bb</b>"));
  EXPECT_EQ(offsets(nextItem, 0), "0-3 3-5 |5-7 ");
  Fixture noOpportunity(block(u"", u"aa <b>\u3000.bb</b>"));
  EXPECT_EQ(offsets(noOpportunity, 0), "0-2 |3-7 ");
  // A space at the start of the item: it stays, in front of the U+3000.
  Fixture spaceFirst(block(u"", u"aa<b> \u3000bb</b>"));
  EXPECT_EQ(offsets(spaceFirst, 0), "0-2 2-3 3-4 |4-6 ");
  Fixture spaceFirstNoOpportunity(block(u"", u"aa<b> \u3000)bb</b>"));  // in one item the U+3000 hangs regardless
  EXPECT_EQ(offsets(spaceFirstNoOpportunity, 0), "0-2 2-3 3-4 |4-7 ");
  // At the end of the item whatever the next opportunity, here after the U+200B.
  Fixture itemEnd(block(u"", u"aa\u3000<b>&#x200b;</b>"));
  EXPECT_EQ(offsets(itemEnd, positionIn(*itemEnd.data("t"), 2) + 1), "0-2 2-3 |3-4 ");
  // Preserved: everything of the run stays with it.
  Fixture pre(block(u"white-space:pre-wrap", u"aa<b>  \u3000bb</b>"));
  const float aa = positionIn(*pre.data("t"), 2);
  const float space = findItem(*pre.data("t"), Type::Text, 1)->positions->position(3) -
                      findItem(*pre.data("t"), Type::Text, 1)->positions->position(2);
  EXPECT_EQ(offsets(pre, aa + 2 * space + 1), "0-2 2-4 4-5 |5-7 ");
}

// A soft hyphen that ends the text shows, whatever `hyphens` says; one before spaces that hang too. More text on the
// line takes it off (Chrome: `aaa&shy;` is as wide as `aaa-`, `日本&shy;` wraps where the hyphen does not fit).
TEST(LineBreaking, SoftHyphenAtTheEndOfTheLine) {
  {
    Fixture f(block(u"", u"aaa&shy;"));
    const auto lines = breakLines(f.node("t"), 1000);
    ASSERT_OR_RETURN((lines.size()) == (1u));
    EXPECT_TRUE(lines[0].results[0].isHyphenated);
    EXPECT_GT(lines[0].width, lines[0].results[0].inlineSize);
    Fixture none(block(u"hyphens:none", u"aaa&shy;"));
    EXPECT_TRUE(breakLines(none.node("t"), 1000)[0].results[0].isHyphenated);
    // Lines of max-content have nothing to show it at.
    EXPECT_FALSE(breakLines(f.node("t"), 1000, Mode::MaxContent)[0].results[0].isHyphenated);
  }
  {
    // Fits without the hyphen, not with it: the line breaks at the last opportunity that does.
    Fixture f(block(u"", u"aa aa&shy;"));
    const float full = positionIn(*f.data("t"), 5);
    EXPECT_EQ(f.lines("t", full + 0.5f), "aa|aa\xC2\xAD");
  }
  {
    Fixture f(block(u"", u"aaa&shy; bbb"));
    const auto lines = breakLines(f.node("t"), positionIn(*f.data("t"), 4) + 8);
    ASSERT_OR_RETURN((lines.size()) == (2u));
    EXPECT_TRUE(lines[0].results[0].isHyphenated);
    EXPECT_EQ(lines[0].results[0].endOffset, 4u);
  }
  {
    // What follows on the line takes it off, a line that ends there keeps it.
    Fixture f(block(u"", u"aaa&shy;<b>bbb</b>"));
    const auto lines = breakLines(f.node("t"), 1000);
    ASSERT_OR_RETURN((lines.size()) == (1u));
    EXPECT_FALSE(lines[0].results[0].isHyphenated);
    const auto broken = breakLines(f.node("t"), positionIn(*f.data("t"), 4) + 10);
    ASSERT_OR_RETURN((broken.size()) == (2u));
    EXPECT_TRUE(broken[0].results[0].isHyphenated);
  }
  {
    // Room for the hyphen comes off until a break before it fits with the hyphen.
    Fixture f(block(u"", u"&shy; &shy;aaa"));
    const InlineItem& item = *findItem(*f.data("t"), Type::Text);
    const auto lines = breakLines(f.node("t"), item.positions->position(3) + 1);
    ASSERT_OR_RETURN((lines.size()) >= (2u));
    EXPECT_EQ(lines[0].results[0].endOffset, 1u);
    EXPECT_TRUE(lines[0].results[0].isHyphenated);
    // `hyphens: none` keeps no break after one, yet before a space that hangs it counts like any other.
    Fixture none(block(u"hyphens:none", u"a &shy; b"));
    const InlineItem& noneItem = *findItem(*none.data("t"), Type::Text);
    EXPECT_EQ(utf8(noneItem.positions ? none.data("t")->textContent.view() : StringView()), "a \xC2\xAD b");
    const auto noneLines = breakLines(none.node("t"), noneItem.positions->position(3) + 0.5f);
    ASSERT_OR_RETURN((noneLines.size()) == (2u));
    EXPECT_EQ(noneLines[0].results[0].endOffset, 1u);
    EXPECT_EQ(noneLines[1].results[0].startOffset, 2u);
    EXPECT_EQ(noneLines[1].results[0].endOffset, 5u);
  }
  {
    // The soft hyphen is class BA in Chrome's ICU: an opportunity before U+00A0.
    const std::u16string text = u"a\u00AD\u00A0";
    const BreakOpportunities breaks(text, LineBreakType::Normal, style::ELineBreak::Auto, false, nullptr);
    EXPECT_TRUE(breaks.isBreakable(2));
  }
}

TEST(LineBreaking, InlineBoxEdges) {
  Fixture f(block(u"", u"aa <span style=\"padding:0 10px;margin:0 5px;border:1px solid\">bb</span> cc"));
  const auto d = f.data("t");
  const auto lines = breakLines(f.node("t"), 1000);
  ASSERT_OR_RETURN((lines.size()) == (1u));
  const InlineItemResult* open = nullptr;
  const InlineItemResult* close = nullptr;
  for (const InlineItemResult& r : lines[0].results) {
    if (r.item->type == Type::OpenTag) open = &r;
    if (r.item->type == Type::CloseTag) close = &r;
  }
  ASSERT_OR_RETURN(open && close);
  EXPECT_EQ(open->inlineSize, LayoutUnit(16));
  EXPECT_EQ(close->inlineSize, LayoutUnit(16));
  EXPECT_TRUE(open->hasEdge);
  EXPECT_EQ(open->marginInlineStart, LayoutUnit(5));
  EXPECT_EQ(close->marginInlineEnd, LayoutUnit(5));
  EXPECT_EQ(open->padding.inlineStart, LayoutUnit(10));
  EXPECT_EQ(open->borders.inlineStart, LayoutUnit(1));
  // An end edge counts for what fits: text that fits by itself goes down with its box.
  const float aa = findItem(*d, Type::Text, 0)->positions->width(), bb =
      findItem(*d, Type::Text, 1)->positions->width();
  EXPECT_EQ(f.lines("t", aa + 16 + bb + 1), "aa|bb|cc");
  EXPECT_EQ(f.lines("t", aa + 16 + bb + 16 + 1), "aa bb|cc");
  // A negative margin brings the position back.
  Fixture g(block(u"", u"aaaa<span style=\"margin-left:-20px\">bbbb</span>"));
  const auto gd = g.data("t");
  const float all = findItem(*gd, Type::Text, 0)->positions->width() + findItem(*gd, Type::Text, 1)->positions->width();
  const auto one = breakLines(g.node("t"), all - 20 + 1);
  EXPECT_EQ(describe(one, *gd), "aaaabbbb");
  EXPECT_FALSE(one[0].hasOverflow);
}

TEST(LineBreaking, BoxDecorationBreakClone) {
  Fixture f(block(u"", u"<span style=\"box-decoration-break:clone;padding:0 10px\">aaaa bbbb</span>"));
  const auto d = f.data("t");
  const auto lines = breakLines(f.node("t"), 1);
  ASSERT_OR_RETURN((lines.size()) == (2u));
  const float four = positionIn(*d, 4);
  // The start edge on each line counts, the end edge overflows (as measured).
  EXPECT_NEAR(lines[1].width.toFloat(), positionIn(*d, 9) - positionIn(*d, 5) + 20, 0.1);
  EXPECT_NEAR(lines[0].width.toFloat(), four + 10, 0.1);
  EXPECT_TRUE(d->hasClonedDecorations);
}

TEST(LineBreaking, AtomicInlines) {
  Fixture f(block(u"", u"aa<img width=10 height=10 style=\"margin:0 3px\">bb"));
  const auto d = f.data("t");
  const auto lines = breakLines(f.node("t"), 1000);
  ASSERT_OR_RETURN((lines.size()) == (1u));
  const InlineItemResult* atomic = nullptr;
  for (const InlineItemResult& r : lines[0].results)
    if (r.item->type == Type::AtomicInline) atomic = &r;
  ASSERT_OR_RETURN(atomic != nullptr);
  EXPECT_EQ(atomic->inlineSize, LayoutUnit(16));  // its margin box
  EXPECT_EQ(atomic->marginInlineStart, LayoutUnit(3));
  EXPECT_EQ(atomic->marginInlineEnd, LayoutUnit(3));
  EXPECT_TRUE(atomic->layoutResult != nullptr);
  EXPECT_TRUE(atomic->shouldCreateLineBox);
  EXPECT_EQ(f.lines("t", 1), "aa|<a>|bb");
  const float aa = positionIn(*d, 2);
  EXPECT_EQ(f.lines("t", aa + 16 + 1), "aa<a>|bb");
  // Inline-block with text: min- and max-content for intrinsic sizes.
  Fixture g(block(u"", u"<span id=i style=\"display:inline-block\">aaaa bbbb</span>"));
  const auto gd = g.data("t");
  const auto content = breakLines(g.node("t"), 1000, Mode::MaxContent);
  const auto minimum = breakLines(g.node("t"), 0, Mode::MinContent);
  EXPECT_GT(content[0].width, minimum[0].width);
  EXPECT_TRUE(content[0].results[0].layoutResult == nullptr);
  // A no-wrap space after an atomic inline has an opportunity before it, as measured.
  Fixture h(block(u"", u"<img width=10 height=10><span style=\"white-space:nowrap\"> <img width=10 height=10></span>"));
  EXPECT_EQ(h.lines("t", 12), "<a>|<a>");
  // Boxes that start right before the atomic inline go down with it.
  Fixture k(block(u"", u"aa<span><img width=10 height=10></span>"));
  const auto kl = breakLines(k.node("t"), 1);
  ASSERT_OR_RETURN((kl.size()) == (2u));
  EXPECT_EQ(kl[1].results.front().item->type, Type::OpenTag);
  // As measured, an atomic inline breaks from what is next to it whatever that is, unlike U+FFFC in text, where UAX #14
  // LB14, LB19 and LB12 keep `(`, `"` and U+00A0 before it and LB13 `,` after it.
  const std::u16string img = u"<img width=10 height=10>";
  for (const char16_t* before : {u"(", u"\"", u"&nbsp;"}) {
    Fixture text(block(u"", std::u16string(before) + img + u"a"));
    const auto lines = breakLines(text.node("t"), 0);
    EXPECT_EQ(lines.size(), 3u) << utf8(before);
  }
  for (const char16_t* after : {u",", u"\"", u")", u"&nbsp;"}) {
    Fixture text(block(u"", u"a" + img + after));
    EXPECT_EQ(breakLines(text.node("t"), 0).size(), 3u) << utf8(after);
  }
  // A box with nothing in it does not hide the opportunity before the image.
  Fixture empty(block(u"", u"a <span></span>" + img));
  EXPECT_EQ(breakLines(empty.node("t"), 12).size(), 2u);
}

TEST(LineBreaking, ListMarkers) {
  Fixture f(page(u"<ul style=\"margin:0;padding:0\"><li id=d style=\"list-style-position:inside\">x</li>"
                 u"<li id=c style=\"list-style:inside disclosure-closed\">x</li></ul>"));
  for (const char* id : {"d", "c"}) {
    const auto d = f.data(id);
    const InlineItem* marker = nullptr;
    for (const InlineItem& item : d->items)
      if (item.isSymbolMarker) marker = &item;
    ASSERT_OR_RETURN(marker != nullptr);
    EXPECT_NEAR(marker->positions->width(), symbolMarkerAdvance(*marker->style), 0.01);
  }
  // As measured: the symbol with margins of -1 and 1em; a disclosure triangle 0.66em and 0.4em, each cut to a layout
  // unit.
  const InlineItem* disclosure = nullptr;
  const auto closed = f.data("c");
  for (const InlineItem& item : closed->items)
    if (item.isSymbolMarker) disclosure = &item;
  EXPECT_NEAR(symbolMarkerAdvance(*disclosure->style), 16.9375, 0.001);
  EXPECT_NEAR(symbolMarkerWidth(*disclosure->style), 10.546875, 0.001);
}

class FakeFloats final : public LineFloatHandler {
 public:
  LayoutUnit size;
  bool accept = true;
  int calls = 0;
  LayoutUnit lastUsed;
  LayoutUnit floatInlineSize(LayoutBox&) override { return size; }
  std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox&, LayoutUnit used,
                                                        const LineLayoutOpportunity& current) override {
    ++calls;
    lastUsed = used;
    if (!accept) return std::nullopt;
    LineLayoutOpportunity o = current;
    o.lineRightOffset -= size;
    return o;
  }
};

TEST(LineBreaking, FloatsInterruptTheLine) {
  Fixture f(block(u"", u"aa <span style=\"float:left;width:50px;height:1px\"></span>bb cc"));
  const auto d = f.data("t");
  const InlineItem* first = findItem(*d, Type::Text);
  const InlineItem* second = findItem(*d, Type::Text, 1);
  const float aabb = first->positions->width() + second->positions->position(second->startOffset + 2);
  const float all = first->positions->width() + second->positions->width();
  {
    // No handler: the float waits for the end of the line and takes no room on it.
    const auto lines = breakLines(f.node("t"), all + 1);
    EXPECT_EQ(describe(lines, *d), "aa bb cc");
    bool hasFloat = false;
    for (const InlineItemResult& r : lines[0].results)
      if (r.item->type == Type::Floating) {
        hasFloat = true;
        EXPECT_EQ(r.inlineSize, LayoutUnit());
      }
    EXPECT_TRUE(hasFloat);
  }
  {
    FakeFloats floats;
    floats.size = LayoutUnit(50);
    const auto lines = breakLines(f.node("t"), aabb + 50 + 1, Mode::Content, &floats);
    EXPECT_EQ(floats.calls, 1);
    EXPECT_NEAR(floats.lastUsed.toFloat(), first->positions->width(), 0.05);
    EXPECT_EQ(describe(lines, *d), "aa bb|cc");
    EXPECT_NEAR(lines[0].availableWidth.toFloat(), aabb + 1, 0.05);
  }
  {
    // It does not fit next to what is on the line: below the line, with the line's width as it was.
    FakeFloats floats;
    floats.size = LayoutUnit(1000);
    const auto lines = breakLines(f.node("t"), all + 1, Mode::Content, &floats);
    EXPECT_EQ(floats.calls, 0);
    EXPECT_EQ(describe(lines, *d), "aa bb cc");
  }
  {
    // The handler refuses (rule 5 or clearance): same; and the next float may not go above it.
    Fixture g(block(u"",
                    u"a<span style=\"float:left;width:5px\"></span>b<span style=\"float:left;width:5px\"></span>c"));
    FakeFloats floats;
    floats.size = LayoutUnit(5);
    floats.accept = false;
    (void)breakLines(g.node("t"), 1000, Mode::Content, &floats);
    EXPECT_EQ(floats.calls, 1);
  }
}

TEST(LineBreaking, OpportunityPerLine) {
  Fixture f(block(u"", u"aaaa bbbb cccc"));
  const auto d = f.data("t");
  const float nine = positionIn(*d, 9);
  const ConstraintSpace space = spaceFor(nine + 1);
  ExclusionSpace exclusions;
  LineBreaker breaker(f.node("t"), Mode::Content, space, opportunityFor(nine + 1), nullptr, &exclusions);
  LineInfo line;
  breaker.nextLine(&line);
  EXPECT_EQ(line.endOffset, 10u);
  breaker.setLineOpportunity(opportunityFor(1));
  breaker.nextLine(&line);
  EXPECT_TRUE(line.hasOverflow);
  EXPECT_FALSE(breaker.isFinished() && line.endOffset != 14u);
}

// A breaker made anew per line from the token of the last one lays out the same lines as one breaker.
TEST(LineBreaking, BreakTokensResume) {
  const std::u16string contents[] = {
      u"aaaa bbbb cccc dddd eeee",
      u"aa <b>bb </b><i> cc</i> dd<span style=\"padding:0 3px\"> ee</span>",
      u"aaa­bbb ccc­ddd eee",
      u"abc אבג דהו def ghi",
      u"aa<br>bb cc<br> dd",
      u"aa<img width=20 height=5>bb <img width=20 height=5> cc",
      u"aa<wbr>bb<wbr>cc dd",
  };
  const std::u16string styles[] =
      {u"", u"white-space:pre-wrap", u"overflow-wrap:anywhere", u"word-break:break-all", u"text-wrap:balance",
          u"text-wrap:pretty"};
  for (const std::u16string& content : contents) {
    for (const std::u16string& style : styles) {
      Fixture f(block(style, content), false);
      const auto d = f.data("t");
      for (float width : {0.f, 20.f, 45.f, 70.f, 110.f, 1000.f}) {
        EXPECT_EQ(describe(breakLinesOneByOne(f.node("t"), width), *d), describe(breakLines(f.node("t"), width), *d));
      }
    }
  }
}

TEST(LineBreaking, TextIndent) {
  Fixture f(block(u"text-indent:20px", u"aaaa bbbb"));
  const auto lines = breakLines(f.node("t"), 1);
  EXPECT_EQ(lines[0].textIndent, LayoutUnit(20));
  EXPECT_EQ(lines[1].textIndent, LayoutUnit());
  EXPECT_NEAR(lines[0].width.toFloat(), 20 + positionIn(*f.data("t"), 4), 0.05);
  Fixture each(block(u"text-indent:20px each-line", u"aa<br>bb cc"));
  const auto eachLines = breakLines(each.node("t"), 1);
  ASSERT_OR_RETURN((eachLines.size()) == (3u));
  EXPECT_EQ(eachLines[1].textIndent, LayoutUnit(20));
  EXPECT_EQ(eachLines[2].textIndent, LayoutUnit());
  Fixture hanging(block(u"text-indent:20px hanging", u"aa bb"));
  const auto hangingLines = breakLines(hanging.node("t"), 1);
  EXPECT_EQ(hangingLines[0].textIndent, LayoutUnit());
  EXPECT_EQ(hangingLines[1].textIndent, LayoutUnit(20));
  Fixture percent(block(u"text-indent:10%", u"aa"));
  EXPECT_EQ(breakLines(percent.node("t"), 200)[0].textIndent, LayoutUnit(20));
  // Intrinsic sizes resolve percentages against nothing (CSS Sizing 3 §5.2.1).
  EXPECT_EQ(breakLines(percent.node("t"), 200, Mode::MaxContent)[0].textIndent, LayoutUnit());
}

// An empty line does not count as the first formatted line: when the indent leaves no room for a float, the float has
// a line of its own and the text after it keeps the indent and the ::first-line style (Chrome: x = 158 for text-indent
// 150px and width 100px). The same when the lines are made one by one from break tokens.
TEST(LineBreaking, FirstFormattedLineSkipsEmptyLines) {
  const std::u16string floatFirst = u"<span style=\"float:left;width:30px;height:5px\"></span>";
  const auto check = [](const std::vector<LineInfo>& lines) {
    ASSERT_OR_RETURN((lines.size()) >= (2u));
    EXPECT_TRUE(lines[0].isEmptyLine);
    EXPECT_TRUE(lines[0].isFirstLine);
    EXPECT_EQ(lines[0].textIndent, LayoutUnit(40));
    EXPECT_FALSE(lines[1].isEmptyLine);
    EXPECT_TRUE(lines[1].isFirstLine);
    EXPECT_EQ(lines[1].textIndent, LayoutUnit(40));
    if (lines.size() > 2) {
      EXPECT_FALSE(lines[2].isFirstLine);
      EXPECT_EQ(lines[2].textIndent, LayoutUnit());
    }
  };
  Fixture f(block(u"text-indent:40px", floatFirst + u"aaaa bbbb"));
  check(breakLines(f.node("t"), 10));
  check(breakLinesOneByOne(f.node("t"), 10));
  // Offsets past the first item of content are not the first line, however they were reached.
  const auto lines = breakLinesOneByOne(f.node("t"), 10);
  EXPECT_FALSE(lines.back().isFirstLine);
  {
    Fixture styled(page(u"<style>#t::first-line{font-size:32px}</style><div id=t style=\"text-indent:40px\">" +
                        floatFirst + u"aaaa bbbb</div>"));
    const auto one = breakLinesOneByOne(styled.node("t"), 10);
    ASSERT_OR_RETURN((one.size()) >= (3u));
    EXPECT_EQ(one[1].results.back().item->style->computedFontSize(), 32);
    EXPECT_EQ(one[2].results.back().item->style->computedFontSize(), 16);
  }
}

// CSS Text 3 §7.1 applies to the first formatted line of an element: an anonymous box after a sibling has none (as
// measured: `<div>a</div>text` has the indent on `a`, not on `text`; a leading run of text has it).
TEST(LineBreaking, AnonymousBlocksAfterASiblingHaveNoFirstLine) {
  Fixture f(block(u"text-indent:50px", u"text<div>a</div>text2"));
  const LayoutObject* first = f.box("t").firstChild();
  ASSERT_OR_RETURN(first != nullptr && first->isAnonymous());
  const LayoutObject* last = f.box("t").lastChild();
  ASSERT_OR_RETURN(last != nullptr && last != first && last->isAnonymous());
  const auto firstLines = breakLines(InlineNode(static_cast<LayoutBox*>(const_cast<LayoutObject*>(first))), 1000);
  ASSERT_OR_RETURN((firstLines.size()) == (1u));
  EXPECT_EQ(firstLines[0].textIndent, LayoutUnit(50));
  EXPECT_TRUE(firstLines[0].isFirstLine);
  const auto lastLines = breakLines(InlineNode(static_cast<LayoutBox*>(const_cast<LayoutObject*>(last))), 1000);
  ASSERT_OR_RETURN((lastLines.size()) == (1u));
  EXPECT_EQ(lastLines[0].textIndent, LayoutUnit());
  EXPECT_FALSE(lastLines[0].isFirstLine);
}

TEST(LineBreaking, AlignmentFields) {
  const auto first = [](const std::u16string& style, const std::u16string& content, float width = 1) {
    Fixture f(block(style, content));
    return breakLines(f.node("t"), width);
  };
  auto lines = first(u"text-align:justify", u"aa bb<br>cc dd ee", 1000);
  ASSERT_OR_RETURN((lines.size()) == (2u));
  EXPECT_EQ(lines[0].expansionOpportunityCount, 1u);
  EXPECT_EQ(lines[1].expansionOpportunityCount, 2u);
  EXPECT_EQ(lines[1].results[0].expansionOpportunityCount, 2u);
  EXPECT_TRUE(lines[0].needsAccurateEndPosition);
  EXPECT_EQ(lines[1].textAlign, style::ETextAlign::Start);  // the last line: text-align-last auto
  lines = first(u"text-align:justify;text-align-last:justify", u"aa bb", 1000);
  EXPECT_EQ(lines[0].textAlign, style::ETextAlign::Justify);
  lines = first(u"text-align:justify", u"aa bb cc", 1);
  EXPECT_EQ(lines[0].textAlign, style::ETextAlign::Justify);
  EXPECT_EQ(lines[2].textAlign, style::ETextAlign::Start);
  EXPECT_FALSE(first(u"text-align:left", u"a")[0].needsAccurateEndPosition);
  EXPECT_FALSE(first(u"", u"a")[0].needsAccurateEndPosition);
  EXPECT_TRUE(first(u"direction:rtl", u"a")[0].needsAccurateEndPosition);
  EXPECT_TRUE(first(u"text-align:end", u"a")[0].needsAccurateEndPosition);
  EXPECT_TRUE(first(u"text-align:center", u"a")[0].needsAccurateEndPosition);
  // Ideographs have opportunities on both sides (text-justify: auto), inter-word only spaces.
  EXPECT_EQ(first(u"", u"日本", 1000)[0].expansionOpportunityCount, 2u);
  EXPECT_EQ(first(u"text-justify:inter-word", u"日本 a", 1000)[0].expansionOpportunityCount, 1u);
}

TEST(LineBreaking, BidiTrailingSpaces) {
  {
    // UAX #9 L1: preserved spaces at the end of a line have the paragraph's level.
    Fixture f(block(u"white-space:pre-wrap;direction:rtl", u"abc   def"));
    const auto d = f.data("t");
    const auto lines = breakLines(f.node("t"), positionIn(*d, 3) + 1);
    ASSERT_OR_RETURN((lines.size()) == (2u));
    EXPECT_EQ(lines[0].results[0].bidiLevel, 2);
    EXPECT_EQ(lines[0].results[1].bidiLevel, 1);
    EXPECT_TRUE(lines[0].results[1].hasOnlyTrailingSpaces);
  }
  {
    // In a run at another level all the way to its end: split off.
    Fixture f(block(u"white-space:pre-wrap", u"אב   "));
    const auto lines = breakLines(f.node("t"), 1000);
    ASSERT_OR_RETURN((lines.size()) == (1u));
    ASSERT_OR_RETURN((lines[0].results.size()) >= (2u));
    EXPECT_EQ(lines[0].results.back().bidiLevel, 0);
  }
}

TEST(LineBreaking, TextCombine) {
  {
    // Spaces at the ends of combined text go, as measured.
    Fixture f(block(u"writing-mode:vertical-rl;text-combine-upright:all", u"abc <span>12</span> def"));
    const auto d = f.data("t");
    EXPECT_EQ(utf8(d->textContent.view()), "abc12def");
    const dom::Node& first = *firstTextOf(f, "t");
    const auto range = d->offsetMapping->textContentRange(*first.layoutObject());
    EXPECT_EQ(range.second - range.first, 3u);
    EXPECT_EQ(d->offsetMapping->textContentOffset(first, 4), 3u);
  }
  Fixture f(block(u"writing-mode:vertical-rl", u"<span style=\"text-combine-upright:all\">123</span>a"));
  const auto lines = breakLines(f.node("t"), 1000);
  ASSERT_OR_RETURN((lines.size()) == (1u));
  EXPECT_TRUE(lines[0].hasTextCombine);
  for (const InlineItemResult& r : lines[0].results) {
    if (!r.isTextCombine) continue;
    EXPECT_EQ(r.inlineSize, LayoutUnit(16));  // an em, whatever the digits
  }
  // Only spaces: no text, the box still takes its em (as measured); empty text has no box.
  Fixture spaces(block(u"writing-mode:vertical-rl", u"a<span style=\"text-combine-upright:all\">  </span>b"));
  const auto spaceData = spaces.data("t");
  EXPECT_EQ(utf8(spaceData->textContent.view()), "ab");
  const auto spaceLines = breakLines(spaces.node("t"), 1000);
  ASSERT_OR_RETURN((spaceLines.size()) == (1u));
  EXPECT_TRUE(spaceLines[0].hasTextCombine);
  Fixture emptySpan(block(u"writing-mode:vertical-rl", u"a<span style=\"text-combine-upright:all\"></span>b"));
  const LayoutUnit withoutBox = breakLines(emptySpan.node("t"), 1000)[0].width;
  EXPECT_EQ(spaceLines[0].width, withoutBox + LayoutUnit(16));
  Fixture alone(block(u"writing-mode:vertical-rl", u"<span style=\"text-combine-upright:all\"> </span>"));
  EXPECT_FALSE(alone.data("t")->isEmptyInline);
}

// --- text-wrap -------------------------------------------------------------------------------------------------------

TEST(TextWrap, BalanceKeepsTheLinesAndNarrowsThem) {
  const std::u16string text = u"aaa bbb ccc ddd eee fff ggg hhh iii jjj kkk lll mmm nnn ooo ppp";
  Fixture a(block(u"", text)), b(block(u"text-wrap:balance", text));
  const float width = positionIn(*a.data("t"), 39);
  const auto autoLines = breakLines(a.node("t"), width), balanced = breakLines(b.node("t"), width);
  EXPECT_EQ(balanced.size(), autoLines.size());
  ASSERT_OR_RETURN((balanced.size()) >= (2u));
  LayoutUnit widestAuto, widest, narrowest = LayoutUnit::max();
  for (const LineInfo& line : autoLines) widestAuto = gfx::layoutMax(widestAuto, line.width);
  for (const LineInfo& line : balanced) {
    widest = gfx::layoutMax(widest, line.width);
    narrowest = gfx::layoutMin(narrowest, line.width);
  }
  EXPECT_LE(widest, widestAuto);
  // Close to the same width: one word apart at most.
  EXPECT_LE((widest - narrowest).toFloat(), positionIn(*a.data("t"), 8));
  // The available width stays what it is, for alignment.
  EXPECT_NEAR(balanced[0].availableWidth.toFloat(), width, 0.05);
}

// With preserved spaces (as measured): the breaks do not fall before the spaces, and those at the very end of the text
// stay out of the balanced last line.
TEST(TextWrap, BalanceWithPreservedSpaces) {
  const std::u16string text = u"aaa bbb ccc ddd eee fff ggg hhh  ";
  Fixture f(block(u"white-space:pre-wrap;text-wrap:balance", text));
  const float all = positionIn(*f.data("t"), 33);
  const auto lines = breakLines(f.node("t"), all * 0.6f);
  ASSERT_OR_RETURN((lines.size()) == (2u));
  EXPECT_NEAR(lines[0].startOffset, 0u, 0);
  EXPECT_GT(lines[0].results.size(), 1u);
  EXPECT_TRUE(lines[0].results[1].hasOnlyTrailingSpaces);
  const auto& last = lines[1].results;
  ASSERT_OR_RETURN((last.size()) == (2u));
  EXPECT_EQ(last[0].endOffset, 31u);
  EXPECT_TRUE(last[1].hasOnlyTrailingSpaces);
  EXPECT_EQ(last[1].endOffset, 33u);
}

TEST(TextWrap, PrettyAvoidsAShortLastLine) {
  const std::u16string text = u"aaaaaa bbbbbb cccccc dddddd eeeeee ffffff g";
  Fixture a(block(u"", text)), p(block(u"text-wrap:pretty", text));
  const float width = positionIn(*a.data("t"), 41);
  EXPECT_EQ(a.lines("t", width), "aaaaaa bbbbbb cccccc dddddd eeeeee ffffff|g");
  const std::string pretty = p.lines("t", width);
  EXPECT_NE(pretty, "aaaaaa bbbbbb cccccc dddddd eeeeee ffffff|g");
  EXPECT_NE(pretty.find('|'), std::string::npos);
  EXPECT_NE(pretty.substr(pretty.rfind('|') + 1), "g");
  // Nothing to improve: as auto.
  Fixture q(block(u"text-wrap:pretty", u"aaaa bbbb cccc dddd"));
  Fixture r(block(u"", u"aaaa bbbb cccc dddd"));
  const float w = positionIn(*q.data("t"), 9) + 1;
  EXPECT_EQ(q.lines("t", w), r.lines("t", w));
  // text-wrap: stable is auto.
  Fixture s(block(u"text-wrap:stable", text));
  EXPECT_EQ(s.lines("t", width), "aaaaaa bbbbbb cccccc dddddd eeeeee ffffff|g");
}

// --- Min- and max-content --------------------------------------------------------------------------------------------

namespace {
MinMaxSizes intrinsic(Fixture& f, const char* id = "t") {
  const ConstraintSpace space = spaceFor(800);
  return f.node(id).computeMinMaxSizes(WritingMode::HorizontalTb, space, MinMaxSizesType::Content).sizes;
}
}  // namespace

TEST(IntrinsicSizes, Text) {
  Fixture f(block(u"", u"aaaa bb"));
  const auto d = f.data("t");
  const MinMaxSizes s = intrinsic(f);
  EXPECT_NEAR(s.minSize.toFloat(), positionIn(*d, 4), 0.05);
  EXPECT_NEAR(s.maxSize.toFloat(), positionIn(*d, 7), 0.05);
  Fixture n(block(u"white-space:nowrap", u"aaaa bb"));
  EXPECT_EQ(intrinsic(n).minSize, intrinsic(n).maxSize);
  Fixture pre(block(u"white-space:pre", u"aaaa\nbb\n"));
  EXPECT_NEAR(intrinsic(pre).maxSize.toFloat(), positionIn(*pre.data("t"), 4), 0.05);
  // Trailing spaces hang in min-content.
  Fixture wrap(block(u"white-space:pre-wrap", u"aaaa   "));
  EXPECT_NEAR(intrinsic(wrap).minSize.toFloat(), positionIn(*wrap.data("t"), 4), 0.05);
  EXPECT_NEAR(intrinsic(wrap).maxSize.toFloat(), positionIn(*wrap.data("t"), 7), 0.05);
  Fixture tab(block(u"white-space:pre-wrap;tab-size:8", u"a\tb"));
  EXPECT_NEAR(intrinsic(tab).minSize.toFloat(), positionIn(*tab.data("t"), 1), 0.05);
  Fixture empty(block(u"", u""));
  EXPECT_EQ(intrinsic(empty).maxSize, LayoutUnit());
  // A line of only a <wbr> has no results and the text goes on after it.
  Fixture wbr(block(u"", u"<wbr>aaaa"));
  EXPECT_NEAR(intrinsic(wbr).minSize.toFloat(), findItem(*wbr.data("t"), Type::Text)->positions->width(), 0.05);
}

// All as measured in Chrome 156.
TEST(IntrinsicSizes, TextIndentAndFirstWords) {
  // A negative indent leaves room in the first line, and max-content follows min-content up.
  Fixture negative(block(u"text-indent:-50px", u"aaaa bbbb"));
  const float aaaa = positionIn(*negative.data("t"), 4);
  const float whole = positionIn(*negative.data("t"), 9);
  const float bbbb = whole - positionIn(*negative.data("t"), 5);
  ASSERT_OR_RETURN(aaaa < 50 && aaaa + 5 + bbbb > 50 && whole - 50 < bbbb);
  EXPECT_NEAR(intrinsic(negative).minSize.toFloat(), bbbb, 0.05);
  EXPECT_EQ(intrinsic(negative).maxSize, intrinsic(negative).minSize);
  // All of it fits at the indent: no width at all.
  Fixture far(block(u"text-indent:-1000px", u"aaaa bbbb"));
  EXPECT_EQ(intrinsic(far).minSize, LayoutUnit());
  EXPECT_EQ(intrinsic(far).maxSize, LayoutUnit());
  // A positive indent counts for the first word only.
  Fixture positive(block(u"text-indent:10px", u"aaaa bbbb cc"));
  const float bbbbPositive = positionIn(*positive.data("t"), 9) - positionIn(*positive.data("t"), 5);
  const float aaaaPositive = 10 + positionIn(*positive.data("t"), 4);
  EXPECT_NEAR(intrinsic(positive).minSize.toFloat(), std::max(aaaaPositive, bbbbPositive), 0.05);
  // Text after another item on the line: the first word only adds to it.
  Fixture after(block(u"", u"<b>aaa</b>bbb cc dddddddddd ee"));
  const auto afterData = after.data("t");
  const InlineItem& rest = *findItem(*afterData, Type::Text, 1);
  const float longest = rest.positions->position(20) - rest.positions->position(10);
  EXPECT_NEAR(intrinsic(after).minSize.toFloat(), longest, 0.05);
  // A hyphen at the end of the text: in min-content, which max-content then follows; not otherwise in max-content.
  Fixture hyphen(block(u"", u"aaa&shy;"));
  EXPECT_GT(intrinsic(hyphen).minSize.toFloat(), positionIn(*hyphen.data("t"), 3) + 1);
  EXPECT_EQ(intrinsic(hyphen).maxSize, intrinsic(hyphen).minSize);
  Fixture hyphenTwo(block(u"", u"aaa bbb&shy;"));
  EXPECT_NEAR(intrinsic(hyphenTwo).maxSize.toFloat(), positionIn(*hyphenTwo.data("t"), 7), 0.05);
  EXPECT_GT(intrinsic(hyphenTwo).minSize.toFloat(),
            positionIn(*hyphenTwo.data("t"), 7) - positionIn(*hyphenTwo.data("t"), 4) + 1);
}

// CSS Text 3 §5.5: `anywhere` counts for min-content, `break-word` does not.
TEST(IntrinsicSizes, OverflowWrap) {
  Fixture normal(block(u"", u"aaaa"));
  const float word = positionIn(*normal.data("t"), 4), letter = positionIn(*normal.data("t"), 1);
  Fixture anywhere(block(u"overflow-wrap:anywhere", u"aaaa"));
  EXPECT_NEAR(intrinsic(anywhere).minSize.toFloat(), letter, 0.05);
  EXPECT_NEAR(intrinsic(anywhere).maxSize.toFloat(), word, 0.05);
  Fixture breakWord(block(u"overflow-wrap:break-word", u"aaaa"));
  EXPECT_NEAR(intrinsic(breakWord).minSize.toFloat(), word, 0.05);
  Fixture wordBreak(block(u"word-break:break-word", u"aaaa"));
  EXPECT_NEAR(intrinsic(wordBreak).minSize.toFloat(), letter, 0.05);
  Fixture breakAll(block(u"word-break:break-all", u"aaaa"));
  EXPECT_NEAR(intrinsic(breakAll).minSize.toFloat(), letter, 0.05);
  Fixture lineBreak(block(u"line-break:anywhere", u"aaaa"));
  EXPECT_NEAR(intrinsic(lineBreak).minSize.toFloat(), letter, 0.05);
}

// The piece after the last break counts with its own width (Blink's kNoResultIfOverflow must not make up a width when
// nothing lays the line out again).
TEST(IntrinsicSizes, OverflowWrapLastPiece) {
  Fixture sizes(block(u"", u"iW"));
  const float i = positionIn(*sizes.data("t"), 1), w = positionIn(*sizes.data("t"), 2) - i;
  ASSERT_OR_RETURN(w > i + 1);
  for (const char16_t* style : {u"overflow-wrap:anywhere", u"word-break:break-word"}) {
    const std::u16string s = style;
    struct {
      const char16_t* content;
      float expected;
    } const cases[] = {
        {u"W", w},
        {u"iiW", w},
        {u"a W", w},
        {u"<span>i</span>W", w},
        {u"<span style=\"padding:0 5px\">iW</span>", w + 5},
        {u"<span style=\"padding:0 5px\">iW Wi</span>", w + 5},
    };
    for (const auto& c : cases) {
      Fixture f(block(s, c.content));
      EXPECT_NEAR(intrinsic(f).minSize.toFloat(), c.expected, 0.05) << f.data("t")->textContent.toUtf8();
    }
  }
}

// After text that overflows and cannot break, text that breaks anywhere gives its first character to this line.
TEST(LineBreaking, BreakWordAfterOverflowingText) {
  Fixture f(page(u"<div id=t><span style=white-space:nowrap>overflowing text</span>"
                 u"<b style=overflow-wrap:break-word>well-known donta lazy </b></div>"));
  const InlineNode node = f.node("t");
  const float wide = breakLines(node, 100000)[0].width.toFloat();
  const std::vector<LineInfo> lines = breakLines(node, 20);
  ASSERT_OR_RETURN(lines.size() > 1);
  float position = 0;
  for (const InlineItemResult& r : lines[0].results) {
    if (r.item->type == Type::Text && r.startOffset == 16) {
      EXPECT_EQ(r.endOffset, 17u);
      ASSERT_OR_RETURN(r.shape.result != nullptr);
      EXPECT_GT(position, 20);  // it comes after the overflowing text, not at where a made-up width says
    }
    position += r.inlineSize.toFloat();
  }
  EXPECT_LT(lines[0].width.toFloat(), wide);
}

// CSS 2.1 §10.3.5 and Blink's ComputeContentSize: floats add up next to a line, `clear` starts a new row.
TEST(IntrinsicSizes, FloatsAndAtomics) {
  Fixture text(block(u"", u"abcd"));
  const float abcd = positionIn(*text.data("t"), 4);
  Fixture f(block(u"", u"ab<span style=\"float:left;width:100px;height:1px\"></span>cd"));
  EXPECT_NEAR(intrinsic(f).maxSize.toFloat(), 100 + abcd, 0.1);
  EXPECT_NEAR(intrinsic(f).minSize.toFloat(), 100, 0.1);
  Fixture both(block(u"",
                     u"<span style=\"float:left;width:100px;height:1px\"></span><span style=\"float:right;width:50px;height:1px\"></span>abcd"));
  EXPECT_NEAR(intrinsic(both).maxSize.toFloat(), 150 + abcd, 0.1);
  Fixture cleared(block(u"",
                        u"<span style=\"float:left;width:100px;height:1px\"></span><span style=\"float:left;clear:left;width:50px;height:1px\"></span>abcd"));
  EXPECT_NEAR(intrinsic(cleared).maxSize.toFloat(), std::max(100.f, 50 + abcd), 0.1);
  Fixture atomic(block(u"", u"<img width=30 height=5 style=\"margin:0 5px\"><img width=20 height=5>"));
  EXPECT_EQ(intrinsic(atomic).minSize, LayoutUnit(40));
  EXPECT_EQ(intrinsic(atomic).maxSize, LayoutUnit(60));
  Fixture indent(block(u"text-indent:-1000px", u"abcd"));
  EXPECT_LE(intrinsic(indent).minSize, intrinsic(indent).maxSize);
}

// --- Against Chrome --------------------------------------------------------------------------------------------------

namespace {

bool hasProbeFont(dom::Element& body, const char* family = "Helvetica") {
  const LayoutObject* o = body.layoutObject();
  if (!o || o->style().fontList().fonts().empty()) return false;
  const fonts::Font& font = o->style().fontList().primaryFont();
  return font.data().styleInfo().family.toUtf8().find(family) != std::string::npos;
}

std::string nodeKey(const dom::Node& text, const dom::Node& body) {
  // The path of the layout JSON below <body>, and the index of the Text node among the children of its parent.
  std::string path;
  for (const dom::Node* n = text.parentNode(); n && n != &body; n = n->parentNode()) {
    const auto& e = static_cast<const dom::Element&>(*n);
    const std::string tag = e.localName().toUtf8();
    int index = 1;
    for (const dom::Node* s = n->previousSibling(); s; s = s->previousSibling())
      if (s->isElementNode() && static_cast<const dom::Element&>(*s).localName() == e.localName()) ++index;
    path = "/" + tag + "[" + std::to_string(index) + "]" + path;
  }
  int child = 0;
  for (const dom::Node* s = text.previousSibling(); s; s = s->previousSibling()) ++child;
  return path + "#" + std::to_string(child);
}

// What the lines of one block say about their Text nodes: "start-end ..." per node, in the terms of the layout JSON
// (ARCHITECTURE.md §14.2), so without the line-box code.
void collectOffsets(InlineNode node, const InlineItemsData& d, float width, const dom::Node& body,
                    std::map<std::string, std::string>& out) {
  for (const LineInfo& line : breakLines(node, width)) {
    for (const InlineItemResult& r : line.results) {
      if ((r.item->type != Type::Text && r.item->type != Type::Control) || r.endOffset <= r.startOffset) continue;
      const LayoutObject& object = *r.item->object;
      if (!object.node() || !object.node()->isTextNode()) continue;
      std::string& entry = out[nodeKey(*object.node(), body)];
      for (const auto& piece : d.offsetMapping->textBoxPieces(object, r.startOffset, r.endOffset)) {
        if (!entry.empty()) entry += ' ';
        entry += std::to_string(piece.domStart) + "-" + std::to_string(piece.domEnd);
      }
    }
  }
}

// Replays every top-level block of the page, whose width its style says, and counts Text nodes different from Chrome's.
size_t replayAgainstChrome(const std::string& html, const JsonValue& expected, size_t& total,
                           const char* family = "Helvetica") {
  Fixture f(utf8ToUtf16(html));
  dom::Element& body = *f.doc->body();
  if (!hasProbeFont(body, family)) {
    total = 0;
    return 0;
  }
  std::map<std::string, std::string> ours;
  for (dom::Node* n = body.firstChild(); n; n = n->nextSibling()) {
    if (!n->isElementNode() || !n->layoutObject() || !n->layoutObject()->isBox()) continue;
    auto& box = static_cast<LayoutBox&>(*n->layoutObject());
    if (!box.firstChild()) continue;
    InlineNode node(&box);
    std::map<std::string, std::string> offsets;
    const auto d = node.itemsData();
    collectOffsets(node, *d, box.style().width().value(), body, offsets);
    ours.insert(offsets.begin(), offsets.end());
  }
  // Chrome's boxes come in visual order, what the line breaker says in logical order: bidi reordering is no matter here.
  const auto sorted = [](const std::string& pieces) {
    std::vector<std::pair<int, std::string>> list;
    std::stringstream stream(pieces);
    for (std::string piece; stream >> piece;) list.emplace_back(std::stoi(piece), piece);
    std::sort(list.begin(), list.end());
    std::string out;
    for (const auto& [start, piece] : list) out += piece + " ";
    return out;
  };
  size_t different = 0;
  std::set<std::string> seen;
  for (const auto& [key, value] : expected.asObject()) {
    ++total;
    seen.insert(key);
    const auto it = ours.find(key);
    if (it == ours.end() || sorted(it->second) != sorted(value.asString(""))) {
      ++different;
      if (different < 6) printf("  %s: chrome %s, ours %s\n", key.c_str(), value.asString("").c_str(), it == ours.end()
                                ? "-" : it->second.c_str());
    }
  }
  for (const auto& [key, value] : ours) {
    if (!seen.count(key)) {
      ++total;
      ++different;
      if (different < 6) printf("  %s: chrome -, ours %s\n", key.c_str(), value.c_str());
    }
  }
  return different;
}

}  // namespace

// Mixed white-space values around inline boxes at many widths: 2225 Text nodes, as Chrome breaks them.
TEST(ChromeProbes, WhiteSpaceAcrossBoxes) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("white-space.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  size_t total = 0;
  const size_t different = replayAgainstChrome(readProbe("white-space.html"), *expected, total);
  if (!total) return;  // another font for Helvetica here: the probes do not apply
  EXPECT_GT(total, 2000u);
  EXPECT_EQ(different, 0u);
}

// What can end a line, at the widths where it shows: U+3000 with collapsible and preserved spaces, soft hyphens, <wbr>,
// tabs, atomic inlines, box edges, preserved spaces with text-wrap, and random texts of all of those and of word-break,
// overflow-wrap, indents and spacing, in a font with CJK both engines read. What is left: a collapsible space and then
// U+3000 at the start of an item when the item ends with them or a width falls inside the run, and `pretty` keeping
// preserved spaces at the very end in the result of the last line.
TEST(ChromeProbes, LineEnds) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("line-ends.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  size_t total = 0;
  const size_t different = replayAgainstChrome(readProbe("line-ends.html"), *expected, total, "Hiragino");
  if (!total) return;  // no such font here: the probe does not apply
  EXPECT_GT(total, 4000u);
  EXPECT_LE(different, 14u);
}

// text-wrap at 63 widths on 5 texts: auto, pretty and balance give Chrome's lines.
TEST(ChromeProbes, TextWrap) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("text-wrap.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  const std::string html = readProbe("text-wrap.html");
  for (const char* mode : {"auto", "pretty", "balance"}) {
    std::string page = html;
    const std::string from = "text-wrap:auto";
    page.replace(page.find(from), from.size(), std::string("text-wrap:") + mode);
    size_t total = 0;
    const size_t different = replayAgainstChrome(page, (*expected)[mode], total);
    if (!total) return;
    EXPECT_EQ(total, 315u);
    EXPECT_EQ(different, 0u) << mode;
  }
}

// min- or max-content (the class of a top-level element says which) against Chrome's box widths.
size_t intrinsicAgainstChrome(const std::string& html, const JsonValue& expected, size_t& total) {
  Fixture f(utf8ToUtf16(html));
  if (!hasProbeFont(*f.doc->body())) return 0;
  size_t different = 0;
  const ConstraintSpace space = spaceFor(800);
  for (const auto& [id, width] : expected.asObject()) {
    dom::Element* e = f.doc->getElementById(AtomicString(id.c_str()));
    if (!e || !e->layoutObject() || !e->layoutObject()->isBox()) continue;
    auto& box = static_cast<LayoutBox&>(*e->layoutObject());
    const std::string className = e->getAttribute(AtomicString("class")).string().toUtf8();
    const bool isMin = className.rfind("mi", 0) == 0;
    if (!isMin && className.rfind("ma", 0) != 0) continue;
    // A block child: not a formatting context of inlines.
    if (!box.firstChild() || !box.firstChild()->isInlineLevel()) continue;
    ++total;
    const MinMaxSizes sizes =
        InlineNode(&box).computeMinMaxSizes(WritingMode::HorizontalTb, space, MinMaxSizesType::Content).sizes;
    const float ours = (isMin ? sizes.minSize : sizes.maxSize).toFloat();
    if (std::abs(ours - width.asNumber(0)) > 0.05) {
      ++different;
      printf("  %s: chrome %f, ours %f\n", id.c_str(), width.asNumber(0), ours);
    }
  }
  return different;
}

// min- and max-content against Chrome's box widths. What is left: Han widths (PingFang, fonts-database).
TEST(ChromeProbes, IntrinsicSizes) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("min-max.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  size_t total = 0;
  const size_t different = intrinsicAgainstChrome(readProbe("min-max.html"), *expected, total);
  if (!total) return;
  EXPECT_GT(total, 40u);
  EXPECT_LE(different, 2u);
}

// CSS Text 3 §5.5: min-content with `overflow-wrap: anywhere` and `word-break: break-word`, in glyphs of unequal widths,
// so that the piece after the last break counts with its own width; and how the lines of words in an inline box end up
// with its edges, at the start and at the end of the box. What is left: the end edges of `box-decoration-break: clone`.
TEST(ChromeProbes, OverflowWrapMinContent) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("overflow-wrap.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  size_t total = 0;
  const size_t different = intrinsicAgainstChrome(readProbe("overflow-wrap.html"), *expected, total);
  if (!total) return;  // another font for Helvetica here: the probe does not apply
  EXPECT_GT(total, 200u);
  EXPECT_LE(different, 2u);
}

// A text that wraps anywhere coming after one that overflows, in layout: it goes on that line, cut at its first
// opportunity, and text before it keeps its place.
TEST(ChromeProbes, OverflowWrapAfterOverflow) {
  std::string error;
  auto expected = JsonValue::parse(readProbe("overflow-wrap-lines.expected.json"), &error);
  ASSERT_OR_RETURN(expected.has_value());
  size_t total = 0;
  const size_t different = replayAgainstChrome(readProbe("overflow-wrap-lines.html"), *expected, total);
  if (!total) return;
  EXPECT_GT(total, 400u);
  EXPECT_EQ(different, 0u);
}

// --- Untrusted input -------------------------------------------------------------------------------------------------

namespace {

// Everything the line breaker promises whatever it gets: lines in order, offsets in the text, sizes that are numbers.
void checkInvariants(InlineNode node, float width, Mode mode) {
  const auto d = node.itemsData();
  const uint32_t length = static_cast<uint32_t>(d->textContent.length());
  uint32_t last = 0;
  for (const LineInfo& line : breakLines(node, width, mode)) {
    EXPECT_GE(line.endOffset, line.startOffset);
    EXPECT_GE(line.startOffset, last);
    EXPECT_LE(line.endOffset, length);
    last = line.startOffset;
    for (const InlineItemResult& r : line.results) {
      ASSERT_OR_RETURN(r.item != nullptr);
      EXPECT_LE(r.startOffset, r.endOffset);
      EXPECT_LE(r.endOffset, length);
      EXPECT_FALSE(r.item->isGeneratedBreak);
      // No result that only said "does not fit" stays on a line (kNoResultIfOverflow).
      if (mode == Mode::Content && r.item->type == Type::Text && r.endOffset > r.startOffset) {
        EXPECT_TRUE(r.shape.result != nullptr);
      }
      if (r.shape.result) {
        EXPECT_LE(r.shape.startGlyph, r.shape.endGlyph);
        EXPECT_LE(r.shape.endGlyph, r.shape.result->glyphs.size());
        EXPECT_TRUE(std::isfinite(r.shape.width));
      }
    }
  }
}

int exercisedBlocks = 0;

void exerciseAll(Fixture& f, dom::Element& root) {
  std::vector<LayoutBox*> blocks;
  std::vector<dom::Node*> stack{&root};
  while (!stack.empty()) {
    dom::Node* n = stack.back();
    stack.pop_back();
    for (dom::Node* c = n->firstChild(); c; c = c->nextSibling()) stack.push_back(c);
    LayoutObject* o = n->layoutObject();
    if (o && o->isBox() && !o->isReplaced() && o->firstChild() &&
        static_cast<LayoutBox*>(o)->isBlockContainer()) blocks.push_back(static_cast<LayoutBox*>(o));
  }
  (void)f;
  for (LayoutBox* box : blocks) {
    const LayoutObject* child = box->firstChild();
    if (child->isBox() && !child->isInlineLevel() && !child->isFloating() && !child->isOutOfFlowPositioned()) continue;
    ++exercisedBlocks;
    InlineNode node(box);
    for (float width : {0.f, 1.f, 37.5f, 300.f, 1e7f}) {
      checkInvariants(node, width, Mode::Content);
      EXPECT_EQ(describe(breakLines(node, width), *node.itemsData()),
                describe(breakLinesOneByOne(node, width), *node.itemsData()));
    }
    checkInvariants(node, 0, Mode::MinContent);
    checkInvariants(node, LayoutUnit::max().toFloat(), Mode::MaxContent);
    const ConstraintSpace space = spaceFor(100);
    const MinMaxSizes sizes = node.computeMinMaxSizes(WritingMode::HorizontalTb, space, MinMaxSizesType::Content).sizes;
    EXPECT_LE(sizes.minSize, sizes.maxSize);
    const OffsetMapping& mapping = *node.itemsData()->offsetMapping;
    for (const auto& unit : mapping.units()) {
      EXPECT_LE(unit.contentStart, unit.contentEnd);
      EXPECT_LE(unit.domStart, unit.domEnd);
    }
    for (uint32_t o = 0; o <= node.itemsData()->textContent.length() + 2; o += 3) (void)mapping.domPosition(o, o & 1);
  }
}

}  // namespace

// --- Work that must not grow with lines x objects ---------------------------------------------------------------------

namespace {

template <typename Fn>
double millisecondsOf(Fn&& fn) {
  const auto start = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

std::u16string repeated(const std::u16string& s, int n) {
  std::u16string out;
  out.reserve(s.size() * n);
  for (int i = 0; i < n; ++i) out += s;
  return out;
}

// Each of these took seconds to minutes when it was quadratic and takes milliseconds now: the bound has room for a busy
// machine, and still fails a quadratic walk at this size.
constexpr double kScalingBoundMs = 3000;
constexpr int kScalingCount = 30000;

}  // namespace

TEST(InlineScaling, LinesDoNotValidateTheItemsAgain) {
  Fixture br(block(u"", repeated(u"a<br>", kScalingCount)));
  InlineNode node = br.node("t");
  node.itemsData();
  std::vector<LineInfo> lines;
  EXPECT_LT(millisecondsOf([&] { lines = breakLines(node, 100); }), kScalingBoundMs);
  EXPECT_EQ(lines.size(), static_cast<size_t>(kScalingCount));
  // The same with a new breaker per line, on one node.
  EXPECT_LT(millisecondsOf([&] { lines = breakLinesOneByOne(node, 100); }), kScalingBoundMs);
  EXPECT_EQ(lines.size(), static_cast<size_t>(kScalingCount));
  // ...and inside the node: a new one validates, once.
  const RefPtr<const InlineItemsData> data = br.data("t");
  EXPECT_EQ(data.get(), br.data("t").get());
}

TEST(InlineScaling, OneWordInManyItems) {
  Fixture f(block(u"width:100px", repeated(u"<span>word</span>", kScalingCount)));
  InlineNode node = f.node("t");
  double built = millisecondsOf([&] { node.itemsData(); });
  EXPECT_LT(built, kScalingBoundMs);
  EXPECT_LT(millisecondsOf([&] { breakLines(node, 100); }), kScalingBoundMs);
  EXPECT_LT(millisecondsOf([&] { breakLines(node, 100, Mode::MinContent); }), kScalingBoundMs);
}

TEST(InlineScaling, CollapsedSpacesBetweenEmptyBoxes) {
  std::u16string markup = u"x" + repeated(u" <b></b>", kScalingCount);
  Fixture f(block(u"", markup));
  EXPECT_EQ(utf8(f.data("t")->textContent.view()), "x");
  EXPECT_LT(millisecondsOf([&] { InlineNode(&f.box("t")).prepareLayoutIfNeeded(); }), kScalingBoundMs);
}

TEST(InlineScaling, ManyLinesInOneItem) {
  const std::u16string words = repeated(u"word ", kScalingCount);
  for (const char16_t* style : {u"unicode-bidi:plaintext", u"overflow-wrap:anywhere", u"word-break:break-all"}) {
    Fixture f(block(style, words));
    InlineNode node = f.node("t");
    node.itemsData();
    std::vector<LineInfo> lines;
    EXPECT_LT(millisecondsOf([&] { lines = breakLines(node, 50); }), kScalingBoundMs);
    EXPECT_GT(lines.size(), 1000u);
  }
  // One long word that wraps anywhere: no line may look for an opportunity to the end of the text.
  Fixture anywhere(block(u"overflow-wrap:anywhere", repeated(u"word", kScalingCount)));
  InlineNode node = anywhere.node("t");
  node.itemsData();
  EXPECT_LT(millisecondsOf([&] { breakLines(node, 50); }), kScalingBoundMs);
  // box-decoration-break: clone looks for the boxes open at each line.
  Fixture clone(block(u"", u"<span style=\"box-decoration-break:clone;padding:1px\">" + words + u"</span>"));
  InlineNode cloneNode = clone.node("t");
  cloneNode.itemsData();
  EXPECT_LT(millisecondsOf([&] { breakLines(cloneNode, 50); }), kScalingBoundMs);
}

TEST(UntrustedInput, DeepNesting) {
  std::u16string content;
  for (int i = 0; i < 400; ++i) content += u"<span>";
  content += u"text";
  Fixture f(block(u"", content));
  const auto d = f.data("t");
  EXPECT_EQ(utf8(d->textContent.view()), "text");
  EXPECT_EQ(f.lines("t", 1000), "text");
  // Bidi isolates deeper than UAX #9's limit of 125 levels: fall back, and no crash.
  std::u16string isolates;
  for (int i = 0; i < 300; ++i) isolates += i & 1
      ? u"<span dir=rtl style=\"unicode-bidi:isolate\">" : u"<span dir=ltr style=\"unicode-bidi:embed\">";
  isolates += u"aא";
  Fixture b(block(u"", isolates));
  checkInvariants(b.node("t"), 10, Mode::Content);
}

TEST(UntrustedInput, HostileCharacters) {
  const std::u16string texts[] = {
      std::u16string(u"\xD800"),                       // lone surrogates
      std::u16string(u"a\xDC00" u"b\xD800"),
      u"́́́",                           // marks with no base
      u"‍‍‌​⁠﻿",         // format characters only
      u"‮‭abc⁦⁧⁩‬",      // bidi controls in the text
      u"\U0001F468‍\U0001F469‍\U0001F467\U0001F3FD",  // emoji sequences
      u"กำ่ ក្រ",        // complex scripts without a shaper for them here
      u"￼�￿",
      u"­­­",                           // only soft hyphens
      u"　　 　",
      std::u16string(5000, u'x'),
  };
  const std::u16string styles[] = {
      u"", u"white-space:pre-wrap", u"white-space:break-spaces", u"text-transform:uppercase",
          u"text-transform:capitalize",
      u"-webkit-text-security:disc", u"direction:rtl;unicode-bidi:plaintext",
          u"word-break:break-all;overflow-wrap:anywhere",
      u"text-wrap:balance", u"text-wrap:pretty", u"writing-mode:vertical-rl",
          u"hyphens:manual;hyphenate-character:'\xD800'",
  };
  for (const std::u16string& text : texts) {
    for (const std::u16string& style : styles) {
      std::u16string markup = page(u"<div id=t style=\"" + style + u"\"></div>");
      Fixture f(markup, false);
      static_cast<dom::Element*>(f.doc->getElementById(AtomicString("t")))->setTextContent(String(text),
          *std::make_unique<ExceptionState>());
      f.view->treeBuilder().rebuildAll(*f.doc);
      f.view->layout();
      exerciseAll(f, *f.doc->body());
    }
  }
}

TEST(UntrustedInput, HostileStyles) {
  const std::u16string styles[] = {
      u"letter-spacing:1e30px",  u"letter-spacing:-1e30px", u"word-spacing:1e30px", u"word-spacing:-1e30px",
      u"tab-size:0;white-space:pre", u"tab-size:1e30;white-space:pre", u"tab-size:-1;white-space:pre",
          u"tab-size:1e30px;white-space:pre",
      u"font-size:0", u"font-size:1e9px", u"font-size:1e-9px", u"text-indent:1e30px", u"text-indent:-1e30px",
          u"text-indent:1e30%",
      u"padding:0 1e30px", u"margin:0 -1e30px", u"border:1e30px solid", u"letter-spacing:calc(1e30px * 1e30)",
  };
  for (const std::u16string& style : styles) {
    Fixture f(page(u"<div id=t style=\"" + style + u"\">a\tb c<span style=\"" + style +
                   u"\">d e</span> \n<img width=5 height=5 style=\"" + style + u"\">f</div>"));
    exerciseAll(f, *f.doc->body());
  }
}

// Random documents out of small pieces, and every prefix of one: nothing here crashes or breaks an invariant.
TEST(UntrustedInput, Sweeps) {
  std::mt19937 random(0x1a2b3c);
  const std::u16string pieces[] = {
      u"aa", u"bb cc", u" ", u"  ", u"\n", u"\t", u"-", u"­", u"​", u"　", u"אב", u"اب", u"日本", u"\U0001F600",
      u"é", u"‍", u"‮", u"⁧", u"⁩", u"<br>", u"<wbr>", u"<b>", u"</b>", u"<span>", u"</span>", u"<bdi>", u"</bdi>",
      u"<bdo dir=rtl>", u"</bdo>", u"<img width=7 height=7>", u"<div>", u"</div>",
          u"<span style=\"display:inline-block\">",
      u"<span style=\"float:left;width:9px\">", u"<span style=\"position:absolute\">",
          u"<span style=\"white-space:nowrap\">",
      u"<span style=\"white-space:pre-wrap\">", u"<span style=\"white-space:break-spaces\">",
          u"<span style=\"white-space:pre\">",
      u"<span style=\"text-transform:uppercase\">ß", u"<span style=\"padding:0 4px;margin:0 -9px\">",
      u"<span style=\"font-size:30px\">", u"<span style=\"unicode-bidi:isolate-override;direction:rtl\">",
          u"<span style=\"unicode-bidi:plaintext\">",
      u"<span style=\"box-decoration-break:clone;padding:0 3px\">", u"<ruby>", u"<rt>", u"</ruby>", u"<table><tr><td>",
          u"</table>",
      u"<span style=\"display:contents\">", u"<span style=\"display:none\">", u"<select><option>o</select>", u"<li>",
          u"<q>",
      u"<span style=\"text-combine-upright:all\">12", u"<span style=\"-webkit-text-security:disc\">",
          u"<span style=\"letter-spacing:-30px\">",
      u"<span style=\"text-orientation:upright\">", u"<span style=\"direction:rtl\">", u"<span style=\"font-size:0\">",
          u"<input>",
  };
  const std::u16string pageStyles[] = {
      u"", u"#t::first-line{font-size:30px;text-transform:uppercase}", u"#t::first-letter{font-size:30px}",
          u"#t::first-letter{float:left}",
      u"#t::before{content:'b e f'}#t::after{content:counter(c)}", u"#t{display:list-item;list-style-position:inside}",
      u"#t{display:list-item;list-style:inside disclosure-closed;text-indent:-9px}",
          u"#t{text-overflow:ellipsis;overflow:hidden}",
  };
  const std::u16string blockStyles[] = {
      u"", u"text-wrap:balance", u"text-wrap:pretty", u"white-space:pre-wrap", u"overflow-wrap:anywhere",
          u"word-break:break-all",
      u"direction:rtl", u"unicode-bidi:plaintext", u"text-align:justify", u"text-indent:5px each-line",
          u"writing-mode:vertical-rl",
  };
  std::u16string keep;
  exercisedBlocks = 0;
  for (int round = 0; round < 500; ++round) {
    std::u16string content;
    const int count = 1 + static_cast<int>(random() % 20);
    for (int i = 0; i < count; ++i) content += pieces[random() % std::size(pieces)];
    if (round == 3) keep = content;
    Fixture f(u"<style>" + pageStyles[random() % std::size(pageStyles)] + u"</style>" +
              block(blockStyles[random() % std::size(blockStyles)], content));
    exerciseAll(f, *f.doc->body());
    if (web::testing::currentTestFailed()) {
      printf("failed with %s\n", String(content).toUtf8().c_str());
      return;
    }
  }
  EXPECT_GT(exercisedBlocks, 400);
  for (size_t cut = 0; cut < keep.size(); cut += 3) {
    Fixture f(block(u"", keep.substr(0, cut)));
    exerciseAll(f, *f.doc->body());
  }
}

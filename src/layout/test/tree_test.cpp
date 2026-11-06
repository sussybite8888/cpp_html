// Box tree construction (docs/design/layout.md §2-§3): tree dumps for markup and styles against expected trees, the
// incremental updates, the destruction invariant, and the counter, marker and quote texts against a table read back from
// Chrome (tests/probes/layout-tree). A dump line is one object: Box/Inline/Text/Replaced/Marker plus the tag, "#id",
// "::pseudo", "anon"; floats and out-of-flow boxes are marked; text is quoted.
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

#include "base/exception_state.h"
#include "base/json.h"
#include "css/values/css_value.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/counters/counter_style.h"
#include "layout/counters/counters.h"
#include "layout/foreign_layout.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

std::string pseudoName(const dom::PseudoKey& key) {
  using P = dom::PseudoId;
  std::string name;
  switch (key.id) {
    case P::Before: name = "::before"; break;
    case P::After: name = "::after"; break;
    case P::Marker: name = "::marker"; break;
    case P::FirstLetter: name = "::first-letter"; break;
    case P::Backdrop: name = "::backdrop"; break;
    case P::ScrollButton: name = "::scroll-button"; break;
    case P::ScrollMarkerGroup: name = "::scroll-marker-group"; break;
    case P::ScrollMarker: name = "::scroll-marker"; break;
    case P::Picker: name = "::picker"; break;
    case P::ViewTransition: name = "::view-transition"; break;
    case P::ViewTransitionGroup: name = "::view-transition-group"; break;
    case P::ViewTransitionImagePair: name = "::view-transition-image-pair"; break;
    case P::ViewTransitionOld: name = "::view-transition-old"; break;
    case P::ViewTransitionNew: name = "::view-transition-new"; break;
    default: name = "::?"; break;
  }
  if (!key.argument.isNull()) name += "(" + key.argument.string().toUtf8() + ")";
  return key.parent ? pseudoName(*key.parent) + name : name;
}

std::string describe(const LayoutObject& o) {
  std::string s;
  if (o.isText()) {
    s = o.node() && o.node()->isElementNode() ? "Br" : "Text";
    s += " \"" + static_cast<const LayoutText&>(o).text().toUtf8() + "\"";
    return s;
  }
  switch (o.kind()) {
    case LayoutObjectKind::Inline: s = "Inline"; break;
    case LayoutObjectKind::Replaced: s = "Replaced"; break;
    case LayoutObjectKind::ListMarker: s = "Marker"; break;
    case LayoutObjectKind::View: s = "View"; break;
    case LayoutObjectKind::Foreign: s = "Foreign"; break;
    default: s = "Box"; break;
  }
  if (o.isPseudoElement()) {
    s += " " + pseudoName(o.pseudoKey());
  } else if (!o.node()) {
    s += " anon";
  } else if (o.node()->isElementNode()) {
    const auto& e = static_cast<const dom::Element&>(*o.node());
    s += " " + e.localName().string().toUtf8();
    if (!e.idAttribute().isEmpty()) s += "#" + e.idAttribute().string().toUtf8();
  }
  if (o.isFloating()) s += " float";
  if (!o.isListMarker() && o.isOutOfFlowPositioned()) s += " oof";
  return s;
}

// Lines for the subtree under `root`, indented by depth, children only.
void dumpChildren(const LayoutObject& root, int depth, std::string& out) {
  for (const LayoutObject* c = root.firstChild(); c; c = c->nextSibling()) {
    out.append(size_t(depth) * 2, ' ');
    out += describe(*c);
    out += '\n';
    dumpChildren(*c, depth + 1, out);
  }
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;

  explicit Page(const std::u16string& markup, bool build = true) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(StringView(markup), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(800), LayoutUnit(600)});
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    if (build) view->treeBuilder().rebuildAll(*doc);
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  LayoutObject& obj(const char* id) { return *el(id).layoutObject(); }
  void update() {
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
  }
  // The dump of one element's box, or of <body> by default.
  std::string dump(const char* id = nullptr) {
    const LayoutObject* root = id ? el(id).layoutObject() : doc->body()->layoutObject();
    if (!root) return "(no box)\n";
    std::string out;
    dumpChildren(*root, 0, out);
    return out;
  }
  std::string dumpView() {
    std::string out;
    dumpChildren(*view, 0, out);
    return out;
  }
  // The text of the first text object under ::before or ::marker of `id`, all of them concatenated.
  std::string generated(const char* id, dom::PseudoId pseudo) {
    const LayoutObject* box = el(id).pseudoElementLayoutObject(dom::PseudoKey(pseudo));
    if (!box) return "(none)";
    std::string out;
    for (const LayoutObject* o = box->firstChild(); o; o = o->nextInPreOrder(box))
      if (o->isText()) out += static_cast<const LayoutText*>(o)->text().toUtf8();
    return out;
  }
  std::string marker(const char* id) { return generated(id, dom::PseudoId::Marker); }
  std::string before(const char* id) { return generated(id, dom::PseudoId::Before); }
};

std::shared_ptr<const style::ComputedStyle> styled(style::EDisplay display) {
  style::ComputedStyleBuilder b;
  b.setDisplay(display);
  return b.build();
}

void setText(dom::Element& e, const char16_t* text) {
  ExceptionState es;
  e.setTextContent(String(text), es);
}

}  // namespace

// --- display types and anonymous boxes --------------------------------------------------------------------------

TEST(LayoutTree, DisplayTypes) {
  Page p(u"<!doctype html><style>span{display:inline}.c{display:contents}.n{display:none}.ib{display:inline-block}</style>"
         u"<body><div id=a>x</div><span id=b>y</span><div class=n>hidden</div>"
         u"<div class=c><p id=d>z</p></div><img id=i><b class=ib>q</b>");
  // Mixed block and inline children: the inline runs get anonymous block wrappers.
  EXPECT_EQ(p.dump(),
            "Box div#a\n  Text \"x\"\n"
            "Box anon\n  Inline span#b\n    Text \"y\"\n"
            "Box p#d\n  Text \"z\"\n"
            "Box anon\n  Replaced img#i\n  Box b\n    Text \"q\"\n");
  EXPECT_TRUE(p.view->firstChild() && p.view->firstChild()->isDocumentElement());
  EXPECT_TRUE(p.obj("a").isBox() && !p.obj("a").isInlineLevel());
  EXPECT_TRUE(p.obj("b").isInline() && p.obj("b").isInlineLevel());
}

TEST(LayoutTree, ContentsBehavesAsNoneOnReplaced) {
  Page p(u"<!doctype html><style>.c{display:contents}</style><body><img class=c id=i><canvas class=c>f</canvas>"
         u"<select class=c></select><div class=c>x<span>y</span></div>");
  EXPECT_EQ(p.dump(), "Text \"x\"\nInline span\n  Text \"y\"\n");
}

TEST(LayoutTree, AnonymousBlocksAroundInlineRuns) {
  Page p(u"<!doctype html><style>.f{float:left}.a{position:absolute}</style><body>a<b>b</b><div>c</div><i>d</i> e<div>f</div>");
  EXPECT_EQ(p.dump(),
            "Box anon\n  Text \"a\"\n  Inline b\n    Text \"b\"\n"
            "Box div\n  Text \"c\"\n"
            "Box anon\n  Inline i\n    Text \"d\"\n  Text \" e\"\n"
            "Box div\n  Text \"f\"\n");
  auto& body = static_cast<LayoutBox&>(*p.doc->body()->layoutObject());
  EXPECT_FALSE(body.hasInlineChildren());
  EXPECT_TRUE(static_cast<LayoutBox*>(body.firstChild())->hasInlineChildren());
}

TEST(LayoutTree, FloatsAndOutOfFlowAreNeutral) {
  // CSS 2.1 §9.2.1.1: they do not force wrappers; between blocks they stay direct children, in a run of inlines they
  // go with it, alone with inlines the parent stays an inline formatting context.
  Page p(u"<!doctype html><style>.f{float:left}.a{position:absolute}</style><body>"
         u"<div id=one><div>b</div><div class=f>f</div><div class=a>a</div><div>c</div></div>"
         u"<div id=two><div class=f>f</div>t<div class=a>a</div></div>"
         u"<div id=three><div>b</div><div class=f>f</div>t<div class=a>a</div><div>c</div></div>");
  EXPECT_EQ(p.dump("one"), "Box div\n  Text \"b\"\nBox div float\n  Text \"f\"\nBox div oof\n  Text \"a\"\nBox div\n  Text \"c\"\n");
  EXPECT_EQ(p.dump("two"), "Box div float\n  Text \"f\"\nText \"t\"\nBox div oof\n  Text \"a\"\n");
  EXPECT_TRUE(static_cast<LayoutBox&>(p.obj("two")).hasInlineChildren());
  EXPECT_EQ(p.dump("three"),
            "Box div\n  Text \"b\"\n"
            "Box anon\n  Box div float\n    Text \"f\"\n  Text \"t\"\n  Box div oof\n    Text \"a\"\n"
            "Box div\n  Text \"c\"\n");
}

TEST(LayoutTree, BlockInInline) {
  // LayoutNG: the inline is not split; consecutive blocks share one anonymous block, an item of the inline context.
  Page p(u"<!doctype html><body><span id=s>a<div>b</div><p>c</p>d<div>e</div></span>");
  EXPECT_EQ(p.dump(),
            "Inline span#s\n  Text \"a\"\n"
            "  Box anon\n    Box div\n      Text \"b\"\n    Box p\n      Text \"c\"\n"
            "  Text \"d\"\n"
            "  Box anon\n    Box div\n      Text \"e\"\n");
  const LayoutObject* wrapper = p.obj("s").firstChild()->nextSibling();
  EXPECT_TRUE(wrapper->isBlockInInline());
  EXPECT_FALSE(wrapper->isInlineLevel());
  EXPECT_TRUE(static_cast<LayoutBox&>(*p.doc->body()->layoutObject()).hasInlineChildren());
}

TEST(LayoutTree, FlexAndGridItems) {
  // Flexbox 1 §4, Grid 2 §6: runs of text are anonymous items, white space between items is dropped, out-of-flow
  // children and blockified elements stay direct children. Chrome's snapshot of the same markup: abc d e "fg " h.
  Page p(u"<!doctype html><style>#f,#g{display:flex}#g{display:grid}.a{position:absolute}</style><body>"
         u"<div id=f>abc<span>d</span> <span>e</span>fg <!-- -->h</div>"
         u"<div id=g> <p>x</p> y <i class=a>z</i> w</div>");
  EXPECT_EQ(p.dump("f"),
            "Box anon\n  Text \"abc\"\nBox span\n  Text \"d\"\nBox span\n  Text \"e\"\nBox anon\n  Text \"fg \"\n  Text \"h\"\n");
  EXPECT_EQ(p.dump("g"), "Box p\n  Text \"x\"\nBox anon\n  Text \" y \"\nBox i oof\n  Text \"z\"\nBox anon\n  Text \" w\"\n");
}

TEST(LayoutTree, WhitespaceOnlyTextSuppression) {
  // Blink Text::TextLayoutObjectIsNeeded.
  Page p(u"<!doctype html><style>pre{white-space:pre}.pl{white-space:pre-line}.t{display:table}</style><body>\n"
         u"<div id=blocks>  <div>a</div>  <div>b</div>  </div>\n"
         u"<div id=inlines>  <b>a</b>  <b>b</b>  </div>\n"
         u"<div id=startofinline><span> <b>a</b></span></div>\n"
         u"<div id=afterbr><br> <b>a</b></div>\n"
         u"<div id=aftertext>a <!-- --> <b>c</b></div>\n"
         u"<div id=preserved class=pl>  <div>a</div>  </div>\n"
         u"<div id=tbl class=t> <div style=display:table-row> </div> </div>\n");
  EXPECT_EQ(p.dump("blocks"), "Box div\n  Text \"a\"\nBox div\n  Text \"b\"\n");
  EXPECT_EQ(p.dump("inlines"), "Inline b\n  Text \"a\"\nText \"  \"\nInline b\n  Text \"b\"\nText \"  \"\n");
  EXPECT_EQ(p.dump("startofinline"), "Inline span\n  Text \" \"\n  Inline b\n    Text \"a\"\n");
  EXPECT_EQ(p.dump("afterbr"), "Br \"\n\"\nInline b\n  Text \"a\"\n");
  EXPECT_EQ(p.dump("aftertext"), "Text \"a \"\nInline b\n  Text \"c\"\n");
  EXPECT_EQ(p.dump("preserved"), "Box anon\n  Text \"  \"\nBox div\n  Text \"a\"\nBox anon\n  Text \"  \"\n");
  EXPECT_EQ(p.dump("tbl"), "Box div\n");
}

TEST(LayoutTree, WbrIsABreakOpportunityObject) {
  Page p(u"<!doctype html><body>a<wbr>b");
  EXPECT_EQ(p.dump(), "Text \"a\"\nBr \"\xE2\x80\x8B\"\nText \"b\"\n");
}

TEST(LayoutTree, ReplacedKindsAndFallback) {
  Page p(u"<!doctype html><body><img id=i><canvas id=c>f</canvas><video id=v>f</video><iframe id=fr></iframe>"
         u"<embed id=e><object id=o>fallback</object><input id=im type=image><audio id=au controls></audio>");
  auto kind = [&](const char* id) { return static_cast<LayoutReplaced&>(p.obj(id)).replacedKind(); };
  using K = LayoutReplaced::ReplacedKind;
  EXPECT_EQ(int(kind("i")), int(K::Image));
  EXPECT_EQ(int(kind("c")), int(K::Canvas));
  EXPECT_EQ(int(kind("v")), int(K::Video));
  EXPECT_EQ(int(kind("fr")), int(K::IFrame));
  EXPECT_EQ(int(kind("e")), int(K::Embed));
  EXPECT_EQ(int(kind("im")), int(K::Image));
  EXPECT_EQ(int(kind("au")), int(K::Video));
  EXPECT_EQ(p.dump("c"), "");
  // HTML §4.8.7: an <object> without a resource shows its children.
  EXPECT_FALSE(p.obj("o").isReplaced());
  EXPECT_EQ(p.dump("o"), "Text \"fallback\"\n");
}

TEST(LayoutTree, ContentImageReplacesElement) {
  Page p(u"<!doctype html><style>#a{content:url(data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUQAOw==)}"
         u"#b{content:url(data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUQAOw==) \"x\"}</style><body><div id=a>x</div><div id=b>y</div>");
  EXPECT_TRUE(p.obj("a").isReplaced());
  EXPECT_FALSE(p.obj("b").isReplaced());  // Blink: only a lone image replaces the element
}

TEST(LayoutTree, TableAndRubyDoNotGetBlockWrappers) {
  // The fixups (table_fixup, ruby_fixup) are other packages'; the call sites run and leave text alone until they land.
  Page p(u"<!doctype html><style>.t{display:table}</style><body><div class=t id=t>a<div>b</div></div>"
         u"<ruby id=r>a<rt>b</rt></ruby><span id=s><td>c</td></span>");
  EXPECT_EQ(p.dump("t"), "Text \"a\"\nBox div\n  Text \"b\"\n");
  p.view->layout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

// --- pseudo-elements --------------------------------------------------------------------------------------------

TEST(LayoutTree, BeforeAfterFromContent) {
  Page p(u"<!doctype html><style>#a::before{content:'x' 'y'}#a::after{content:'z';display:block}"
         u"#b::before{content:none}#c::before{content:normal}#d::before{content:''}#e::before{content:'k';display:none}"
         u"#f::before{content:'m';display:contents}#g{display:contents}#g::before{content:'n'}#g::after{content:'o'}"
         u"</style><body><div id=a>t</div><div id=b>t</div><div id=c>t</div><div id=d>t</div><div id=e>t</div><div id=f>t</div>"
         u"<div id=host><div id=g>t</div></div>");
  EXPECT_EQ(p.dump("a"), "Box anon\n  Inline ::before\n    Text \"xy\"\n  Text \"t\"\nBox ::after\n  Text \"z\"\n");
  EXPECT_EQ(p.dump("b"), "Text \"t\"\n");
  EXPECT_EQ(p.dump("c"), "Text \"t\"\n");
  EXPECT_EQ(p.dump("d"), "Inline ::before\nText \"t\"\n");
  EXPECT_EQ(p.dump("e"), "Text \"t\"\n");
  EXPECT_EQ(p.dump("f"), "Inline ::before\n  Text \"m\"\nText \"t\"\n");
  // A display: contents element keeps its generated boxes, in its parent's box.
  EXPECT_EQ(p.dump("host"), "Inline ::before\n  Text \"n\"\nText \"t\"\nInline ::after\n  Text \"o\"\n");
}

TEST(LayoutTree, ContentItems) {
  // Chrome: 'hello--' and 'z' around the image; the alt text is not rendered.
  Page p(u"<!doctype html><style>#z::before{content:'hello--' url(data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUQAOw==) 'z' / 'alt'}"
         u"#y::before{content:attr(data-a) '-' attr(nope) '-'}</style><body><div id=z>t</div><div id=y data-a=hello>t</div>");
  EXPECT_EQ(p.dump("y"), "Inline ::before\n  Text \"hello--\"\nText \"t\"\n");
  EXPECT_EQ(p.dump("z"), "Inline ::before\n  Text \"hello--\"\n  Replaced anon\n  Text \"z\"\nText \"t\"\n");
  ASSERT_TRUE(p.obj("z").firstChild() && p.obj("z").firstChild()->firstChild());
  const LayoutObject* image = p.obj("z").firstChild()->firstChild()->nextSibling();
  ASSERT_TRUE(image != nullptr);
  EXPECT_TRUE(image->isInlineLevel());
  const style::ContentData& data = p.el("z").pseudoElementStyle(dom::PseudoKey(dom::PseudoId::Before))->contentData();
  ASSERT_TRUE(data.hasAlt);
  EXPECT_EQ(data.altItems[0].text.toUtf8(), std::string("alt"));
  EXPECT_EQ(contentAltText(*p.el("z").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Before))).toUtf8(), std::string("alt"));
}

TEST(LayoutTree, MarkersOutsideAndInside) {
  Page p(u"<!doctype html><style>.in{list-style-position:inside}</style><body><ul>"
         u"<li id=a>t</li><li id=b class=in>t</li><li id=c><div>x</div></li><li id=d style='list-style-type:none'>t</li></ul>");
  // Outside: first child, not part of the inline run or a wrapper. Inside: an inline in front of the content.
  EXPECT_EQ(p.dump("a"), "Marker ::marker\n  Text \"\xE2\x80\xA2 \"\nText \"t\"\n");
  EXPECT_EQ(p.dump("b"), "Inline ::marker\n  Text \"\xE2\x80\xA2 \"\nText \"t\"\n");
  EXPECT_EQ(p.dump("c"), "Marker ::marker\n  Text \"\xE2\x80\xA2 \"\nBox div\n  Text \"x\"\n");
  EXPECT_EQ(p.dump("d"), "Text \"t\"\n");
  const LayoutObject* marker = p.obj("a").firstChild();
  EXPECT_TRUE(marker->isListMarker() && marker->isOutOfFlowPositioned());
  EXPECT_FALSE(marker->isInlineLevel());
  EXPECT_TRUE(marker->containingBlock() == &p.obj("a"));
  auto& lm = static_cast<const LayoutListMarker&>(*marker);
  EXPECT_EQ(lm.markerText().toUtf8(), std::string("\xE2\x80\xA2 "));
  EXPECT_TRUE(lm.isSymbolMarker());
  EXPECT_TRUE(static_cast<LayoutBox&>(p.obj("a")).hasInlineChildren());
  EXPECT_FALSE(static_cast<LayoutBox&>(p.obj("c")).hasInlineChildren());
  EXPECT_EQ(markerTextFor(p.obj("a")).toUtf8(), std::string("\xE2\x80\xA2 "));
  // The marker takes no part in the flow: the layout still produces a tree.
  p.view->layout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(LayoutTree, MarkerContentAndImage) {
  Page p(u"<!doctype html><style>.nm::marker{content:'X' counter(list-item) 'Y'}.nm2::marker{content:none}"
         u".nm3::marker{content:normal}.im{list-style-image:linear-gradient(red,blue)}</style><body><ol>"
         u"<li id=a class=nm>t</li><li id=b class=nm2>t</li><li id=c class=nm3>t</li><li id=d class=im>t</li></ol>");
  EXPECT_EQ(p.marker("a"), std::string("X1Y"));
  EXPECT_EQ(p.marker("b"), std::string("(none)"));
  EXPECT_EQ(p.marker("c"), std::string("3. "));
  EXPECT_EQ(p.dump("d").substr(0, 16), std::string("Marker ::marker\n"));
  EXPECT_TRUE(p.obj("d").firstChild()->firstChild()->isReplaced());
}

TEST(LayoutTree, NestedPseudoMarker) {
  Page p(u"<!doctype html><style>#a::before{content:'b';display:list-item}#c::after{content:'a';display:list-item;list-style-type:decimal}"
         u"</style><body><div id=a>t</div><div id=c>t</div>");
  EXPECT_EQ(p.dump("a"), "Box ::before\n  Marker ::before::marker\n    Text \"\xE2\x80\xA2 \"\n  Text \"b\"\nBox anon\n  Text \"t\"\n");
  dom::PseudoKey outer(dom::PseudoId::Before);
  dom::PseudoKey nested(dom::PseudoId::Marker, AtomicString(), &outer);
  EXPECT_TRUE(p.el("a").pseudoElementLayoutObject(nested) != nullptr);
  EXPECT_TRUE(p.el("a").pseudoElementLayoutObject(nested)->isListMarker());
  // Hand-set nested style: the stored entry wins.
  EXPECT_EQ(p.dump("c"), "Box anon\n  Text \"t\"\nBox ::after\n  Marker ::after::marker\n    Text \"1. \"\n  Text \"a\"\n");
}

TEST(LayoutTree, ArgumentPseudosViewTransitionTree) {
  Page p(u"<!doctype html><body>x", false);
  dom::Element& root = *p.doc->documentElement();
  auto block = styled(style::EDisplay::Block);
  dom::PseudoKey vt(dom::PseudoId::ViewTransition);
  root.setPseudoElementStyle(vt, block);
  root.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::ViewTransitionGroup, AtomicString("a")), block);
  root.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::ViewTransitionGroup, AtomicString("b")), block);
  root.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::ViewTransitionImagePair, AtomicString("a")), block);
  root.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::ViewTransitionOld, AtomicString("a")), block);
  root.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::ViewTransitionNew, AtomicString("a")), block);
  p.view->treeBuilder().rebuildAll(*p.doc);
  std::string dump = p.dumpView();
  dump = dump.substr(std::min(dump.find("Box ::view-transition"), dump.size()));
  EXPECT_EQ(dump,
            "Box ::view-transition\n"
            "  Box ::view-transition-group(a)\n"
            "    Box ::view-transition-image-pair(a)\n"
            "      Box ::view-transition-old(a)\n"
            "      Box ::view-transition-new(a)\n"
            "  Box ::view-transition-group(b)\n");
  EXPECT_TRUE(root.pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::ViewTransitionOld, AtomicString("a"))) != nullptr);
  // The transition ends: the styles go, the update removes the tree.
  root.setPseudoElementStyle(vt, nullptr);
  p.view->treeBuilder().update(*p.doc, {});
  EXPECT_TRUE(p.dumpView().find("view-transition") == std::string::npos);
}

TEST(LayoutTree, ScrollPseudosAreSiblingsOfTheScroller) {
  Page p(u"<!doctype html><style>#s{overflow:auto;scroll-marker-group:after}#s::scroll-button(up){content:'u'}"
         u"#s::scroll-button(down){content:'d'}#s::scroll-button(left){content:none}#s::scroll-marker-group{display:block}"
         u"#s div::scroll-marker{content:'m'}</style><body><div id=host><div id=s><div id=i>x</div></div></div>");
  EXPECT_EQ(p.dump("host"),
            "Box anon\n  Inline ::scroll-button(up)\n    Text \"u\"\n  Inline ::scroll-button(down)\n    Text \"d\"\n"
            "Box div#s\n  Box div#i\n    Text \"x\"\n"
            "Box ::scroll-marker-group\n  Inline ::scroll-marker\n    Text \"m\"\n");
  // Removing the scroller takes the boxes that hang outside it along.
  ExceptionState es;
  p.el("s").remove();
  p.update();
  EXPECT_EQ(p.dump("host"), "");
}

TEST(LayoutTree, PickerPseudoFromStoredStyle) {
  Page p(u"<!doctype html><body><select id=s><option>a</option></select>", false);
  p.el("s").setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::Picker, AtomicString("select")), styled(style::EDisplay::Block));
  p.view->treeBuilder().rebuildAll(*p.doc);
  dom::PseudoKey key(dom::PseudoId::Picker, AtomicString("select"));
  LayoutObject* picker = p.el("s").pseudoElementLayoutObject(key);
  ASSERT_TRUE(picker != nullptr);
  EXPECT_EQ(describe(*picker), std::string("Box ::picker(select)"));
  EXPECT_TRUE(picker->parent() == &p.obj("s"));
}

// --- ::first-letter ---------------------------------------------------------------------------------------------

TEST(LayoutTree, FirstLetterSplitsText) {
  Page p(u"<!doctype html><style>div::first-letter{color:red}p::first-letter{float:left}</style><body>"
         u"<div id=a>hello</div><div id=b>  \xAB\x201Cquoted\x201D! rest</div><div id=c><span>ab</span></div>"
         u"<div id=d><p id=e>xy</p></div><div id=f>12<br>3</div><div id=g><br>z</div><div id=h> \xA0  </div>");
  EXPECT_EQ(p.dump("a"), "Inline ::first-letter\n  Text \"h\"\nText \"ello\"\n");
  // Leading spaces and punctuation, the letter, trailing punctuation that is not a space.
  EXPECT_EQ(p.dump("b"), "Inline ::first-letter\n  Text \"  \xC2\xAB\xE2\x80\x9Cq\"\nText \"uoted\xE2\x80\x9D! rest\"\n");
  // Through an inline.
  EXPECT_EQ(p.dump("c"), "Inline span\n  Inline ::first-letter\n    Text \"a\"\n  Text \"b\"\n");
  // A nested block's own first line; a float is a box.
  EXPECT_EQ(p.dump("e"), "Box ::first-letter float\n  Text \"x\"\nText \"y\"\n");
  EXPECT_EQ(p.dump("f"), "Inline ::first-letter\n  Text \"1\"\nText \"2\"\nBr \"\n\"\nText \"3\"\n");
  EXPECT_EQ(p.dump("g"), "Br \"\n\"\nText \"z\"\n");  // Blink: a <br> first ends the search
  EXPECT_EQ(p.dump("h"), "Text \" \xC2\xA0  \"\n");  // no letter: U+00A0 and spaces only
  // The remainder keeps the Text node and its DOM offset; the letter names it without registering.
  auto* text = static_cast<dom::Text*>(p.el("a").firstChild());
  auto& remainder = static_cast<LayoutText&>(*text->layoutObject());
  EXPECT_EQ(remainder.text().toUtf8(), std::string("ello"));
  EXPECT_EQ(remainder.textStartOffset(), 1u);
  EXPECT_TRUE(remainder.textNode() == text);
  const LayoutText& letter = static_cast<const LayoutText&>(*p.el("a").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::FirstLetter))->firstChild());
  EXPECT_TRUE(letter.textNode() == text);
  EXPECT_TRUE(letter.isPseudoElement());
}

TEST(LayoutTree, FirstLetterStopsAtAtomicsAndSecurity) {
  Page p(u"<!doctype html><style>div::first-letter{color:red}.ib{display:inline-block}.s{-webkit-text-security:disc}</style><body>"
         u"<div id=a><img>x</div><div id=b><span class=ib>y</span>z</div><div id=c class=s>abc</div><div id=d>\x05D0\x05D1</div>"
         u"<div id=e><i style=float:left>f</i>gh</div><div id=fl style=display:flex>ab</div>");
  EXPECT_EQ(p.dump("a"), "Replaced img\nText \"x\"\n");
  EXPECT_EQ(p.dump("b"), "Box span\n  Text \"y\"\nText \"z\"\n");
  EXPECT_EQ(p.dump("c"), "Text \"abc\"\n");
  EXPECT_TRUE(p.dump("d").find("Inline ::first-letter") == 0);
  EXPECT_EQ(p.dump("e"), "Box i float\n  Text \"f\"\nInline ::first-letter\n  Text \"g\"\nText \"h\"\n");
  EXPECT_EQ(p.dump("fl"), "Box anon\n  Text \"ab\"\n");  // only block containers
}

TEST(LayoutTree, FirstLetterInBeforeAndIncrementally) {
  Page p(u"<!doctype html><style>#a::first-letter{color:red}#a::before{content:'xy'}#b::first-letter{color:red}</style><body>"
         u"<div id=a>t</div><div id=b>hello</div>");
  EXPECT_EQ(p.dump("a"), "Inline ::before\n  Inline ::first-letter\n    Text \"x\"\n  Text \"y\"\nText \"t\"\n");
  auto* text = static_cast<dom::Text*>(p.el("b").firstChild());
  ExceptionState es;
  text->setData(String(u"world"));
  p.update();
  EXPECT_EQ(p.dump("b"), "Inline ::first-letter\n  Text \"w\"\nText \"orld\"\n");
  // New first text in front: the split moves to it and the old text is whole again.
  RefPtr<dom::Node> keep(text);
  p.el("b").insertBefore(p.doc->createTextNode(String(u"new")), text, es);
  p.update();
  EXPECT_EQ(p.dump("b"), "Inline ::first-letter\n  Text \"n\"\nText \"ew\"\nText \"world\"\n");
  EXPECT_EQ(static_cast<LayoutText*>(text->layoutObject())->textStartOffset(), 0u);
  // The rule's target going away with the text.
  setText(p.el("b"), u"");
  p.update();
  EXPECT_EQ(p.dump("b"), "");
}

TEST(LayoutTree, FirstLetterPunctuationInEarlierText) {
  Page p(u"<!doctype html><style>p::first-letter{color:red}</style><body><p id=a><span>\"</span>y</p><p id=b>\"<b id=c>y</b>z</p><p id=d>\"</p>"
         u"<p id=e>\xA0z</p><p id=f><b>\xA0</b>y</p><p id=g>\"<b>\"</b>y</p>");
  EXPECT_EQ(p.dump("a"), "Inline span\n  Inline ::first-letter\n    Text \"\"\"\n  Text \"\"\nText \"y\"\n");
  EXPECT_EQ(p.generated("b", dom::PseudoId::FirstLetter), std::string("\""));
  EXPECT_EQ(p.generated("d", dom::PseudoId::FirstLetter), std::string("(none)"));
  EXPECT_EQ(p.generated("e", dom::PseudoId::FirstLetter), std::string("\xC2\xA0z"));
  EXPECT_EQ(p.generated("f", dom::PseudoId::FirstLetter), std::string("y"));
  EXPECT_EQ(p.generated("g", dom::PseudoId::FirstLetter), std::string("\""));
  // The split depends on the later text: it goes when that text goes, and comes back with it.
  ExceptionState es;
  RefPtr<dom::Element> c(&p.el("c"));
  p.el("b").removeChild(*c, es);
  p.el("b").removeChild(*p.el("b").lastChild(), es);
  p.update();
  EXPECT_EQ(p.dump("b"), "Text \"\"\"\n");
  p.el("b").appendChild(c.get(), es);
  p.update();
  EXPECT_EQ(p.generated("b", dom::PseudoId::FirstLetter), std::string("\""));
  EXPECT_EQ(static_cast<LayoutText*>(p.el("b").firstChild()->layoutObject())->textStartOffset(), 1u);
}

// --- top layer and shadow trees -------------------------------------------------------------------------------

TEST(LayoutTree, TopLayerAndBackdrop) {
  Page p(u"<!doctype html><style>::backdrop{display:block;position:fixed}</style><body><div id=a>x<dialog id=d open>in</dialog></div><dialog id=e open>two</dialog>");
  EXPECT_EQ(p.dump(), "Box div#a\n  Text \"x\"\n  Box dialog#d oof\n    Text \"in\"\nBox dialog#e oof\n  Text \"two\"\n");
  p.doc->addToTopLayer(p.el("d"));
  p.doc->addToTopLayer(p.el("e"));
  p.update();
  EXPECT_EQ(p.dump("a"), "Text \"x\"\n");
  std::string v = p.dumpView();
  v = v.substr(std::min(v.find("Box ::backdrop"), v.size()));
  EXPECT_EQ(v, "Box ::backdrop oof\nBox dialog#d oof\n  Text \"in\"\nBox ::backdrop oof\nBox dialog#e oof\n  Text \"two\"\n");
  ASSERT_EQ(p.view->topLayerBoxes().size(), size_t(2));
  EXPECT_TRUE(p.view->topLayerBoxes()[0] == &p.obj("d"));
  // The ICB is the containing block (CSS Position 4 §2).
  EXPECT_TRUE(p.obj("d").containingBlock() == p.view.get());
  // Re-adding moves it to the end.
  p.doc->addToTopLayer(p.el("d"));
  p.update();
  EXPECT_TRUE(p.view->topLayerBoxes()[0] == &p.obj("e"));
  EXPECT_TRUE(p.view->topLayerBoxes()[1] == &p.obj("d"));
  p.doc->removeFromTopLayer(p.el("d"));
  p.doc->removeFromTopLayer(p.el("e"));
  p.update();
  EXPECT_TRUE(p.view->topLayerBoxes().empty());
  EXPECT_TRUE(p.dumpView().find("::backdrop") == std::string::npos);
  EXPECT_EQ(p.obj("d").parent()->node(), &p.el("a"));
  // An ancestor with display: none keeps a top-layer element out of the tree.
  p.doc->addToTopLayer(p.el("d"));
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:none"));
  p.update();
  EXPECT_TRUE(p.el("d").layoutObject() == nullptr);
  EXPECT_TRUE(p.view->topLayerBoxes().empty());
}

TEST(LayoutTree, RemovingAnAncestorDetachesTopLayerDescendants) {
  Page p(u"<!doctype html><body><div id=a><dialog id=d open>in</dialog></div>");
  p.doc->addToTopLayer(p.el("d"));
  p.update();
  ASSERT_EQ(p.view->topLayerBoxes().size(), size_t(1));
  RefPtr<dom::Element> keep(&p.el("d"));
  ExceptionState es;
  p.el("a").remove();
  EXPECT_TRUE(p.view->topLayerBoxes().empty());
  EXPECT_TRUE(keep->layoutObject() == nullptr);
  p.doc->removeFromTopLayer(*keep);
  p.update();
}

TEST(LayoutTree, NestedTopLayerElementsAndAThird) {
  // Detaching the outer element also destroys the inner one's box: the view's child list must not be walked across it.
  Page p(u"<!doctype html><body><dialog id=a open>x<dialog id=b open>y</dialog></dialog><dialog id=c open>z</dialog>");
  p.doc->addToTopLayer(p.el("a"));
  p.doc->addToTopLayer(p.el("b"));
  p.update();
  p.doc->addToTopLayer(p.el("c"));
  p.update();
  ASSERT_EQ(p.view->topLayerBoxes().size(), size_t(3));
  p.doc->removeFromTopLayer(p.el("c"));
  p.update();
  ASSERT_EQ(p.view->topLayerBoxes().size(), size_t(2));
  EXPECT_EQ(p.obj("c").parent()->node(), p.doc->body());
  EXPECT_EQ(p.dump("a"), "Text \"x\"\n");
}

TEST(LayoutTree, TopLayerDescendantBeforeItsAncestor) {
  // a contains b contains c; re-adding a puts it behind its descendants, whose boxes must survive its rebuild.
  Page p(u"<!doctype html><body><dialog id=a open>1<dialog id=b open>2<dialog id=c open>3</dialog></dialog></dialog>");
  for (const char* id : {"a", "b", "c"}) p.doc->addToTopLayer(p.el(id));
  p.update();
  p.doc->addToTopLayer(p.el("a"));
  p.update();
  ASSERT_EQ(p.view->topLayerBoxes().size(), size_t(3));
  EXPECT_TRUE(p.view->topLayerBoxes()[0] == &p.obj("b"));
  EXPECT_TRUE(p.view->topLayerBoxes()[1] == &p.obj("c"));
  EXPECT_TRUE(p.view->topLayerBoxes()[2] == &p.obj("a"));
  const std::string stable = p.dumpView();
  auto* first = &p.obj("b");
  p.update();
  EXPECT_TRUE(&p.obj("b") == first);  // nothing changed, nothing rebuilt
  EXPECT_EQ(p.dumpView(), stable);
}

TEST(LayoutTree, TopLayerChangesReevaluateWhiteSpace) {
  Page p(u"<!doctype html><body><div id=r><b>x</b> <dialog id=d open>y</dialog> <b>z</b></div>");
  const std::string before = p.dump("r");
  p.doc->addToTopLayer(p.el("d"));
  p.update();
  const std::string entered = p.dump("r");
  p.view->treeBuilder().rebuildAll(*p.doc);
  EXPECT_EQ(entered, p.dump("r"));
  p.doc->removeFromTopLayer(p.el("d"));
  p.update();
  EXPECT_EQ(p.dump("r"), before);
}

TEST(LayoutTree, UAShadowTreesAndSlots) {
  Page p(u"<!doctype html><body><input id=i placeholder=hint value=''><details id=d open><summary>s</summary>c</details><div id=h>light<b slot=x>one</b></div>", false);
  ExceptionState es;
  dom::ShadowRootInit init;
  RefPtr<dom::ShadowRoot> root = p.el("h").attachShadow(init, es);
  RefPtr<dom::Element> shadowP = p.doc->createElement(AtomicString("p"), es);
  shadowP->appendChild(p.doc->createTextNode(String(u"shadow")), es);
  root->appendChild(shadowP, es);
  RefPtr<dom::Element> namedSlot = p.doc->createElement(AtomicString("slot"), es);
  namedSlot->setAttribute(dom::QualifiedName::attribute(AtomicString("name")), AtomicString("x"));
  root->appendChild(namedSlot, es);
  root->appendChild(p.doc->createElement(AtomicString("slot"), es), es);
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.view->treeBuilder().rebuildAll(*p.doc);
  // The placeholder is a box of the UA shadow tree (::placeholder), so is the inner editor.
  EXPECT_TRUE(p.dump("i").find("Text \"hint\"") != std::string::npos);
  EXPECT_TRUE(p.dump("d").find("Text \"c\"") != std::string::npos);
  EXPECT_EQ(p.dump("h"), "Box p\n  Text \"shadow\"\nBox anon\n  Inline b\n    Text \"one\"\n  Text \"light\"\n");
  // Slot reassignment moves boxes without any removal notification.
  p.el("h").firstChild();
  dom::Element* b = static_cast<dom::Element*>(p.el("h").firstChild()->nextSibling());
  b->removeAttribute(dom::QualifiedName::attribute(AtomicString("slot")));
  p.update();
  EXPECT_EQ(p.dump("h"), "Box p\n  Text \"shadow\"\nBox anon\n  Text \"light\"\n  Inline b\n    Text \"one\"\n");
}

namespace {
struct TestForeignObject final : LayoutBox {
  explicit TestForeignObject(dom::Element& e, const style::ComputedStyle& s)
      : LayoutBox(&e, std::make_shared<const style::ComputedStyle>(s)) {}
};
std::unique_ptr<LayoutObject> testForeignFactory(dom::Element& e, const style::ComputedStyle& s) {
  return std::make_unique<TestForeignObject>(e, s);
}
class TestProvider final : public ForeignGeometryProvider {
 public:
  std::vector<gfx::DoubleQuad> absoluteQuads(const LayoutObject&) const override { return {}; }
  std::vector<gfx::DoubleQuad> textQuads(const LayoutObject&, const dom::Text&, uint32_t, uint32_t) const override { return {}; }
};
}  // namespace

TEST(LayoutTree, ForeignFactoryAndGeometryProvider) {
  const AtomicString ns("urn:cpp-html:test-foreign");
  registerLayoutObjectFactory(ns, testForeignFactory);
  TestProvider provider;
  registerForeignGeometryProvider(ns, &provider);
  Page p(u"<!doctype html><body id=b>", false);
  ExceptionState es;
  RefPtr<dom::Element> e = p.doc->createElementNS(ns, AtomicString("thing"), es);
  p.doc->body()->appendChild(e, es);
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.view->treeBuilder().rebuildAll(*p.doc);
  ASSERT_TRUE(e->layoutObject() != nullptr);
  EXPECT_TRUE(dynamic_cast<TestForeignObject*>(e->layoutObject()) != nullptr);
  // The builder gives the object the element's own computed style object.
  EXPECT_TRUE(e->layoutObject()->styleRef().get() == e->computedStyle().get());
  EXPECT_TRUE(foreignGeometryProviderFor(*e->layoutObject()) == &provider);
  EXPECT_TRUE(foreignGeometryProviderFor(p.obj("b")) == nullptr);
  EXPECT_TRUE(layoutObjectFactoryFor(ns) == testForeignFactory);
  EXPECT_TRUE(layoutObjectFactoryFor(AtomicString("urn:other")) == nullptr);
  registerLayoutObjectFactory(ns, nullptr);
  registerForeignGeometryProvider(ns, nullptr);
  p.view.reset();
}

// --- incremental updates ------------------------------------------------------------------------------------------

TEST(LayoutTreeUpdate, ReplacingTextContentAndHidden) {
  // The html-elements-core request: both must be visible without a full rebuild.
  Page p(u"<!doctype html><body><p id=a>old</p><p id=b>there</p>");
  p.view->layout();
  setText(p.el("a"), u"changed");
  p.update();
  EXPECT_EQ(p.dump("a"), "Text \"changed\"\n");
  p.el("b").setAttribute(dom::QualifiedName::attribute(AtomicString("hidden")), AtomicString(""));
  p.update();
  EXPECT_TRUE(p.el("b").layoutObject() == nullptr);
  p.el("b").removeAttribute(dom::QualifiedName::attribute(AtomicString("hidden")));
  p.update();
  EXPECT_EQ(p.dump("b"), "Text \"there\"\n");
}

TEST(LayoutTreeUpdate, LayoutSyncsWithoutStyleChanges) {
  // Frame::runLayoutTree skips update() when no style changed; LayoutView::layout must still see the DOM.
  Page p(u"<!doctype html><body><p id=a>old</p>");
  p.view->layout();
  const PhysicalBoxFragment* before = p.view->rootFragment();
  EXPECT_TRUE(before != nullptr);
  auto* text = static_cast<dom::Text*>(p.el("a").firstChild());
  text->setData(String(u"newer"));
  p.engine->recalcStyle();
  EXPECT_TRUE(p.engine->takeRecalcChanges().empty());
  p.view->layout();
  EXPECT_EQ(p.dump("a"), "Text \"newer\"\n");
  ExceptionState es;
  p.el("a").appendChild(p.doc->createTextNode(String(u"!")), es);
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.view->layout();
  EXPECT_EQ(p.dump("a"), "Text \"newer\"\nText \"!\"\n");
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(LayoutTreeUpdate, WrappersFollowInsertionAndRemoval) {
  Page p(u"<!doctype html><body><div id=a>x<b id=b>y</b></div>");
  EXPECT_EQ(p.dump("a"), "Text \"x\"\nInline b#b\n  Text \"y\"\n");
  ExceptionState es;
  RefPtr<dom::Element> block = p.doc->createElement(AtomicString("div"), es);
  block->setAttribute(dom::QualifiedName::attribute(AtomicString("id")), AtomicString("n"));
  // A block between two inlines wraps both sides.
  p.el("a").insertBefore(block, &p.el("b"), es);
  p.update();
  EXPECT_EQ(p.dump("a"), "Box anon\n  Text \"x\"\nBox div#n\nBox anon\n  Inline b#b\n    Text \"y\"\n");
  // An inline in front of a wrapped object joins that wrapper.
  RefPtr<dom::Element> i = p.doc->createElement(AtomicString("i"), es);
  p.el("a").insertBefore(i, &p.el("b"), es);
  p.update();
  EXPECT_EQ(p.dump("a"), "Box anon\n  Text \"x\"\nBox div#n\nBox anon\n  Inline i\n  Inline b#b\n    Text \"y\"\n");
  // A block in front of a non-first object of a wrapper splits it.
  RefPtr<dom::Element> split = p.doc->createElement(AtomicString("p"), es);
  p.el("a").insertBefore(split, &p.el("b"), es);
  p.update();
  EXPECT_EQ(p.dump("a"), "Box anon\n  Text \"x\"\nBox div#n\nBox anon\n  Inline i\nBox p\nBox anon\n  Inline b#b\n    Text \"y\"\n");
  // Removing the blocks merges the runs and finally drops every wrapper.
  split->remove();
  p.update();
  EXPECT_EQ(p.dump("a"), "Box anon\n  Text \"x\"\nBox div#n\nBox anon\n  Inline i\n  Inline b#b\n    Text \"y\"\n");
  block->remove();
  p.update();
  EXPECT_EQ(p.dump("a"), "Text \"x\"\nInline i\nInline b#b\n  Text \"y\"\n");
}

TEST(LayoutTreeUpdate, BlockInInlineWrapperFollowsChanges) {
  Page p(u"<!doctype html><body><span id=s>a<div id=d>b</div>c</span>");
  ExceptionState es;
  p.el("d").remove();
  p.update();
  EXPECT_EQ(p.dump("s"), "Text \"a\"\nText \"c\"\n");
  RefPtr<dom::Element> block = p.doc->createElement(AtomicString("div"), es);
  p.el("s").appendChild(block, es);
  p.update();
  EXPECT_EQ(p.dump("s"), "Text \"a\"\nText \"c\"\nBox anon\n  Box div\n");
}

TEST(LayoutTreeUpdate, WhitespaceFollowsItsNeighbours) {
  Page p(u"<!doctype html><body><div id=a><div id=x>1</div> <b id=y>2</b></div>");
  EXPECT_EQ(p.dump("a"), "Box div#x\n  Text \"1\"\nBox anon\n  Inline b#y\n    Text \"2\"\n");
  // The element before the space becomes inline-level: the space now renders.
  p.el("x").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:inline"));
  p.update();
  EXPECT_EQ(p.dump("a"), "Inline div#x\n  Text \"1\"\nText \" \"\nInline b#y\n  Text \"2\"\n");
  // And back.
  p.el("x").removeAttribute(dom::QualifiedName::attribute(AtomicString("style")));
  p.update();
  EXPECT_EQ(p.dump("a"), "Box div#x\n  Text \"1\"\nBox anon\n  Inline b#y\n    Text \"2\"\n");
}

TEST(LayoutTreeUpdate, FloatChangeReclassifiesWithoutReattach) {
  Page p(u"<!doctype html><body><div id=a><div id=x>1</div>t</div>");
  LayoutObject* box = &p.obj("x");
  EXPECT_EQ(p.dump("a"), "Box div#x\n  Text \"1\"\nBox anon\n  Text \"t\"\n");
  p.el("x").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("float:left"));
  p.update();
  EXPECT_TRUE(&p.obj("x") == box);  // same object: float is a layout difference, not a reattach
  EXPECT_EQ(p.dump("a"), "Box div#x float\n  Text \"1\"\nText \"t\"\n");
}

TEST(LayoutTreeUpdate, DisplayContentsToggleAndStyleSharing) {
  Page p(u"<!doctype html><body><div id=h><section id=c>x</section></div>");
  auto* text = p.el("c").firstChild();
  p.el("c").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:contents;color:red"));
  p.update();
  EXPECT_EQ(p.dump("h"), "Text \"x\"\n");
  EXPECT_TRUE(text->layoutObject()->styleRef().get() == p.el("c").computedStyle().get());
  p.el("c").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:contents;color:blue"));
  p.update();
  EXPECT_TRUE(text->layoutObject()->styleRef().get() == p.el("c").computedStyle().get());
  p.el("c").removeAttribute(dom::QualifiedName::attribute(AtomicString("style")));
  p.update();
  EXPECT_EQ(p.dump("h"), "Box section#c\n  Text \"x\"\n");
}

TEST(LayoutTreeUpdate, GeneratedContentOfDisplayContents) {
  Page p(u"<!doctype html><style>.q::before{content:'B'}.q::after{content:'A'}.c{display:contents}#p::after{content:'E'}</style><body>"
         u"<div id=p><div id=q class=q>x</div></div>");
  auto cls = dom::QualifiedName::attribute(AtomicString("class"));
  const char* contents = "Inline ::before\n  Text \"B\"\nText \"x\"\nInline ::after\n  Text \"A\"\nInline ::after\n  Text \"E\"\n";
  p.el("q").setAttribute(cls, AtomicString("q c"));
  p.update();
  EXPECT_EQ(p.dump("p"), contents);
  // A sync with nothing to do keeps the objects where they are.
  const LayoutObject* beforeBox = p.el("q").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Before));
  ExceptionState es;
  RefPtr<dom::Element> added = p.doc->createElement(AtomicString("i"), es);
  p.el("q").appendChild(added.get(), es);
  p.update();
  EXPECT_TRUE(p.el("q").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Before)) == beforeBox);
  // New children go between the element's pseudos and in front of its parent's ::after.
  EXPECT_EQ(p.dump("p"), "Inline ::before\n  Text \"B\"\nText \"x\"\nInline i\nInline ::after\n  Text \"A\"\nInline ::after\n  Text \"E\"\n");
  added->remove();
  p.update();
  EXPECT_EQ(p.dump("p"), contents);
  // A script-inserted element, then its removal with its generated boxes.
  RefPtr<dom::Element> second = p.doc->createElement(AtomicString("span"), es);
  second->setAttribute(cls, AtomicString("q c"));
  second->appendChild(p.doc->createTextNode(String(u"y")), es);
  p.el("p").appendChild(second.get(), es);
  p.update();
  std::string incremental = p.dump("p");
  p.view->treeBuilder().rebuildAll(*p.doc);
  EXPECT_EQ(incremental, p.dump("p"));
  second->remove();
  p.update();
  EXPECT_EQ(p.dump("p"), contents);
  // Out again: its pseudos go, the box's come back.
  p.el("q").setAttribute(cls, AtomicString("q"));
  p.update();
  EXPECT_EQ(p.dump("q"), "Inline ::before\n  Text \"B\"\nText \"x\"\nInline ::after\n  Text \"A\"\n");
}

TEST(LayoutTreeUpdate, StaleDisplayContentsPseudosInAShadowHost) {
  // The element leaves the flat tree without a detach (slot reassignment): its generated boxes go with the walk, even
  // when the cursor stands on them.
  Page p(u"<!doctype html><style>.q::before{content:'B'}.q::after{content:'A'}.c{display:contents}</style><body>"
         u"<div id=h><div id=q class='q c' slot=s>x</div><i id=i>k</i></div>");
  ExceptionState es;
  dom::ShadowRootInit init;
  RefPtr<dom::ShadowRoot> root = p.el("h").attachShadow(init, es);
  RefPtr<dom::Element> namedSlot = p.doc->createElement(AtomicString("slot"), es);
  namedSlot->setAttribute(dom::QualifiedName::attribute(AtomicString("name")), AtomicString("s"));
  root->appendChild(namedSlot, es);
  root->appendChild(p.doc->createElement(AtomicString("slot"), es), es);
  p.update();
  const std::string withBoth = p.dump("h");
  p.el("q").setAttribute(dom::QualifiedName::attribute(AtomicString("slot")), AtomicString("gone"));
  p.update();
  EXPECT_EQ(p.dump("h"), "Inline i#i\n  Text \"k\"\n");
  p.el("q").setAttribute(dom::QualifiedName::attribute(AtomicString("slot")), AtomicString("s"));
  p.update();
  EXPECT_EQ(p.dump("h"), withBoth);
}

TEST(LayoutTreeUpdate, NeutralChildLeavesABlockInInlineWrapper) {
  Page p(u"<!doctype html><style>.f{float:left}</style><body><span id=s><div id=a>a</div><div id=b>b</div></span>");
  p.el("b").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("f"));
  p.update();
  const std::string incremental = p.dump("s");
  EXPECT_EQ(incremental, "Box anon\n  Box div#a\n    Text \"a\"\nBox div#b float\n  Text \"b\"\n");
  p.view->treeBuilder().rebuildAll(*p.doc);
  EXPECT_EQ(incremental, p.dump("s"));
}

TEST(LayoutTreeUpdate, WhiteSpaceBesideMarkersAndFlowChanges) {
  Page p(u"<!doctype html><style>.o{float:left}.p{white-space:pre}</style><body>"
         u"<ul style=list-style-position:inside><li id=l> <b>x</b></li></ul><div id=r><b id=b>x</b> <b>y</b></div><div id=w> </div>");
  const std::string item = p.dump("l");
  ExceptionState es;
  p.el("l").appendChild(p.doc->createTextNode(String(u"z")), es);
  p.update();
  EXPECT_EQ(p.dump("l"), item + "Text \"z\"\n");
  auto cls = dom::QualifiedName::attribute(AtomicString("class"));
  for (const char* value : {"o", ""}) {  // the space after the first <b> depends on whether that <b> floats
    p.el("b").setAttribute(cls, AtomicString(value));
    p.update();
    const std::string incremental = p.dump("r");
    p.view->treeBuilder().rebuildAll(*p.doc);
    EXPECT_EQ(incremental, p.dump("r")) << value;
  }
  // `white-space` decides whether white space alone produces anything.
  EXPECT_EQ(p.dump("w"), "");
  p.el("w").setAttribute(cls, AtomicString("p"));
  p.update();
  EXPECT_EQ(p.dump("w"), "Text \" \"\n");
  p.el("w").setAttribute(cls, AtomicString(""));
  p.update();
  EXPECT_EQ(p.dump("w"), "");
}

TEST(LayoutTreeUpdate, GeneratedStylesFollowTheirElement) {
  Page p(u"<!doctype html><style>#a::before{content:'x';color:red}.on::before{color:blue !important}"
         u".gone::before{content:none !important}.more::after{content:'y'}</style><body><div id=a>t</div>");
  const LayoutObject* before = p.obj("a").firstChild();
  const auto* oldStyle = before->style().color() == before->style().color() ? &before->style() : nullptr;
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("on"));
  p.update();
  const LayoutObject* now = p.obj("a").firstChild();
  EXPECT_TRUE(&now->style() != oldStyle);
  EXPECT_TRUE(now->firstChild()->styleRef().get() == now->styleRef().get());
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("gone"));
  p.update();
  EXPECT_EQ(p.dump("a"), "Text \"t\"\n");
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("more"));
  p.update();
  EXPECT_EQ(p.dump("a"), "Inline ::before\n  Text \"x\"\nText \"t\"\nInline ::after\n  Text \"y\"\n");
}

TEST(LayoutTree, HandBuiltStylesWithoutAStyleEngine) {
  // A view without a style engine, every style set by hand: the whole builder works from what the elements store.
  html::registerHTMLElements();
  RefPtr<dom::Document> doc = html::parseHTMLString(StringView(u"<!doctype html><body><div id=item>first</div><div id=flex>t<i>u</i></div><span id=s>a<p>b</p></span>"),
                                                    url::URL::parse(std::string_view("about:blank")));
  auto set = [](dom::Element& e, style::EDisplay d) { e.setComputedStyle(styled(d)); };
  for (dom::Element* e : {doc->documentElement(), doc->body()}) set(*e, style::EDisplay::Block);
  dom::Element& head = *doc->documentElement()->firstElementChild();
  set(head, style::EDisplay::None);
  dom::Element& item = *doc->getElementById(AtomicString("item"));
  {
    style::ComputedStyleBuilder b;
    b.setDisplay(style::EDisplay::ListItem);
    b.setListStyleType(style::ListStyleType::counterStyle("lower-roman"));
    item.setComputedStyle(b.build());
  }
  item.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::FirstLetter), styled(style::EDisplay::Inline));
  {
    style::ComputedStyleBuilder b;
    b.setDisplay(style::EDisplay::Block);
    css::CSSValueVector items{css::CSSStringValue::create(String("g"))};
    b.setContent(style::StyleValueRef(css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items))));
    item.setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::After), b.build());
  }
  dom::Element& flex = *doc->getElementById(AtomicString("flex"));
  set(flex, style::EDisplay::Flex);
  set(*flex.firstElementChild(), style::EDisplay::Block);
  dom::Element& span = *doc->getElementById(AtomicString("s"));
  set(span, style::EDisplay::Inline);
  set(*span.firstElementChild(), style::EDisplay::Block);
  LayoutView view(*doc);
  view.setViewportSize({LayoutUnit(800), LayoutUnit(600)});
  view.treeBuilder().rebuildAll(*doc);
  std::string out;
  dumpChildren(*doc->body()->layoutObject(), 0, out);
  EXPECT_EQ(out,
            "Box div#item\n"
            "  Marker ::marker\n    Text \"i. \"\n"
            "  Box anon\n    Inline ::first-letter\n      Text \"f\"\n    Text \"irst\"\n"
            "  Box ::after\n    Text \"g\"\n"
            "Box div#flex\n  Box anon\n    Text \"t\"\n  Box i\n    Text \"u\"\n"
            "Box anon\n  Inline span#s\n    Text \"a\"\n    Box anon\n      Box p\n        Text \"b\"\n");
  view.layout();
  EXPECT_TRUE(view.rootFragment() != nullptr);
}

TEST(LayoutTreeUpdate, ContentAndMarkerPositionChangesRebuild) {
  Page p(u"<!doctype html><style>#a::before{content:'x'}#a.c::before{content:'y'}.in{list-style-position:inside}</style><body>"
         u"<div id=a>t</div><ul><li id=l>t</li></ul>");
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("c"));
  p.update();
  EXPECT_EQ(p.before("a"), std::string("y"));
  EXPECT_TRUE(p.obj("l").firstChild()->isListMarker());
  p.el("l").setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("in"));
  p.update();
  EXPECT_TRUE(p.obj("l").firstChild()->isInline());
}

TEST(LayoutTreeUpdate, FirstLetterFindsAnInlineInsertedBeforeABlockInInline) {
  // The inline lands in the block-in-inline wrapper and leaves it only at the end of the update, after the search.
  Page p(u"<!doctype html><style>#o::first-letter{color:red}</style><body><div id=o><i id=i><div id=d>x</div></i></div>"
         u"<div id=h hidden><q id=q>j</q></div>");
  EXPECT_TRUE(p.el("o").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::FirstLetter)) == nullptr);
  ExceptionState es;
  p.el("i").insertBefore(&p.el("q"), &p.el("d"), es);
  p.update();
  EXPECT_TRUE(p.el("o").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::FirstLetter)) != nullptr);
  const std::string incremental = p.dumpView();
  p.view->treeBuilder().rebuildAll(*p.doc);
  EXPECT_EQ(incremental, p.dumpView());
}

TEST(LayoutTreeUpdate, ListStyleChangesUpdateMarkers) {
  // Each class change must give the tree a rebuild gives, and what Chrome shows. list-style asks only for layout, so nothing
  // but the comparison with what attachMarker would make can notice these.
  const char16_t* const sheet =
      u"<!doctype html><style>.none{list-style-type:none}.dec{list-style-type:decimal}.img{list-style-image:linear-gradient(red,blue)}"
      u".img2{list-style-image:linear-gradient(blue,red)}.imgnone{list-style-image:linear-gradient(red,blue);list-style-type:none}"
      u".in{list-style-position:inside}</style><body>";
  auto cls = dom::QualifiedName::attribute(AtomicString("class"));
  const std::string kDisc = "Marker ::marker\n  Text \"\xE2\x80\xA2 \"\nText \"t\"\n";
  const std::string kOne = "Marker ::marker\n  Text \"1. \"\nText \"t\"\n";
  const std::string kImage = "Marker ::marker\n  Replaced anon\nText \"t\"\n";
  const std::string kNothing = "Text \"t\"\n";
  const struct {
    const char* from;
    const char* to;
    std::string want;
  } kCases[] = {
      {"none", "dec", kOne},    {"none", "img", kImage},     {"none", "", kDisc},    {"", "img", kImage},
      {"img", "", kDisc},       {"", "none", kNothing},      {"img", "none", kNothing}, {"dec", "none", kNothing},
      {"", "dec", kOne},        {"dec", "", kDisc},          {"imgnone", "none", kNothing}, {"imgnone", "dec", kOne},
      {"none", "imgnone", kImage}, {"dec", "img", kImage},
  };
  for (const auto& c : kCases) {
    const std::string name = std::string(c.from) + " to " + c.to;
    for (bool onParent : {false, true}) {  // the property is inherited: a list changing its class is the common page
      Page p(std::u16string(sheet) + u"<ul id=u><li id=l>t</li></ul>");
      dom::Element& e = p.el(onParent ? "u" : "l");
      e.setAttribute(cls, AtomicString(c.from));
      p.update();
      e.setAttribute(cls, AtomicString(c.to));
      p.update();
      EXPECT_EQ(p.dump("l"), c.want) << name;
      const std::string incremental = p.dumpView();
      p.view->treeBuilder().rebuildAll(*p.doc);
      EXPECT_EQ(incremental, p.dumpView()) << name;
    }
  }
}

TEST(LayoutTree, MarkerWithInitialListStyleImageShowsItsType) {
  // `initial` clears the StyleImage of an inherited list-style-image: the bullet comes back.
  Page p(u"<!doctype html><style>ul{list-style-image:linear-gradient(red,blue)}li{list-style-image:initial}</style><body><ul><li id=l>t</li></ul>");
  EXPECT_EQ(p.dump("l"), "Marker ::marker\n  Text \"\xE2\x80\xA2 \"\nText \"t\"\n");
}

TEST(LayoutTreeUpdate, MarkerImageFollowsItsValue) {
  // Another image is another child; a restyle with the same image keeps the box, as each resolve makes a new StyleImage.
  Page p(u"<!doctype html><style>li{list-style-image:linear-gradient(red,blue)}li.b{list-style-image:linear-gradient(blue,red)}"
         u"li.c{color:red}</style><body><ul><li id=l>t</li></ul>");
  auto cls = dom::QualifiedName::attribute(AtomicString("class"));
  const LayoutObject* marker = p.el("l").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Marker));
  ASSERT_TRUE(marker && marker->firstChild());
  p.el("l").setAttribute(cls, AtomicString("c"));
  p.update();
  EXPECT_TRUE(p.el("l").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Marker)) == marker);
  p.el("l").setAttribute(cls, AtomicString("b"));
  p.update();
  marker = p.el("l").pseudoElementLayoutObject(dom::PseudoKey(dom::PseudoId::Marker));
  ASSERT_TRUE(marker && marker->firstChild());
  ASSERT_TRUE(marker->style().listStyleImage() != nullptr);
  EXPECT_TRUE(static_cast<const LayoutGeneratedImage*>(marker->firstChild())->image() == marker->style().listStyleImage());
}

TEST(LayoutTreeUpdate, MarkersNestedInPseudosFollowListStyle) {
  // ::before::marker has no stored style: no difference is ever merged for it, and only a comparison can see it change.
  Page p(u"<!doctype html><style>#a::before{content:'x';display:list-item}#a.none{list-style-type:none}#a.in{list-style-position:inside}"
         u"#a.img{list-style-image:linear-gradient(red,blue)}#a.red{color:red}.c{display:contents}</style><body><div id=a>t</div>");
  auto cls = dom::QualifiedName::attribute(AtomicString("class"));
  dom::PseudoKey before(dom::PseudoId::Before);
  dom::PseudoKey nested(dom::PseudoId::Marker, AtomicString(), &before);
  dom::Element& a = p.el("a");
  auto kindOf = [&]() -> std::string {
    const LayoutObject* m = a.pseudoElementLayoutObject(nested);
    if (!m) return "none";
    const LayoutObject* child = m->firstChild();
    std::string kind = m->isListMarker() ? "outside" : "inside";
    return kind + (child && !child->isText() ? " image" : "");
  };
  auto matchesRebuild = [&](const char* name) {
    const std::string incremental = p.dumpView();
    p.view->treeBuilder().rebuildAll(*p.doc);
    EXPECT_EQ(incremental, p.dumpView()) << name;
  };
  EXPECT_EQ(kindOf(), std::string("outside"));
  for (const auto& [c, want] : std::vector<std::pair<const char*, const char*>>{{"in", "inside"}, {"", "outside"}, {"none", "none"}, {"", "outside"},
                                                                               {"img", "outside image"}, {"", "outside"}, {"c none", "none"},
                                                                               {"c", "outside"}, {"c in", "inside"}}) {
    a.setAttribute(cls, AtomicString(c));
    p.update();
    EXPECT_EQ(kindOf(), std::string(want)) << c;
    matchesRebuild(c);
  }
  // A marker that stays keeps following its ::before, whose style is what it inherits from.
  a.setAttribute(cls, AtomicString(""));
  p.update();
  const LayoutObject* kept = a.pseudoElementLayoutObject(nested);
  ASSERT_TRUE(kept != nullptr);
  const style::StyleColor black = kept->style().color();
  a.setAttribute(cls, AtomicString("red"));
  p.update();
  EXPECT_TRUE(a.pseudoElementLayoutObject(nested) == kept);
  EXPECT_FALSE(kept->style().color() == black);
}

TEST(LayoutTree, GeneratedChildrenOnFormControls) {
  // Chrome: not in text controls or a platform <select>; a checkbox and a <button> do generate them.
  Page p(u"<!doctype html><style>*::before{content:'g'}</style><body><input id=t><textarea id=a></textarea><select id=s></select>"
         u"<input id=c type=checkbox><button id=b>x</button>");
  dom::PseudoKey key(dom::PseudoId::Before);
  EXPECT_TRUE(p.el("t").pseudoElementLayoutObject(key) == nullptr);
  EXPECT_TRUE(p.el("a").pseudoElementLayoutObject(key) == nullptr);
  EXPECT_TRUE(p.el("s").pseudoElementLayoutObject(key) == nullptr);
  EXPECT_TRUE(p.el("c").pseudoElementLayoutObject(key) != nullptr);
  EXPECT_TRUE(p.el("b").pseudoElementLayoutObject(key) != nullptr);
}

TEST(LayoutTreeUpdate, RootDisplayToggle) {
  Page p(u"<!doctype html><body>x");
  dom::Element& root = *p.doc->documentElement();
  root.setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:none"));
  p.update();
  EXPECT_TRUE(p.view->firstChild() == nullptr);
  p.view->layout();
  root.removeAttribute(dom::QualifiedName::attribute(AtomicString("style")));
  p.update();
  EXPECT_TRUE(p.view->firstChild() && p.view->firstChild()->isDocumentElement());
  EXPECT_EQ(p.dump(), "Text \"x\"\n");
}

TEST(LayoutTreeUpdate, SameResultAsFullRebuild) {
  // Whatever a series of mutations does, the incremental tree equals a fresh build.
  Page p(u"<!doctype html><style>.b{display:block}.i{display:inline}.f{float:right}.c{display:contents}.n{display:none}"
         u".l{display:list-item}.b::before{content:'B'}.c::before{content:'C'}.c::after{content:'D'}</style><body><div id=r>a<b id=b>b</b> <i id=i>c</i><div id=d>d</div> e</div>");
  const char* classes[] = {"b", "i", "f", "c", "n", "l", ""};
  const char* ids[] = {"b", "i", "d"};
  unsigned seed = 12345;
  ExceptionState es;
  for (int step = 0; step < 300; ++step) {
    seed = seed * 1103515245 + 12345;
    const char* id = ids[(seed >> 8) % 3];
    switch ((seed >> 16) % 4) {
      case 0: case 1:
        p.el(id).setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString(classes[(seed >> 20) % 7]));
        break;
      case 2:
        p.el("r").insertBefore(&p.el(id), p.el(ids[(seed >> 22) % 3]).nextSibling(), es);
        break;
      default:
        p.el("r").insertBefore(p.doc->createTextNode(String((seed >> 24) % 2 ? u" " : u"t")), &p.el(id), es);
        break;
    }
    p.update();
    const std::string incremental = p.dump("r");
    p.view->treeBuilder().rebuildAll(*p.doc);
    ASSERT_EQ(incremental, p.dump("r")) << "step " << step;
  }
}

TEST(LayoutTreeUpdate, RandomMutationsMatchAFullRebuild) {
  // Nested elements, generated content, list items, first letters, the top layer, slots, moves, text and white space. The
  // trees are compared every few steps, so that what one step leaves behind can trip a later one. Swept over 4,000 runs
  // when the builder last changed; `run` is the only seed, so widen the loop to repeat that.
  const std::u16string markup =
      u"<!doctype html><style>.b{display:block}.i{display:inline}.f{float:left}.c{display:contents}.n{display:none}.a{position:absolute}"
      u".l{display:list-item}.ib{display:inline-block}.fx{display:flex}.p{white-space:pre}.m{list-style-position:inside}"
      u".g::before{content:'G' counter(x)}.g::after{content:'H'}.t{counter-increment:x}.ln{list-style-type:none}.ld{list-style-type:decimal}"
      u".li{list-style-image:linear-gradient(red,blue)}.lp::before{content:'P';display:list-item}#e3::first-letter,#e5::first-letter,#e7::first-letter,#e9::first-letter,#e10::first-letter,#e12::first-letter{color:red}"
      u"::backdrop{display:block}</style><body>"
      u"<div id=r>a <b id=e0>b<i id=e1> c </i></b> <i id=e2>\"</i><div id=e3>d<span id=e4>e</span> </div> f<p id=e5> g</p><dialog id=e6>h<q id=e7>j</q></dialog>"
      u"<dialog id=e8><span id=e9>k</span></dialog><ul id=e10><li id=e11>l</li> <li id=e12> m</li></ul></div>";
  const char* classes[] = {"", "b", "i", "f", "c", "n", "a", "l", "ib", "fx", "p", "m", "g", "t", "c g", "b g", "l g", "f g", "i g t", "l m g", "ln", "ld", "li", "l ln", "l ld", "l li", "ln li", "lp", "lp m", "lp ln", "lp li", "c lp"};
  const int kElements = 13;
  std::vector<std::string> ids;
  for (int i = 0; i < kElements; ++i) ids.push_back("e" + std::to_string(i));
  for (unsigned run = 1; run <= 16; ++run) {
    Page p(markup);
    {  // Slots: elements leave and enter the flat tree without any removal.
      ExceptionState es;
      dom::ShadowRootInit init;
      RefPtr<dom::ShadowRoot> root = p.el("e3").attachShadow(init, es);
      RefPtr<dom::Element> named = p.doc->createElement(AtomicString("slot"), es);
      named->setAttribute(dom::QualifiedName::attribute(AtomicString("name")), AtomicString("s"));
      root->appendChild(named, es);
      root->appendChild(p.doc->createElement(AtomicString("slot"), es), es);
      p.update();
    }
    unsigned seed = run * 2654435761u;
    auto random = [&](unsigned n) {
      seed = seed * 1103515245 + 12345;
      return (seed >> 12) % n;
    };
    auto cls = dom::QualifiedName::attribute(AtomicString("class"));
    for (int step = 0; step < 150; ++step) {
      ExceptionState es;
      dom::Element& e = p.el(ids[random(kElements)].c_str());
      dom::Element& other = p.el(ids[random(kElements)].c_str());
      switch (random(12)) {
        case 0: case 1: case 2: case 3:
          e.setAttribute(cls, AtomicString(classes[random(sizeof(classes) / sizeof(classes[0]))]));
          break;
        case 4:
          if (!other.contains(&e)) e.parentNode()->insertBefore(&other, &e, es);
          break;
        case 5:
          if (!e.contains(&other)) other.appendChild(&e, es);
          break;
        case 6: {
          static const char16_t* const kTexts[] = {u" ", u"t", u"\"", u"(", u"\xA0", u"\n", u"x y"};
          e.parentNode()->insertBefore(p.doc->createTextNode(String(kTexts[random(7)])), &e, es);
          break;
        }
        case 7:
          p.doc->addToTopLayer(e);
          break;
        case 8:
          p.doc->removeFromTopLayer(e);
          break;
        case 9: {
          static const char* const kSlots[] = {"s", "x", ""};
          e.setAttribute(dom::QualifiedName::attribute(AtomicString("slot")), AtomicString(kSlots[random(3)]));
          break;
        }
        case 10:
          if (!e.contains(&p.el("e3"))) p.el("e3").appendChild(&e, es);
          break;
        default:
          if (dom::Node* c = e.firstChild(); c && c->isTextNode()) {
            RefPtr<dom::Node> keep(c);
            e.removeChild(*c, es);
          }
          break;
      }
      p.update();
      if (step % 3) continue;
      const std::string incremental = p.dumpView();
      p.view->treeBuilder().rebuildAll(*p.doc);
      ASSERT_EQ(incremental, p.dumpView()) << "run " << run << " step " << step;
    }
  }
}

// --- dirty bits and the destruction invariant ---------------------------------------------------------------------

TEST(LayoutObjectBits, SetStyleMapsDifferenceToDirtyBits) {
  Page p(u"<!doctype html><body><div id=a>t</div>");
  p.view->layout();
  LayoutObject& o = p.obj("a");
  auto s = o.styleRef();
  EXPECT_FALSE(o.needsLayout());
  EXPECT_FALSE(o.parent()->childNeedsLayout());
  o.clearNeedsPaint();
  o.clearIntrinsicSizesDirty();

  style::StyleDifference paint;
  paint.paint = true;
  o.setStyle(s, paint);
  EXPECT_TRUE(o.needsPaint());
  EXPECT_FALSE(o.needsLayout());
  o.clearNeedsPaint();

  for (auto set : {+[](style::StyleDifference& d) { d.textOrColor = true; }, +[](style::StyleDifference& d) { d.composite = true; },
                   +[](style::StyleDifference& d) { d.visualOverflow = true; }, +[](style::StyleDifference& d) { d.zIndex = true; }}) {
    style::StyleDifference d;
    set(d);
    o.setStyle(s, d);
    EXPECT_TRUE(o.needsPaint());
    EXPECT_FALSE(o.needsLayout());
    o.clearNeedsPaint();
  }

  style::StyleDifference moved;
  moved.positionedMovementOnly = true;
  o.setStyle(s, moved);
  EXPECT_TRUE(o.needsLayout());
  EXPECT_TRUE(o.parent()->childNeedsLayout());
  EXPECT_FALSE(o.intrinsicSizesDirty());
  p.view->layout();

  style::StyleDifference layout;
  layout.layout = true;
  o.setStyle(s, layout);
  EXPECT_TRUE(o.needsLayout());
  EXPECT_TRUE(o.intrinsicSizesDirty());
}

TEST(LayoutObjectBits, DestructionInvariant) {
  Page p(u"<!doctype html><body><div id=c><div id=a>t</div><span id=s>u</span></div><div id=other>o</div>");
  p.view->layout();
  auto& container = static_cast<LayoutBox&>(p.obj("c"));
  auto& other = static_cast<LayoutBox&>(p.obj("other"));
  EXPECT_TRUE(container.firstFragment() != nullptr);
  EXPECT_FALSE(container.needsLayout());
  ExceptionState es;
  p.el("a").remove();  // synchronous: LayoutDetachClient, no recalc in between
  EXPECT_TRUE(p.el("c").firstChild() != nullptr);
  // The whole container chain lost its fragments and is dirty; siblings keep theirs.
  EXPECT_TRUE(container.firstFragment() == nullptr);
  EXPECT_TRUE(container.needsLayout());
  EXPECT_TRUE(static_cast<LayoutBox&>(*p.doc->body()->layoutObject()).firstFragment() == nullptr);
  EXPECT_TRUE(p.view->rootFragment() == nullptr);
  EXPECT_TRUE(other.firstFragment() != nullptr);
  p.view->layout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(LayoutObjectBits, LayoutTextGenericBehaviour) {
  Page p(u"<!doctype html><body><div id=a>t</div>");
  p.view->layout();
  auto& text = static_cast<LayoutText&>(*p.el("a").firstChild()->layoutObject());
  text.clearNeedsLayout();
  text.setText(String(u"t"), false);
  EXPECT_FALSE(text.needsLayout());
  text.setText(String(u"t"), true);
  EXPECT_TRUE(text.needsLayout());
  EXPECT_TRUE(text.parent()->childNeedsLayout());
  EXPECT_FALSE(text.isWhitespaceOnly());
}

TEST(LayoutObjectBits, EstablishesFormattingContextFromTypedStyle) {
  Page p(u"<!doctype html><style>.m{column-count:2}.w{column-width:100px}.cs{contain:style}.cp{contain:paint}.f{display:flow-root}"
         u".o{overflow:hidden}</style><body><div id=m class=m></div><div id=w class=w></div><div id=cs class=cs></div>"
         u"<div id=cp class=cp></div><div id=f class=f></div><div id=o class=o></div><div id=n></div>");
  auto fc = [&](const char* id) { return static_cast<LayoutBox&>(p.obj(id)).establishesNewFormattingContext(); };
  EXPECT_TRUE(fc("m"));
  EXPECT_TRUE(fc("w"));
  EXPECT_FALSE(fc("cs"));
  EXPECT_TRUE(fc("cp"));
  EXPECT_TRUE(fc("f"));
  EXPECT_TRUE(fc("o"));
  EXPECT_FALSE(fc("n"));
}

TEST(LayoutObjectBits, ContainingBlocks) {
  Page p(u"<!doctype html><style>#r{position:relative}#a,#b{position:absolute}#f{position:fixed}#t{transform:translateX(1px)}"
         u"#cl{contain:layout}#g{filter:blur(1px)}</style><body><div id=r><div><div id=a></div></div></div>"
         u"<div id=t><div id=f></div><div id=b></div></div><div id=cl><div id=f2 style=position:fixed></div></div>"
         u"<div id=g><div id=f3 style=position:fixed></div></div><div id=f4 style=position:fixed></div>");
  EXPECT_TRUE(p.obj("a").containingBlock() == &p.obj("r"));
  EXPECT_TRUE(p.obj("f").containingBlock() == &p.obj("t"));
  EXPECT_TRUE(p.obj("b").containingBlock() == &p.obj("t"));
  EXPECT_TRUE(p.obj("f2").containingBlock() == &p.obj("cl"));
  EXPECT_TRUE(p.obj("f3").containingBlock() == &p.obj("g"));
  EXPECT_TRUE(p.obj("f4").containingBlock() == p.view.get());
}

// --- hostile input ----------------------------------------------------------------------------------------------

TEST(LayoutTreeHostile, VeryDeepTreesAreCutOff) {
  // A script builds what no parser would. Everything is on a flat stack or capped.
  Page p(u"<!doctype html><body><div id=top>");
  ExceptionState es;
  dom::Element* parent = &p.el("top");
  for (int i = 0; i < 3000; ++i) {
    RefPtr<dom::Element> child = p.doc->createElement(AtomicString(i % 2 ? "span" : "div"), es);
    parent->appendChild(child, es);
    parent = child.get();
  }
  p.update();
  int depth = 0;
  for (const LayoutObject* o = &p.obj("top"); o; o = o->firstChild()) ++depth;
  EXPECT_TRUE(depth <= 2 * LayoutTreeBuilder::kMaxTreeDepth);  // each level may add one anonymous block
  EXPECT_TRUE(depth > 900);
  p.view->layout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
  p.view->treeBuilder().rebuildAll(*p.doc);
  // Removal of the whole chain, with every element in display: none or contents: no recursion either.
  p.el("top").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("display:none"));
  p.update();
  EXPECT_TRUE(p.el("top").layoutObject() == nullptr);
}

TEST(LayoutTreeHostile, NoRecursionWithDeepContents) {
  Page p(u"<!doctype html><style>.c{display:contents}</style><body><div id=top>");
  ExceptionState es;
  dom::Element* parent = &p.el("top");
  for (int i = 0; i < 3000; ++i) {
    RefPtr<dom::Element> child = p.doc->createElement(AtomicString("div"), es);
    child->setAttribute(dom::QualifiedName::attribute(AtomicString("class")), AtomicString("c"));
    parent->appendChild(child, es);
    parent = child.get();
  }
  parent->appendChild(p.doc->createTextNode(String(u"leaf")), es);
  p.update();
  p.el("top").remove();
  p.update();
}

TEST(LayoutTreeHostile, CounterExtremes) {
  std::u16string css = u"<!doctype html><style>@counter-style huge{system:symbolic;symbols:a}@counter-style big{system:additive;additive-symbols:1 a}"
                       u"@counter-style pad{system:extends decimal;pad:999999999 'x'}#h::before{content:counter(n,huge)}#i::before{content:counter(n,big)}"
                       u"#j::before{content:counter(n,pad)}#k{counter-reset:n 2147483647;counter-increment:n 2147483647}#k::before{content:counter(n)}"
                       u"@counter-style ea{system:additive;additive-symbols:1 ''}@counter-style es{system:symbolic;symbols:''}"
                       u"#ea::before{content:counter(n,ea)}#es::before{content:counter(n,es)}"
                       u"#l{counter-reset:n -2147483648;counter-increment:n -2147483648}#l::before{content:counter(n)}"
                       u"</style><body style='counter-reset:n 2147483647'><div id=h></div><div id=i></div><div id=j></div><div id=k></div><div id=l></div><div id=ea></div><div id=es></div>";
  Page p(css);
  // Representations longer than Blink's limit fall back to decimal instead of allocating.
  EXPECT_EQ(p.before("h"), std::string("2147483647"));
  EXPECT_EQ(p.before("i"), std::string("2147483647"));
  EXPECT_EQ(p.before("j"), std::string("2147483647"));
  EXPECT_EQ(p.before("k"), std::string("2147483647"));
  EXPECT_EQ(p.before("l"), std::string("-2147483648"));
  // An empty symbol costs nothing to repeat, so only the count can stop it; Chrome's limit applies to the count.
  EXPECT_EQ(p.before("ea"), std::string("2147483647"));
  EXPECT_EQ(p.before("es"), std::string("2147483647"));
}

TEST(LayoutTreeHostile, LongCounterResetLists) {
  // Thousands of names on hundreds of siblings: linear per element, and the walk gives up rather than fill memory.
  std::u16string names;
  for (int i = 0; i < 2000; ++i) names += u"c" + std::u16string(1, char16_t(u'a' + i % 26)) + std::u16string(1, char16_t(u'a' + i / 26 % 26)) + u" ";
  std::u16string page = u"<!doctype html><style>ol{counter-reset:" + names + u"}li::before{content:counter(caa)}</style><body>";
  for (int i = 0; i < 300; ++i) page += u"<ol><li>a</li><li>b</li></ol>";
  Page p(page);
  EXPECT_TRUE(p.view->firstChild() != nullptr);
}

TEST(LayoutTreeHostile, RubyAndMalformedStructureLayOut) {
  Page p(u"<!doctype html><body><ruby>a<rt>b</rt></ruby><table><td>c<caption>d</table><span><table><tr><td>e</table></span>"
         u"<select><option>x</select><math><mi>y</mi></math><svg><g><text>z</text></g></svg><fieldset><legend>l</legend>m</fieldset>"
         u"<frameset><frame></frameset><marquee>n</marquee><details><summary>o</summary>p</details>");
  p.view->layout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

// --- counters ------------------------------------------------------------------------------------------------------

TEST(CounterStyles, MatchChromeTable) {
  // tests/probes/layout-tree/counter_table.chrome.json: {style: {value: marker text}} from Chrome's layout objects, for
  // every predefined style of CSS Counter Styles 3 §6-§7 (and Chrome's extras) at about 170 values.
  std::ifstream file(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-tree/counter_table.chrome.json");
  ASSERT_TRUE(file.good());
  std::stringstream text;
  text << file.rdbuf();
  std::string error;
  std::optional<JsonValue> table = JsonValue::parse(text.str(), &error);
  ASSERT_TRUE(table.has_value()) << error;
  CounterStyleRegistry registry;
  size_t compared = 0;
  for (const auto& [name, values] : table->asObject()) {
    ASSERT_TRUE(predefinedCounterStyle(AtomicString(name.c_str())) != nullptr) << name;
    const CounterStyle& style = registry.find(AtomicString(name.c_str()));
    for (const char* mandated : {"1", "7", "49", "3999", "-5"}) EXPECT_TRUE(values.has(mandated)) << name << " " << mandated;
    for (const auto& [value, expected] : values.asObject()) {
      EXPECT_EQ(style.markerText(std::stoi(value), registry).toUtf8(), expected.asString()) << name << " at " << value;
      ++compared;
    }
  }
  EXPECT_TRUE(table->asObject().size() >= 61u);
  EXPECT_TRUE(compared > 10000u);
}

TEST(CounterStyles, MarkerAndCounterTextsAtTheMandatedValues) {
  // Through the page: the same values reach a ::marker and a counter(), which has no prefix or suffix.
  Page p(u"<!doctype html><style>#c::before{content:counter(x,lower-roman) '|' counter(x,cjk-decimal) '|' counter(x,ethiopic-numeric) '|' "
         u"counter(x,simp-chinese-formal)}</style><body><ol start=3999 style='list-style-type:upper-roman'><li id=m>t</li></ol>"
         u"<ol start=-5 style='list-style-type:japanese-informal'><li id=n>t</li></ol><div id=c style='counter-reset:x 49'></div>");
  EXPECT_EQ(p.marker("m"), std::string("MMMCMXCIX. "));
  EXPECT_EQ(p.marker("n"), std::string("\xE3\x83\x9E\xE3\x82\xA4\xE3\x83\x8A\xE3\x82\xB9\xE4\xBA\x94\xE3\x80\x81"));
  EXPECT_EQ(p.before("c"), std::string("xlix|\xE5\x9B\x9B\xE4\xB9\x9D|\xE1\x8D\xB5\xE1\x8D\xB1|\xE8\x82\x86\xE6\x8B\xBE\xE7\x8E\x96"));
}

TEST(CounterStyles, CounterStyleRules) {
  // Expected values are Chrome 156's (tests/probes/layout-tree/behaviours-1.html).
  Page p(u"<!doctype html><style>@counter-style cs1{system:fixed 3;symbols:a b;suffix:'> ';prefix:'<';fallback:lower-roman}"
         u"@counter-style cs2{system:additive;additive-symbols:10 X,5 V,1 I;negative:'(' ')'}@counter-style cs3{system:extends decimal;pad:3 '0';range:1 2}"
         u"@counter-style cs4{system:alphabetic;symbols:a b}@counter-style cs5{system:symbolic;symbols:a b}@counter-style cs6{system:numeric;symbols:'0' '1';negative:'~'}"
         u"@counter-style cs7{system:cyclic;symbols:a b;fallback:cs7}@counter-style cs8{system:extends cs8}@counter-style cs9{system:extends cs10}"
         u"@counter-style cs10{system:extends cs9}@counter-style cs11{system:additive;additive-symbols:0 z,1 o}@counter-style cs12{system:fixed;symbols:p q;fallback:cs13}"
         u"@counter-style cs13{system:fixed;symbols:r;fallback:cs12}@counter-style cs14{system:extends lower-alpha;suffix:'] ';prefix:'['}</style><body>"
         u"<ol style=list-style-type:cs1><li id=a1>t</li><li id=a2>t</li><li id=a3>t</li></ol>"
         u"<ol style=list-style-type:cs2 start=-3><li id=b1>t</li></ol><ol style=list-style-type:cs2 start=17><li id=b2>t</li></ol>"
         u"<ol style=list-style-type:cs2 start=0><li id=b3>t</li></ol>"
         u"<ol style=list-style-type:cs3><li id=c1>t</li><li id=c2>t</li><li id=c3>t</li></ol>"
         u"<ol style=list-style-type:cs4 start=0><li id=d0>t</li><li id=d1>t</li><li id=d2>t</li><li id=d3>t</li></ol>"
         u"<ol style=list-style-type:cs5 start=0><li id=e0>t</li><li id=e1>t</li><li id=e2>t</li><li id=e3>t</li></ol>"
         u"<ol style=list-style-type:cs6 start=-2><li id=f0>t</li><li id=f1>t</li><li id=f2>t</li><li id=f3>t</li></ol>"
         u"<ol style=list-style-type:cs7 start=-1><li id=g>t</li></ol><ol style=list-style-type:cs8 start=3><li id=h>t</li></ol>"
         u"<ol style=list-style-type:cs9 start=3><li id=i>t</li></ol><ol style=list-style-type:cs11><li id=j>t</li></ol>"
         u"<ol style=list-style-type:cs12 start=5><li id=k>t</li></ol><ol style=list-style-type:cs14 start=2><li id=l>t</li></ol>"
         u"<ol style=list-style-type:nonexistent start=5><li id=m>t</li></ol>");
  EXPECT_EQ(p.marker("a1"), std::string("<i> "));
  EXPECT_EQ(p.marker("a2"), std::string("<ii> "));
  EXPECT_EQ(p.marker("a3"), std::string("<a> "));
  EXPECT_EQ(p.marker("b1"), std::string("-3. "));
  EXPECT_EQ(p.marker("b2"), std::string("XVII. "));
  EXPECT_EQ(p.marker("b3"), std::string("0. "));
  EXPECT_EQ(p.marker("c1"), std::string("001. "));
  EXPECT_EQ(p.marker("c2"), std::string("002. "));
  EXPECT_EQ(p.marker("c3"), std::string("3. "));
  EXPECT_EQ(p.marker("d0"), std::string("0. "));
  EXPECT_EQ(p.marker("d1"), std::string("a. "));
  EXPECT_EQ(p.marker("d2"), std::string("b. "));
  EXPECT_EQ(p.marker("d3"), std::string("aa. "));
  EXPECT_EQ(p.marker("e0"), std::string("0. "));
  EXPECT_EQ(p.marker("e1"), std::string("a. "));
  EXPECT_EQ(p.marker("e2"), std::string("b. "));
  EXPECT_EQ(p.marker("e3"), std::string("aa. "));
  EXPECT_EQ(p.marker("f0"), std::string("~10. "));
  EXPECT_EQ(p.marker("f1"), std::string("~1. "));
  EXPECT_EQ(p.marker("f2"), std::string("0. "));
  EXPECT_EQ(p.marker("f3"), std::string("1. "));
  EXPECT_EQ(p.marker("g"), std::string("a. "));
  EXPECT_EQ(p.marker("h"), std::string("3. "));
  EXPECT_EQ(p.marker("i"), std::string("3. "));
  EXPECT_EQ(p.marker("j"), std::string("1. "));  // weights not descending: the rule is invalid, so decimal
  EXPECT_EQ(p.marker("k"), std::string("5. "));  // a fallback cycle ends in decimal
  EXPECT_EQ(p.marker("l"), std::string("[b] "));
  EXPECT_EQ(p.marker("m"), std::string("5. "));
}

TEST(CounterStyles, ListStyleStringsAndSymbols) {
  Page p(u"<!doctype html><body><ul><li id=a style='list-style-type:\"abc\"'>t</li><li id=b style='list-style-type:symbols(cyclic \"*\" \"+\")'>t</li>"
         u"<li id=c style='list-style-type:symbols(numeric \"a\" \"b\")'>t</li><li id=d style='list-style-type:symbols(\"x\")'>t</li>"
         u"<li id=e style='list-style-type:symbols(alphabetic \"x\" \"y\")'>t</li><li id=f style='list-style-type:symbols(fixed \"x\")'>t</li></ul>");
  EXPECT_EQ(p.marker("a"), std::string("abc"));
  EXPECT_EQ(p.marker("b"), std::string("+ "));
  EXPECT_EQ(p.marker("c"), std::string("bb "));
  EXPECT_EQ(p.marker("d"), std::string("xxxx "));
  EXPECT_EQ(p.marker("e"), std::string("yx "));
  EXPECT_EQ(p.marker("f"), std::string("6 "));  // out of range: decimal, with the suffix symbols() has
}

TEST(Counters, ListItemOrdinalsAreChromes) {
  // behaviours-1.html, values read from Chrome 156.
  Page p(u"<!doctype html><style>.cl::before{content:counter(list-item)}</style><body>"
         u"<ol><li id=a1 style='counter-increment:list-item 5' class=cl>t</li><li id=a2 class=cl>t</li></ol>"
         u"<ol style='counter-reset:list-item 10'><li id=b1 class=cl>t</li><li id=b2 class=cl>t</li></ol>"
         u"<ol><li id=c1 class=cl>t</li><li id=c2 style='counter-set:list-item 7' class=cl>t</li><li id=c3 class=cl>t</li></ol>"
         u"<ol start=5><li id=d1 class=cl>t</li><li id=d2 value=20 class=cl>t</li><li id=d3 class=cl>t</li></ol>"
         u"<ol reversed><li id=e1 class=cl>t</li><li id=e2 class=cl>t</li><li id=e3 class=cl>t</li></ol>"
         u"<ol reversed start=10><li id=f1 class=cl>t</li><li id=f2 class=cl>t</li></ol>"
         u"<ol><li id=g1 hidden>x</li><li id=g2>t</li><li id=g3 style=display:none>x</li><li id=g4 style=display:contents>x</li><li id=g5>t</li></ol>"
         u"<ol reversed><li id=h1>t</li><li id=h2 style=display:none>x</li><li id=h3>t</li></ol>"
         u"<ol reversed start=0><li id=h4>t</li><li id=h5>t</li></ol><ol reversed><li id=h6 value=10>t</li><li id=h7>t</li></ol>"
         u"<ol><li id=j1 value=-3>t</li><li id=j2>t</li><li id=j3 value=abc>t</li></ol>");
  auto both = [&](const char* id) { return p.before(id) + "|" + p.marker(id); };
  EXPECT_EQ(both("a1"), std::string("5|5. "));
  EXPECT_EQ(both("a2"), std::string("6|6. "));
  EXPECT_EQ(both("b1"), std::string("11|1. "));  // the marker ignores a list-item reset
  EXPECT_EQ(both("b2"), std::string("12|2. "));
  EXPECT_EQ(both("c1"), std::string("1|1. "));
  EXPECT_EQ(both("c2"), std::string("7|7. "));
  EXPECT_EQ(both("c3"), std::string("8|8. "));
  EXPECT_EQ(both("d1"), std::string("5|5. "));
  EXPECT_EQ(both("d2"), std::string("6|20. "));  // the counter ignores value
  EXPECT_EQ(both("d3"), std::string("7|21. "));
  EXPECT_EQ(both("e1"), std::string("0|3. "));
  EXPECT_EQ(both("e2"), std::string("-1|2. "));
  EXPECT_EQ(both("e3"), std::string("-2|1. "));
  EXPECT_EQ(both("f1"), std::string("10|10. "));
  EXPECT_EQ(both("f2"), std::string("9|9. "));
  EXPECT_EQ(p.marker("g2"), std::string("1. "));
  EXPECT_EQ(p.marker("g5"), std::string("2. "));
  EXPECT_EQ(p.marker("h1"), std::string("2. "));
  EXPECT_EQ(p.marker("h3"), std::string("1. "));
  EXPECT_EQ(p.marker("h4"), std::string("0. "));
  EXPECT_EQ(p.marker("h5"), std::string("-1. "));
  EXPECT_EQ(p.marker("h6"), std::string("10. "));
  EXPECT_EQ(p.marker("h7"), std::string("9. "));
  EXPECT_EQ(p.marker("j1"), std::string("-3. "));
  EXPECT_EQ(p.marker("j2"), std::string("-2. "));
  EXPECT_EQ(p.marker("j3"), std::string("-1. "));
  EXPECT_EQ(markerTextFor(p.obj("d2")).toUtf8(), std::string("20. "));
  EXPECT_EQ(counterText(p.obj("d2"), AtomicString("list-item"), AtomicString("decimal")).toUtf8(), std::string("6"));
}

TEST(Counters, EnclosingListsAndImplicitReset) {
  Page p(u"<!doctype html><style>ol,ul,menu,dir,div{list-style-type:decimal}.cl::before{content:counter(list-item)}"
         u".cc::before{content:counters(list-item,'.')}</style><body>"
         u"<menu><li id=a1>a<div><li id=a2>b</li></div></li><li id=a3>c</li></menu>"
         u"<dir><li id=b1>a<div><li id=b2>b</li></div></li><li id=b3>c</li></dir>"
         u"<ul><li id=c1 class=cc>a<ul><li id=c2 class=cc>b</li></ul></li><li id=c3 value=7 class=cc>c</li><li id=c4 class=cc>d</li></ul>"
         u"<div id=x><span class=cl id=d0></span><menu><li class=cl id=d1>a</li></menu><span class=cl id=d2></span>"
         u"<dir><li class=cl id=d3>a</li></dir><span class=cl id=d4></span><ol start=4><li class=cl id=d7>a</li></ol><span class=cl id=d8></span></div>"
         u"<div id=y><div style=display:list-item id=i1 class=cl>t</div><p style=display:list-item id=i2 class=cl>t</p>"
         u"<div><div style=display:list-item id=i3 class=cl>t</div></div></div>"
         u"<ol><div><li id=j2 class=cl>t</li></div><li id=j3 class=cl>t</li></ol>"
         u"<ol><div style=display:list-item id=u1>d</div><li id=u2>t</li><p style=display:list-item id=u3>t<span style=display:list-item id=u4>t</span></p><li id=u5>t</li></ol>");
  EXPECT_EQ(p.marker("a2"), std::string("2. "));
  EXPECT_EQ(p.marker("a3"), std::string("3. "));
  EXPECT_EQ(p.marker("b2"), std::string("2. "));
  EXPECT_EQ(p.marker("b3"), std::string("3. "));
  EXPECT_EQ(p.before("c2"), std::string("1.1"));
  EXPECT_EQ(p.before("c3"), std::string("2"));
  EXPECT_EQ(p.marker("c3"), std::string("7. "));
  EXPECT_EQ(p.marker("c4"), std::string("8. "));
  // An ended list's counter stays visible to what follows while no outer counter hides it (§4.4 "inherit").
  EXPECT_EQ(p.before("d0"), std::string("3"));
  EXPECT_EQ(p.before("d1"), std::string("1"));
  EXPECT_EQ(p.before("d2"), std::string("3"));
  EXPECT_EQ(p.before("d3"), std::string("1"));
  EXPECT_EQ(p.before("d4"), std::string("3"));
  EXPECT_EQ(p.before("d7"), std::string("4"));
  EXPECT_EQ(p.before("d8"), std::string("3"));
  // Only an HTML <li> increments implicitly; every list item takes an ordinal.
  EXPECT_EQ(p.before("i1"), std::string("3"));
  EXPECT_EQ(p.marker("i1"), std::string("1. "));
  EXPECT_EQ(p.marker("i2"), std::string("2. "));
  EXPECT_EQ(p.marker("i3"), std::string("1. "));
  EXPECT_EQ(p.marker("j2"), std::string("1. "));
  EXPECT_EQ(p.marker("j3"), std::string("2. "));
  EXPECT_EQ(p.marker("u1"), std::string("1. "));
  EXPECT_EQ(p.marker("u2"), std::string("2. "));
  EXPECT_EQ(p.marker("u3"), std::string("3. "));
  EXPECT_EQ(p.marker("u4"), std::string("4. "));
  EXPECT_EQ(p.marker("u5"), std::string("5. "));
}

TEST(Counters, ScopesResetIncrementSet) {
  Page p(u"<!doctype html><style>#n1{counter-reset:q} #n1 b::before{content:counters(q,'.')} .inc{counter-increment:q} .res{counter-reset:q 5}"
         u".u::before{content:counter(un)} .u2::before{content:counters(un2,'.')} .yy::before{content:counter(n)' 'counter(m)} .zz::before{content:counter(z)}"
         u"#u1::before{content:counter(z)}</style><body>"
         u"<div id=n1><b id=n2 class=inc>x</b><b id=n3 class=res>x</b><b id=n4 class=inc>x<b id=n5 class=res>x</b><b id=n6 class=inc>x</b></b><b id=n7>x</b></div>"
         u"<div><span id=p1 class=u></span><span style=counter-increment:un id=p2 class=u></span></div>"
         u"<div><div id=q0 style=counter-increment:un2><span id=q1 class=u2></span></div><span id=q2 class=u2></span></div>"
         u"<div style='counter-reset:z 1'><span style='display:none;counter-increment:z 100'></span><span style='display:contents;counter-increment:z 10'>"
         u"<span id=u1 style=counter-increment:z></span></span><span id=u2 class=zz></span><img style='counter-increment:z 1000' id=u3><span id=u4 class=zz></span></div>"
         u"<div style='counter-reset:n 2 n 3 m;counter-increment:n n m 2 m;counter-set:m 9 m 10' id=y0><span id=y1 class=yy></span></div>");
  EXPECT_EQ(p.before("n2"), std::string("1"));
  EXPECT_EQ(p.before("n3"), std::string("1.5"));
  EXPECT_EQ(p.before("n4"), std::string("2"));  // n3's counter is not inherited: the parent's set already has the name
  EXPECT_EQ(p.before("n5"), std::string("2.5"));
  EXPECT_EQ(p.before("n6"), std::string("3"));
  EXPECT_EQ(p.before("n7"), std::string("3"));
  EXPECT_EQ(p.before("p1"), std::string("0"));
  EXPECT_EQ(p.before("p2"), std::string("1"));
  EXPECT_EQ(p.before("q1"), std::string("1"));
  EXPECT_EQ(p.before("q2"), std::string("1"));
  EXPECT_EQ(p.before("u1"), std::string("2"));  // display: none and display: contents contribute nothing
  EXPECT_EQ(p.before("u2"), std::string("2"));
  EXPECT_EQ(p.before("u4"), std::string("1002"));
  EXPECT_EQ(p.before("y1"), std::string("5 10"));
  EXPECT_EQ(counterText(p.obj("n5"), AtomicString("q"), AtomicString("decimal"), String(u".")).toUtf8(), std::string("2.5"));
}

TEST(Counters, StyleContainment) {
  Page p(u"<!doctype html><style>.cs{contain:style;counter-increment:w 5}.cs::before{content:counter(w)}.w::before{content:'['counter(w)']'}"
         u".ww::before{content:'['counters(w,'.')']'}.rr{counter-reset:w 9}</style><body><div style='counter-reset:w 1'>"
         u"<div id=r1 class=cs><span id=r2 class=w style=counter-increment:w></span><span id=r2b class=ww style=counter-increment:w></span>"
         u"<span id=r2c class=ww style='counter-set:w 40'></span><span id=r2d class=ww></span><span id=r2e class='ww rr'></span>"
         u"<span id=r2f class=ww style=counter-increment:w></span></div><span id=r3 class=w></span></div>");
  EXPECT_EQ(p.before("r1"), std::string("6"));
  EXPECT_EQ(p.before("r2"), std::string("[1]"));
  EXPECT_EQ(p.before("r2b"), std::string("[6.2]"));
  EXPECT_EQ(p.before("r2c"), std::string("[6.40]"));
  EXPECT_EQ(p.before("r2d"), std::string("[6.40]"));
  EXPECT_EQ(p.before("r2e"), std::string("[6.9]"));
  EXPECT_EQ(p.before("r2f"), std::string("[6.10]"));
  EXPECT_EQ(p.before("r3"), std::string("[6]"));
}

TEST(Counters, MarkerTakesNoCounterProperties) {
  Page p(u"<!doctype html><style>.mk::marker{counter-increment:mm 3}.mk::before{content:counter(mm)}"
         u"li.after-m::after{content:counter(list-item,upper-roman)}</style><body><ul><li id=a class=mk>t</li></ul><ol start=3><li id=b class=after-m>t</li></ol>");
  EXPECT_EQ(p.before("a"), std::string("0"));
  EXPECT_EQ(p.generated("b", dom::PseudoId::After), std::string("III"));
}

TEST(Counters, RecomputedOnStructureChanges) {
  Page p(u"<!doctype html><body><ol id=o><li id=a>t</li><li id=b>t</li></ol>");
  ExceptionState es;
  RefPtr<dom::Element> li = p.doc->createElement(AtomicString("li"), es);
  p.el("o").insertBefore(li, &p.el("a"), es);
  p.update();
  EXPECT_EQ(p.marker("a"), std::string("2. "));
  EXPECT_EQ(p.marker("b"), std::string("3. "));
  li->remove();
  p.update();
  EXPECT_EQ(p.marker("b"), std::string("2. "));
  p.el("a").setAttribute(dom::QualifiedName::attribute(AtomicString("value")), AtomicString("9"));
  p.update();
  EXPECT_EQ(p.marker("b"), std::string("10. "));
  p.el("o").setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("list-style-type:upper-roman"));
  p.update();
  EXPECT_EQ(p.marker("a"), std::string("IX. "));
}

TEST(Counters, ListItemIncrementNeedsAListItem) {
  Page p(u"<!doctype html><style>.c::before{content:counter(list-item)}</style><body><ol><li id=a class=c style=display:block>x</li>"
         u"<li id=b class=c>x</li><li id=d class=c style=display:inline>x</li><li id=e class=c>x</li>"
         u"<li id=f class=c style=display:contents>x</li><li id=g class=c>x</li></ol>");
  EXPECT_EQ(p.before("a"), std::string("0"));
  EXPECT_EQ(p.before("b"), std::string("1"));
  EXPECT_EQ(p.before("d"), std::string("1"));
  EXPECT_EQ(p.before("e"), std::string("2"));
  EXPECT_EQ(p.before("f"), std::string("2"));
  EXPECT_EQ(p.before("g"), std::string("3"));
}

TEST(Counters, MarkerTextReadsTheMarkerBox) {
  Page p(u"<!doctype html><style>#b::marker{content:'M' counter(list-item)}#c{list-style-type:none}#d{list-style-type:'S'}</style><body>"
         u"<ol><li id=a>x</li><li id=b>x</li><li id=c>x</li><li id=d>x</li></ol>");
  EXPECT_EQ(markerTextFor(p.obj("a")).toUtf8(), std::string("1. "));
  EXPECT_EQ(markerTextFor(p.obj("b")).toUtf8(), std::string("M2"));
  EXPECT_EQ(markerTextFor(p.obj("c")).toUtf8(), std::string(""));
  EXPECT_EQ(markerTextFor(p.obj("d")).toUtf8(), std::string("S"));
}

TEST(LayoutTreeProbes, Behaviours4) {
  // tests/probes/layout-tree/behaviours-4.html as Chrome laid it out: ::first-letter across texts, generated content on
  // form controls, the language of quotes, list-item increments and empty counter symbols.
  auto read = [](const char* name) {
    std::ifstream file(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-tree/" + name);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
  };
  std::string error;
  std::optional<JsonValue> table = JsonValue::parse(read("behaviours-4.chrome.json"), &error);
  ASSERT_TRUE(table.has_value()) << error;
  std::map<std::string, std::map<std::string, std::string>> chrome;
  for (const JsonValue& entry : table->asArray())
    if (const std::string& pseudo = entry.get("pseudo").asString(); !pseudo.empty())
      chrome[entry.get("id").asString()][pseudo] += entry.get("text").asString();
  const std::string source = read("behaviours-4.html");
  const String decoded = String::fromUtf8(source);
  Page p(std::u16string(decoded.view()));
  struct Kind {
    const char* name;
    dom::PseudoId id;
  };
  const Kind kinds[] = {{"first-letter", dom::PseudoId::FirstLetter}, {"before", dom::PseudoId::Before},
                        {"after", dom::PseudoId::After}, {"marker", dom::PseudoId::Marker}};
  size_t compared = 0;
  for (dom::Node* n = p.doc->documentElement(); n; n = dom::NodeTraversal::next(*n)) {
    if (!n->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*n);
    const std::string id = e.idAttribute().string().toUtf8();
    if (id.empty()) continue;
    // Owned by layout-replaced-forms: the fallback content of a broken <img> and an <object>.
    if (id == "m1" || id == "m3" || id == "m4" || id == "e6" || id == "e7") continue;
    for (const Kind& kind : kinds) {
      if (id == "h33" && kind.id == dom::PseudoId::Marker) continue;  // the marker of an <li> without an id inside it
      const auto own = chrome[id].find(kind.name);
      EXPECT_EQ(p.generated(id.c_str(), kind.id), own == chrome[id].end() ? std::string("(none)") : own->second) << id << "::" << kind.name;
      ++compared;
    }
  }
  EXPECT_TRUE(compared > 700u);
}

TEST(Quotes, NestingDepthAndLanguages) {
  Page p(u"<!doctype html><style>.q2 q{quotes:'a' 'b' 'c' 'd'}.qq::before{content:open-quote}.qq::after{content:close-quote}"
         u".nq::before{content:no-open-quote}.nq2::before{content:no-close-quote}.xc::after{content:close-quote}.xo::before{content:open-quote}.cq{contain:style}</style><body>"
         u"<div class=q2><q id=v1>x<q id=v2>y<q id=v3>z</q></q></q></div><span id=v4 class=qq>m</span>"
         u"<span id=y0 class=nq></span><span id=y1 class=qq></span><span id=y2 class=nq2></span><span id=y3 class=qq></span>"
         u"<div><span class=qq id=s1><span class=cq id=s2><span class=qq id=s3></span><span id=s4 class=qq></span></span><span class=qq id=s5></span></span></div>"
         u"<span class=xc id=t1></span><span class=xo id=t3></span><span class=xc id=t4></span>"
         u"<div lang=fr><q id=f1>x<q id=f2>y</q></q></div><div lang=de-AT><q id=g1>x</q></div><div lang=pt-PT><q id=h1>x<q id=h2>y</q></q></div>"
         u"<div lang=xx><q id=i1>x</q></div><div lang=ZH-hant><q id=j1>x</q></div><div lang=ja><q id=k1 style=quotes:none>x</q></div>");
  auto after = [&](const char* id) { return p.generated(id, dom::PseudoId::After); };
  EXPECT_EQ(p.before("v1") + after("v1"), std::string("ab"));
  EXPECT_EQ(p.before("v2") + after("v2"), std::string("cd"));
  EXPECT_EQ(p.before("v3") + after("v3"), std::string("cd"));  // beyond the list: the last pair
  EXPECT_EQ(p.before("v4"), std::string("\xE2\x80\x9C"));
  EXPECT_EQ(p.before("y1"), std::string("\xE2\x80\x98"));
  EXPECT_EQ(p.before("y3"), std::string("\xE2\x80\x9C"));
  // Style containment: the depth changes inside stay inside.
  EXPECT_EQ(p.before("s1"), std::string("\xE2\x80\x9C"));
  EXPECT_EQ(p.before("s3"), std::string("\xE2\x80\x98"));
  EXPECT_EQ(p.before("s4"), std::string("\xE2\x80\x98"));
  EXPECT_EQ(p.before("s5"), std::string("\xE2\x80\x98"));
  // A close-quote at depth 0 shows nothing and does not go negative.
  EXPECT_EQ(after("t1"), std::string(""));
  EXPECT_EQ(p.before("t3"), std::string("\xE2\x80\x9C"));
  EXPECT_EQ(after("t4"), std::string("\xE2\x80\x9D"));
  EXPECT_EQ(p.before("f1"), std::string("\xC2\xAB"));
  EXPECT_EQ(p.before("f2"), std::string("\xC2\xAB"));
  EXPECT_EQ(p.before("g1"), std::string("\xE2\x80\x9E"));
  EXPECT_EQ(p.before("h1"), std::string("\xC2\xAB"));
  EXPECT_EQ(p.before("h2"), std::string("\xE2\x80\x9C"));
  EXPECT_EQ(p.before("i1"), std::string("\xE2\x80\x9C"));
  EXPECT_EQ(p.before("j1"), std::string("\xE3\x80\x8C"));
  EXPECT_EQ(p.before("k1"), std::string(""));
}

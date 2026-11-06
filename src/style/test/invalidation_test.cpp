// style-selectors-invalidation unit tests (WORKPLAN §6, docs/design/style.md §7, §7.1): how many elements are restyled
// after targeted mutations, with exact counts, and whether what was not restyled is still right.
//
// Counting: every resolved element gets a new ComputedStyle object, so a snapshot of the pointers tells exactly who was
// recalculated. dom marks the changed element LocalChange on every attribute change and the parent on every child list
// change (Element::didModifyAttribute, Node::insertBefore/removeChild), so those are in every count below; the rest is
// the invalidation sets' doing.
#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed_style.h"
#include "style/invalidation/rule_features.h"
#include "style/invalidation/style_invalidator.h"
#include "style/rule_set.h"
#include "style/selector/selector_checker.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::style;

namespace {

const dom::QualifiedName& classAttr() {
  static const dom::QualifiedName q = dom::QualifiedName::attribute("class");
  return q;
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  std::unordered_map<dom::Element*, std::shared_ptr<const ComputedStyle>> before;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("about:blank"));
    init.inertScripting = true;
    doc = dom::Document::create(init);
    html::DocumentParseOptions options;
    options.allowDeclarativeShadowRoots = true;
    html::parseDocument(*doc, markup.view(), options);
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    snapshot();
  }
  explicit Page(const char16_t* markup) : Page(String(markup)) {}
  ~Page() {
    before.clear();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  template <class F>
  void forEachElement(F&& f) {
    for (dom::Node* n = dom::ShadowIncludingTraversal::next(*doc, doc.get()); n; n = dom::ShadowIncludingTraversal::next(*n, doc.get())) {
      if (n->isElementNode()) f(static_cast<dom::Element&>(*n));
    }
  }
  void snapshot() {
    before.clear();
    forEachElement([&](dom::Element& e) { before[&e] = e.computedStyle(); });
  }
  // Runs recalc; the number of elements of the snapshot that got a new style (new elements do not count). Re-snapshots.
  size_t recalculated(std::vector<std::string>* names = nullptr) {
    engine->recalcStyle();
    size_t n = 0;
    forEachElement([&](dom::Element& e) {
      auto it = before.find(&e);
      if (it != before.end() && it->second != e.computedStyle()) {
        ++n;
        if (names) names->push_back(e.hasID() ? e.idAttribute().toUtf8() : "<" + e.localName().toUtf8() + ">");
      }
    });
    snapshot();
    return n;
  }
  std::string recalculatedNames() {
    std::vector<std::string> names;
    recalculated(&names);
    std::sort(names.begin(), names.end());
    std::string out;
    for (const std::string& s : names) out += (out.empty() ? "" : " ") + s;
    return out;
  }
  bool idle() const { return !engine->needsStyleRecalc(); }
  void toggle(dom::Element& e, const char* cls) {
    const AtomicString c(cls);
    std::vector<std::string> kept;
    bool had = false;
    for (const AtomicString& existing : e.classNames()) {
      if (existing == c) had = true;
      else kept.push_back(existing.toUtf8());
    }
    if (!had) kept.push_back(cls);
    std::string value;
    for (const std::string& k : kept) value += (value.empty() ? "" : " ") + k;
    e.setAttribute(classAttr(), AtomicString(String::fromUtf8(value)));
  }
  std::string order(const char* id) {
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*el(id), String(""));
    return d->getPropertyValue(String("order")).toUtf8();
  }
};

}  // namespace

// --- the counts of the brief ------------------------------------------------------------------------------------------

TEST(InvalidationCounts, ClassToggleUnderDescendantRule) {
  Page p(u"<!DOCTYPE html><style>.a .b { order: 1 }</style><div id=t><span id=b1 class=b></span><span id=c1></span>"
         u"<div id=d><span id=b2 class=b></span><span id=c2></span></div></div><div id=o><span id=b3 class=b></span></div>");
  p.toggle(*p.el("t"), "a");
  EXPECT_EQ(p.recalculatedNames(), "b1 b2 t");  // the toggled element and the .b below it
  EXPECT_EQ(p.order("b2"), "1");
  EXPECT_EQ(p.order("b3"), "0");
  // A class no rule mentions: only what dom marks.
  p.toggle(*p.el("t"), "zzz");
  EXPECT_EQ(p.recalculatedNames(), "t");
  // .b appearing below an existing .a: self.
  p.toggle(*p.el("c2"), "b");
  EXPECT_EQ(p.recalculatedNames(), "c2");
  EXPECT_EQ(p.order("c2"), "1");
  p.toggle(*p.el("t"), "a");
  EXPECT_EQ(p.recalculatedNames(), "b1 b2 c2 t");
  EXPECT_EQ(p.order("b2"), "0");
}

TEST(InvalidationCounts, NthChildInsertion) {
  Page p(u"<!DOCTYPE html><style>li:nth-child(odd) { order: 1 }</style><ul id=u><li id=a></li><li id=b></li><li id=c></li>"
         u"<li id=d></li><li id=e></li></ul><ul id=v><li id=x></li></ul>");
  ExceptionState es;
  RefPtr<dom::Element> n = p.doc->createElement(AtomicString("li"), es);
  p.el("u")->insertBefore(n, p.el("c"), es);
  EXPECT_EQ(p.recalculatedNames(), "c d e u");  // the parent (dom), the followers; the new element is new
  EXPECT_EQ(p.order("c"), "0");
  EXPECT_EQ(p.order("d"), "1");
  // At the end nothing else moves.
  RefPtr<dom::Element> m = p.doc->createElement(AtomicString("li"), es);
  p.el("u")->appendChild(m, es);
  EXPECT_EQ(p.recalculatedNames(), "u");
  // A sibling of another type: :nth-of-type does not depend on it, but the flag is coarse in the same way as Blink's.
  Page q(u"<!DOCTYPE html><style>li:nth-last-child(2) { order: 2 }</style><ul id=u><li id=a></li><li id=b></li><li id=c></li></ul>");
  EXPECT_EQ(q.order("b"), "2");
  RefPtr<dom::Element> k = q.doc->createElement(AtomicString("li"), es);
  q.el("u")->appendChild(k, es);
  EXPECT_EQ(q.recalculatedNames(), "a b c u");  // backward positional: everything before the change
  EXPECT_EQ(q.order("b"), "0");
  EXPECT_EQ(q.order("c"), "2");
}

TEST(InvalidationCounts, SiblingCombinatorsOnRemoval) {
  Page p(u"<!DOCTYPE html><style>.a + .b { order: 1 } .a ~ .c { order: 2 }</style><div id=t><i id=x></i><i id=a class=a></i>"
         u"<i id=b class=b></i><i id=c class=c></i><i id=n></i><i id=d class=c></i><i id=e class=b></i></div>");
  EXPECT_EQ(p.order("b"), "1");
  EXPECT_EQ(p.order("c"), "2");
  // Removing the .a: what follows it with a feature of either right-hand compound (one set per left feature, as in
  // Blink, so .e, a .b too far for +, comes along with the reach of ~); the parent (dom). Not #n.
  p.el("a")->remove();
  EXPECT_EQ(p.recalculatedNames(), "b c d e t");
  EXPECT_EQ(p.order("b"), "0");
  EXPECT_EQ(p.order("d"), "0");
  // Nothing relates to a plain sibling.
  p.el("x")->remove();
  EXPECT_EQ(p.recalculatedNames(), "t");
  // Class changes reach the same elements through the sets.
  p.toggle(*p.el("n"), "a");
  EXPECT_EQ(p.recalculatedNames(), "d e n");
  EXPECT_EQ(p.order("d"), "2");
}

TEST(InvalidationCounts, IdChange) {
  Page p(u"<!DOCTYPE html><style>#one .x { order: 1 } #two .y { order: 2 } #two { order: 3 } </style><div id=t><span id=x class=x></span><span id=y class=y></span><span id=z></span></div>");
  dom::Element* t = p.el("t");
  t->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("one"));
  EXPECT_EQ(p.recalculatedNames(), "one x");
  EXPECT_EQ(p.order("x"), "1");
  t->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("two"));  // old and new id both count
  EXPECT_EQ(p.recalculatedNames(), "two x y");
  EXPECT_EQ(p.order("x"), "0");
  EXPECT_EQ(p.order("y"), "2");
  EXPECT_EQ(p.order("two"), "3");
}

namespace {

// 10,000 elements: three nested .a anchors, the rest filler, and a toggle target deep inside the innermost.
struct BigTree {
  std::unique_ptr<Page> page;
  dom::Element* target = nullptr;
  explicit BigTree(const char* style, const char* targetClasses = "") {
    std::string html = "<!DOCTYPE html><style>";
    html += style;
    html += "</style><div id=a1 class=a><div id=a2 class=a><div id=m><div id=a3 class=a><div id=deep1><div id=deep2><div id=target class='";
    html += targetClasses;
    html += "'><i id=tc class=c></i></div></div></div></div></div></div></div>";
    html += "<div id=other class=a></div>";
    for (int i = 0; i < 2500; ++i) html += "<div><div><div class=f><span class=c></span></div></div></div>";
    page = std::make_unique<Page>(String::fromUtf8(html));
    target = page->el("target");
  }
};

}  // namespace

TEST(InvalidationCounts, HasSubjectInATenThousandElementTree) {
  // Style.md §7.1: only the anchors recalculate, never the whole subtree.
  BigTree t(".a:has(.b) { order: 1 }");
  size_t elements = 0;
  t.page->forEachElement([&](dom::Element&) { ++elements; });
  EXPECT_GE(elements, 10000u);
  t.page->toggle(*t.target, "b");
  auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(t.page->recalculatedNames(), "a1 a2 a3 target");  // the three anchors and the toggled element (dom)
  std::printf("[invalidation] .a:has(.b) toggle over %zu elements: %.2f ms\n", elements,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  EXPECT_EQ(t.page->order("a1"), "1");
  EXPECT_EQ(t.page->order("a3"), "1");
  EXPECT_EQ(t.page->order("other"), "0");
  t.page->toggle(*t.target, "b");
  EXPECT_EQ(t.page->recalculatedNames(), "a1 a2 a3 target");
  EXPECT_EQ(t.page->order("a2"), "0");
  // A class the argument does not name starts no walk.
  t.page->toggle(*t.target, "zzz");
  EXPECT_EQ(t.page->recalculatedNames(), "target");
}

TEST(InvalidationCounts, HasOutsideTheSubject) {
  // .a:has(.b) .c: an anchor reached schedules its set: the .c below it, the anchors themselves are not restyled.
  BigTree t(".a:has(.b) .c { order: 2 }");
  t.page->toggle(*t.target, "b");
  // Below the anchors a1 > a2 > m > a3 > ... the only .c is #tc (the .c filler is outside them).
  EXPECT_EQ(t.page->recalculatedNames(), "target tc");
  EXPECT_EQ(t.page->order("tc"), "2");
  t.page->toggle(*t.target, "b");
  EXPECT_EQ(t.page->recalculatedNames(), "target tc");
  EXPECT_EQ(t.page->order("tc"), "0");
  // As a sibling relation: the anchor walks its following siblings.
  Page p(u"<!DOCTYPE html><style>.a:has(.b) + .c { order: 3 } </style><div id=x><div id=an class=a><i id=i></i></div><div id=s1 class=c></div><div id=s2 class=c></div></div>");
  p.toggle(*p.el("i"), "b");
  EXPECT_EQ(p.recalculatedNames(), "i s1");
  EXPECT_EQ(p.order("s1"), "3");
}

TEST(InvalidationCounts, HasWithPseudoInTheArgument) {
  Page p(u"<!DOCTYPE html><style>.a:has(:hover) { order: 1 } .q:has(> .h:hover) { order: 2 }</style><div id=a class=a><div id=m><i id=i></i></div><div id=n class=h></div></div><div id=q class=q><i id=j class=h></i></div>");
  // Hover chain i > m > a > body > html: each element's state changes. Only anchors restyle: `a` for i and m (they are in
  // its argument scope), and nothing else; `q` is not in the chain.
  p.doc->setHoverElement(p.el("i"));
  EXPECT_FALSE(p.idle());
  EXPECT_EQ(p.recalculatedNames(), "a");
  EXPECT_EQ(p.order("a"), "1");
  p.doc->setHoverElement(p.el("j"));
  EXPECT_EQ(p.recalculatedNames(), "a q");
  EXPECT_EQ(p.order("a"), "0");
  EXPECT_EQ(p.order("q"), "2");
  // Hover over what no argument can see: no restyle at all, no recalc pending.
  Page r(u"<!DOCTYPE html><style>.a:has(:hover) { order: 1 }</style><div id=a class=a></div><div id=o></div>");
  r.doc->setHoverElement(r.el("o"));
  EXPECT_EQ(r.recalculatedNames(), "");
}

// --- the rest of style.md §7 -----------------------------------------------------------------------------------------

TEST(InvalidationCounts, PseudoStatesAndAttributes) {
  Page p(u"<!DOCTYPE html><style>a:hover { order: 1 } a:hover .x { order: 2 } [data-k=v] .x { order: 3 } :focus-within > .y { order: 4 } :target .x { order: 5 } [data-k] { order: 6 }</style>"
         u"<a id=a><b id=b class=x></b><b id=c></b></a><div id=f><input id=in><i id=y class=y></i></div>");
  p.doc->setHoverElement(p.el("a"));
  EXPECT_EQ(p.recalculatedNames(), "a b");
  EXPECT_EQ(p.order("a"), "1");
  EXPECT_EQ(p.order("b"), "2");
  p.doc->setHoverElement(nullptr);
  EXPECT_EQ(p.recalculatedNames(), "a b");
  EXPECT_EQ(p.order("b"), "0");
  // Attributes: the element itself is dom's; the set restyles the .x below.
  p.el("a")->setAttribute(dom::QualifiedName::attribute("data-k"), AtomicString("v"));
  EXPECT_EQ(p.recalculatedNames(), "a b");
  EXPECT_EQ(p.order("b"), "3");
  p.el("a")->removeAttribute(dom::QualifiedName::attribute("data-k"));
  EXPECT_EQ(p.recalculatedNames(), "a b");
  p.el("a")->setAttribute(dom::QualifiedName::attribute("data-other"), AtomicString("v"));
  EXPECT_EQ(p.recalculatedNames(), "a");
  // dom reports the focused element only: :focus-within is worked out for its ancestors. #in itself restyles through the
  // UA sheet's `:focus-visible` rule, which every element is asked.
  p.doc->setFocusedElement(p.el("in"));
  EXPECT_EQ(p.recalculatedNames(), "in y");
  EXPECT_EQ(p.order("y"), "4");
  p.doc->setFocusedElement(nullptr);
  EXPECT_EQ(p.recalculatedNames(), "in y");
  p.doc->setCSSTarget(p.el("a"));
  EXPECT_EQ(p.recalculatedNames(), "b");
  EXPECT_EQ(p.order("b"), "5");
}

TEST(InvalidationCounts, Structural) {
  Page p(u"<!DOCTYPE html><style>i:first-child { order: 1 } b:last-child { order: 2 } u:only-child { order: 3 } s:empty { order: 4 } em:first-of-type { order: 5 }</style>"
         u"<div id=f><i id=f1></i><i id=f2></i><i id=f3></i></div><div id=l><b id=l1></b><b id=l2></b><b id=l3></b></div>"
         u"<div id=o><u id=o1></u></div><s id=e></s><div id=t><em id=t1></em><em id=t2></em><em id=t3></em></div>");
  EXPECT_EQ(p.order("f1"), "1");
  p.el("f1")->remove();
  EXPECT_EQ(p.recalculatedNames(), "f f2");  // only the new first child
  EXPECT_EQ(p.order("f2"), "1");
  p.el("l3")->remove();
  EXPECT_EQ(p.recalculatedNames(), "l l2");
  EXPECT_EQ(p.order("l2"), "2");
  ExceptionState es;
  RefPtr<dom::Element> second = p.doc->createElement(AtomicString("u"), es);
  EXPECT_EQ(p.order("o1"), "3");
  p.el("o")->appendChild(second, es);
  EXPECT_EQ(p.recalculatedNames(), "o o1");
  EXPECT_EQ(p.order("o1"), "0");
  EXPECT_EQ(p.order("e"), "4");
  RefPtr<dom::Text> text = p.doc->createTextNode("x");
  p.el("e")->appendChild(text, es);
  EXPECT_EQ(p.recalculatedNames(), "e");
  EXPECT_EQ(p.order("e"), "0");
  text->remove();
  EXPECT_EQ(p.recalculatedNames(), "e");
  EXPECT_EQ(p.order("e"), "4");
  // Forward positional: everything after the change.
  p.el("t1")->remove();
  EXPECT_EQ(p.recalculatedNames(), "t t2 t3");
  EXPECT_EQ(p.order("t2"), "5");
}

TEST(InvalidationCounts, RulesBeyondSimpleCompounds) {
  Page p(u"<!DOCTYPE html><style>:not(.x) > .y { order: 1 } :is(.a .b) .c { order: 2 } .d * { order: 3 } .e + * { order: 4 } .f + .g .h { order: 5 } .i + .j + .k { order: 6 } :nth-child(2 of .n) { order: 7 } </style>"
         u"<div id=p1><span id=y class=y></span><span id=z></span></div>"
         u"<div id=o><div id=m><div id=n><span id=c class=c></span></div></div></div>"
         u"<div id=w><u id=w1><i id=w2></i></u></div>"
         u"<div id=s><a id=s1></a><a id=s2></a><a id=s3></a></div>"
         u"<div id=gg><a id=g0></a><div id=g1 class=g><i id=h1 class=h></i><i id=h2></i></div><div id=g2 class=g><i id=h3 class=h></i></div></div>"
         u"<div id=kk><a id=i0></a><a id=j0 class=j></a><a id=k0 class=k></a></div>"
         u"<div id=nn><a id=n1 class=n></a><a id=n2></a><a id=n3 class=n></a><a id=n4 class=n></a></div>");
  EXPECT_EQ(p.order("y"), "1");
  p.toggle(*p.el("p1"), "x");
  EXPECT_EQ(p.recalculatedNames(), "p1 y");
  EXPECT_EQ(p.order("y"), "0");
  // Left of :is() and in it: both lead to .c.
  p.toggle(*p.el("o"), "a");
  EXPECT_EQ(p.recalculatedNames(), "c o");
  p.toggle(*p.el("m"), "b");
  EXPECT_EQ(p.recalculatedNames(), "c m");
  EXPECT_EQ(p.order("c"), "2");
  // A universal subject: the whole subtree.
  p.toggle(*p.el("w"), "d");
  EXPECT_EQ(p.recalculatedNames(), "w w1 w2");
  // A universal sibling: that one sibling, not its subtree.
  p.toggle(*p.el("s1"), "e");
  EXPECT_EQ(p.recalculatedNames(), "s1 s2");
  EXPECT_EQ(p.order("s2"), "4");
  // .f + .g .h: the next sibling if it is .g, and the .h below it.
  p.toggle(*p.el("g0"), "f");
  EXPECT_EQ(p.recalculatedNames(), "g0 h1");
  EXPECT_EQ(p.order("h1"), "5");
  // .i + .j + .k at distance two.
  p.toggle(*p.el("i0"), "i");
  EXPECT_EQ(p.recalculatedNames(), "i0 k0");
  EXPECT_EQ(p.order("k0"), "6");
  // :nth-child(2 of .n): a feature of S moves every sibling's index.
  EXPECT_EQ(p.order("n3"), "7");
  p.toggle(*p.el("n2"), "n");
  EXPECT_EQ(p.recalculatedNames(), "n1 n2 n3 n4");
  EXPECT_EQ(p.order("n3"), "0");
  EXPECT_EQ(p.order("n2"), "7");
}

TEST(InvalidationCounts, HasShapes) {
  Page p(u"<!DOCTYPE html><style>.c:has(> .x) { order: 1 } .s:has(+ .x) { order: 2 } .g:has(~ .x) { order: 3 } .d:has(.p .x) { order: 4 } .n:has(+ .q ~ .x) { order: 5 } .o:has(~ .q .x) { order: 6 }</style>"
         u"<div id=c class=c><i id=c1></i><i id=c2><b id=c3></b></i></div>"
         u"<div id=sp><i id=s0 class=s></i><i id=s1></i><i id=s2></i></div>"
         u"<div id=gp><i id=g0 class=g></i><i id=g00 class=g></i><i id=g1></i><i id=g2></i></div>"
         u"<div id=d class=d><div id=dp class=p><i id=d1></i></div></div>"
         u"<div id=np><i id=n0 class=n></i><i id=n1 class=q></i><i id=n2></i></div>"
         u"<div id=op><i id=o0 class=o></i><div id=o1 class=q><i id=o2></i></div></div>");
  p.toggle(*p.el("c1"), "x");
  EXPECT_EQ(p.recalculatedNames(), "c c1");
  EXPECT_EQ(p.order("c"), "1");
  // Deeper than the argument reaches: the flags stop the walk at once.
  p.toggle(*p.el("c3"), "x");
  EXPECT_EQ(p.recalculatedNames(), "c3");
  p.toggle(*p.el("s1"), "x");
  EXPECT_EQ(p.recalculatedNames(), "s0 s1");
  EXPECT_EQ(p.order("s0"), "2");
  p.toggle(*p.el("s2"), "x");
  EXPECT_EQ(p.recalculatedNames(), "s2");
  p.toggle(*p.el("g2"), "x");
  EXPECT_EQ(p.recalculatedNames(), "g0 g00 g2");
  EXPECT_EQ(p.order("g0"), "3");
  p.toggle(*p.el("d1"), "x");
  EXPECT_EQ(p.recalculatedNames(), "d d1");
  EXPECT_EQ(p.order("d"), "4");
  p.toggle(*p.el("n2"), "x");
  EXPECT_EQ(p.recalculatedNames(), "n0 n2");
  EXPECT_EQ(p.order("n0"), "5");
  p.toggle(*p.el("o2"), "x");
  EXPECT_EQ(p.recalculatedNames(), "o0 o2");
  EXPECT_EQ(p.order("o0"), "6");
  // Insertion and removal: known siblings, the parent still set.
  ExceptionState es;
  RefPtr<dom::Element> e = p.doc->createElement(AtomicString("i"), es);
  e->setAttribute(classAttr(), AtomicString("x"));
  p.el("sp")->insertBefore(e, p.el("s1"), es);
  EXPECT_EQ(p.recalculatedNames(), "s0 sp");
  e->remove();
  EXPECT_EQ(p.recalculatedNames(), "s0 sp");
  // `.s:has(+ .x)`: what stands next to the anchor counts even when the new element has no feature of the argument.
  EXPECT_EQ(p.order("s0"), "2");
  RefPtr<dom::Element> plain = p.doc->createElement(AtomicString("i"), es);
  p.el("sp")->insertBefore(plain, p.el("s1"), es);
  EXPECT_EQ(p.recalculatedNames(), "s0 sp");
  EXPECT_EQ(p.order("s0"), "0");
  // A whole subtree can bring the feature.
  RefPtr<dom::Element> wrap = p.doc->createElement(AtomicString("i"), es);
  RefPtr<dom::Element> inner = p.doc->createElement(AtomicString("b"), es);
  RefPtr<dom::Element> leaf = p.doc->createElement(AtomicString("b"), es);
  leaf->setAttribute(classAttr(), AtomicString("x"));
  wrap->appendChild(inner, es);
  inner->appendChild(leaf, es);
  p.el("dp")->appendChild(wrap, es);
  EXPECT_EQ(p.recalculatedNames(), "d dp");
  // :has(:is(.u .v)): .u can be above the anchor.
  Page q(u"<!DOCTYPE html><style>.a:has(:is(.u .v)) { order: 7 }</style><div id=top><div id=mid><div id=a class=a><i class=v></i></div><div id=b></div></div></div>");
  q.toggle(*q.el("top"), "u");
  EXPECT_EQ(q.recalculatedNames(), "a top");
  EXPECT_EQ(q.order("a"), "7");
}

TEST(InvalidationCounts, ShadowTrees) {
  Page p(u"<!DOCTYPE html><style>.a::part(x) { order: 1 } .b x-inner { order: 2 }</style><div id=outer><div id=h class=hc>"
         u"<template shadowrootmode=open><style>:host(.k) .in { order: 3 } :host(.l) { order: 4 } .w ::slotted(.m) { order: 5 } ::slotted(.m) { order: 6 } :host-context(.ctx) .in2 { order: 7 } :host:has(.hh) { order: 8 } .in { --x: 1 }</style>"
         u"<span id=in class=in part=x></span><span id=np></span><div id=w><slot></slot></div><span id=in2 class=in2></span></template><b id=l1 class=m></b><b id=l2></b></div></div>");
  dom::Element* host = p.el("h");
  dom::ShadowRoot* root = host->authorShadowRoot();
  ASSERT_TRUE(root);
  dom::Element* in = root->getElementById(AtomicString("in"));
  dom::Element* in2 = root->getElementById(AtomicString("in2"));
  dom::Element* w = root->getElementById(AtomicString("w"));
  dom::Element* np = root->getElementById(AtomicString("np"));
  auto computed = [&](dom::Element& e) { return getComputedStyle(e, String(""))->getPropertyValue(String("order")).toUtf8(); };
  // ::part() of the host's class: the part in the tree below, from the host's tree.
  p.toggle(*host, "a");
  EXPECT_EQ(p.recalculatedNames(), "h in");
  EXPECT_EQ(computed(*in), "1");
  p.toggle(*host, "a");
  EXPECT_EQ(p.recalculatedNames(), "h in");
  // :host(.k) .in: into its own shadow tree.
  p.toggle(*host, "k");
  EXPECT_EQ(p.recalculatedNames(), "h in");
  EXPECT_EQ(computed(*in), "3");
  p.toggle(*host, "l");
  EXPECT_EQ(p.recalculatedNames(), "h");
  EXPECT_EQ(computed(*host), "4");
  // .w ::slotted(.m): the nodes assigned to slots below .w, across the tree boundary.
  p.toggle(*w, "w");
  EXPECT_EQ(p.recalculatedNames(), "l1 w");
  EXPECT_EQ(computed(*p.el("l1")), "5");
  // ::slotted(.m) reacts to the light child's class.
  p.toggle(*p.el("l2"), "m");
  EXPECT_EQ(p.recalculatedNames(), "l2");
  EXPECT_EQ(computed(*p.el("l2")), "5");
  // A state of a shadow element and class of a host ancestor (:host-context restyles everything below it).
  p.toggle(*p.el("outer"), "ctx");
  p.engine->recalcStyle();
  p.snapshot();
  EXPECT_EQ(computed(*in2), "7");
  // :host:has() looks in the shadow tree.
  p.toggle(*np, "hh");
  EXPECT_EQ(p.recalculatedNames(), "h np");
  EXPECT_EQ(computed(*host), "8");
}

TEST(InvalidationCounts, QuirksModeNamesAndSheets) {
  // Selectors 4 §6.6: `.FOO` matches class=foo in a quirks document, so the sets must be found.
  Page p(u"<style>.FOO .x { order: 1 } #BAR .x { order: 2 }</style><div id=a><i id=i class=x></i></div><b id=z></b>");
  p.toggle(*p.el("a"), "foo");
  EXPECT_EQ(p.recalculatedNames(), "a i");
  EXPECT_EQ(p.order("i"), "1");
  p.toggle(*p.el("a"), "foo");
  EXPECT_EQ(p.recalculatedNames(), "a i");
  p.el("a")->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("bar"));
  EXPECT_EQ(p.recalculatedNames(), "bar i");
  // A new sheet restyles everything and its features count from then on.
  ExceptionState es;
  RefPtr<dom::Element> style = p.doc->createElement(AtomicString("style"), es);
  style->setTextContent(String(".late .x { order: 3 !important }"), es);
  p.doc->head()->appendChild(style, es);
  EXPECT_EQ(p.recalculatedNames().empty(), false);
  p.toggle(*p.el("bar"), "late");
  EXPECT_EQ(p.recalculatedNames(), "bar i");
  EXPECT_EQ(p.order("i"), "3");
}

TEST(InvalidationSets, FeaturesAreExtractedAsDesigned) {
  auto parse = [](const char* text) {
    auto tokens = css::TokenizedText::tokenize(String(text).view());
    return css::parseSelectorList(tokens->range(), css::SelectorParserContext{css::ParserMode::Standards, nullptr, false, false, false, true});
  };
  auto features = [&](std::initializer_list<const char*> selectors) {
    auto set = std::make_unique<RuleFeatureSet>();
    for (const char* s : selectors) {
      RefPtr<const css::SelectorList> list = parse(s);
      for (size_t i = 0; i < list->size(); ++i) set->addSelector(list->at(i));
    }
    return set;
  };
  auto f = features({".a .b", ".a.c", ".d + .e .f", ".g ~ .h", "#i > *", "[j=k] u", ":hover .l", "m:not(.n)", ".o:has(.p, > #q, [r]:focus)", "s:first-child"});
  const InvalidationSet* a = f->classInvalidation(AtomicString("a"));
  ASSERT_TRUE(a);
  EXPECT_TRUE(a->invalidatesSelf());         // .a.c
  EXPECT_FALSE(a->wholeSubtreeInvalid());
  EXPECT_TRUE(f->classInvalidation(AtomicString("b"))->invalidatesSelf());
  const InvalidationSet* d = f->classInvalidation(AtomicString("d"));
  ASSERT_TRUE(d && d->siblings());
  EXPECT_FALSE(d->invalidatesSelf());
  EXPECT_EQ(d->siblings()->siblingDistance(), 1u);
  ASSERT_TRUE(d->siblings()->descendants());
  const InvalidationSet* g = f->classInvalidation(AtomicString("g"));
  ASSERT_TRUE(g && g->siblings());
  EXPECT_EQ(g->siblings()->siblingDistance(), 0u);  // unbounded
  EXPECT_TRUE(g->siblings()->invalidatesSelf());
  EXPECT_TRUE(f->idInvalidation(AtomicString("i"))->wholeSubtreeInvalid());
  EXPECT_TRUE(f->attributeInvalidation(AtomicString("j")));
  EXPECT_TRUE(f->pseudoInvalidation(dom::PseudoState::Hover));
  EXPECT_FALSE(f->pseudoInvalidation(dom::PseudoState::Active));
  EXPECT_TRUE(f->classInvalidation(AtomicString("n"))->invalidatesSelf());
  EXPECT_TRUE(f->hasFeatures().hasClass(AtomicString("p")));
  EXPECT_TRUE(f->hasFeatures().hasId(AtomicString("q")));
  EXPECT_TRUE(f->hasFeatures().hasAttribute(AtomicString("r")));
  EXPECT_TRUE(f->hasFeatures().hasPseudoState(dom::PseudoState::Focus));
  EXPECT_FALSE(f->hasFeatures().hasClass(AtomicString("o")));
  EXPECT_FALSE(f->classInvalidation(AtomicString("p")));  // inside :has() a class has no set of its own
  EXPECT_TRUE(f->structuralInvalidation());
  EXPECT_EQ(f->maxDirectAdjacent(), 1u);
  // A merged copy answers the same.
  RuleFeatureSet merged;
  merged.merge(*f);
  EXPECT_TRUE(merged.classInvalidation(AtomicString("g"))->siblings()->invalidatesSelf());
  EXPECT_TRUE(merged.hasFeatures().hasPseudoState(dom::PseudoState::Focus));
  // Deep sharing (nested rules' expansion) is read once: this stays fast, and the sets exist.
  std::string css;
  std::vector<RefPtr<const css::SelectorList>> keep;
  RefPtr<const css::SelectorList> list = parse(".x0, .y0");
  for (int i = 1; i < 40; ++i) {
    std::string text = ".x" + std::to_string(i) + " &, .y" + std::to_string(i) + " &";
    auto tokens = css::TokenizedText::tokenize(String::fromUtf8(text).view());
    RefPtr<const css::SelectorList> nested = css::parseSelectorList(tokens->range(), css::SelectorParserContext{css::ParserMode::Standards, nullptr, true, false, false, true});
    list = expandNestingSelectors(*nested, list.get());
  }
  auto start = std::chrono::steady_clock::now();
  RuleFeatureSet deep;
  for (size_t i = 0; i < list->size(); ++i) deep.addSelector(list->at(i));
  const double deepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  EXPECT_LT(deepMs, 2000.0);
  EXPECT_TRUE(deep.classInvalidation(AtomicString("x1")));
}

TEST(InvalidationStress, ManyTogglesStayLinear) {
  // The walk visits each element once however many sets are pending: toggling a class on each of 5,000 nested elements
  // under `.a .b` would be quadratic with one walk per set.
  Page p(u"<!DOCTYPE html><style>.a .b { order: 1 } .a + .b { order: 2 } .a ~ .b { order: 3 }</style><body id=r>");
  ExceptionState es;
  std::vector<RefPtr<dom::Element>> chain;
  dom::Element* at = p.el("r");
  for (int i = 0; i < 5000; ++i) {
    RefPtr<dom::Element> e = p.doc->createElement(AtomicString("div"), es);
    at->appendChild(e, es);
    at = e.get();
    chain.push_back(e);
  }
  p.engine->recalcStyle();
  auto start = std::chrono::steady_clock::now();
  for (auto& e : chain) e->setAttribute(classAttr(), AtomicString("a"));
  p.engine->recalcStyle();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf("[invalidation] 5,000 toggles in a 5,000-deep chain: %.1f ms\n", ms);
  EXPECT_LT(ms, 5000.0);
  // Inserting among 10,000 siblings under a sibling rule stays linear too: repeated sets widen to the whole child list.
  Page s(u"<!DOCTYPE html><style>.a ~ .b { order: 1 } li:nth-child(3n) { order: 2 } li:nth-last-child(3n) { order: 3 }</style><ul id=u></ul>");
  dom::Element* u = s.el("u");
  std::vector<RefPtr<dom::Element>> items;
  for (int i = 0; i < 10000; ++i) {
    RefPtr<dom::Element> li = s.doc->createElement(AtomicString("li"), es);
    li->setAttribute(classAttr(), AtomicString(i % 2 ? "a" : "b"));
    u->appendChild(li, es);
    items.push_back(li);
  }
  s.engine->recalcStyle();
  start = std::chrono::steady_clock::now();
  for (int i = 0; i < 2000; ++i) items[static_cast<size_t>(i) * 5]->remove();
  s.engine->recalcStyle();
  const double removeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf("[invalidation] 2,000 removals among 10,000 siblings: %.1f ms\n", removeMs);
  EXPECT_LT(removeMs, 5000.0);
}

TEST(InvalidationStress, PendingSetsSurviveAndForgetRemovedNodes) {
  Page p(u"<!DOCTYPE html><style>.a .b { order: 1 } .c + .d { order: 2 } :hover .b { order: 3 }</style><div id=x><i id=b class=b></i></div><div id=y><i id=c></i><i id=d class=d></i></div><div id=z></div>");
  ExceptionState es;
  // A pending set on an element that then leaves, comes back elsewhere, or is destroyed.
  p.toggle(*p.el("x"), "a");
  RefPtr<dom::Element> x(p.el("x"));
  x->remove();
  p.engine->recalcStyle();
  p.el("z")->appendChild(x, es);
  p.toggle(*x, "a");
  p.toggle(*x, "a");
  x->remove();
  p.el("z")->appendChild(x, es);
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("b"), "1");
  p.toggle(*p.el("c"), "c");
  p.el("c")->remove();
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("d"), "0");
  // Nodes dying with sets pending are kept alive just long enough, and nothing leaks past the document.
  {
    dom::Element* z = p.el("z");
    z->setAttribute(classAttr(), AtomicString("a"));
    z->removeAllChildren();
    p.engine->recalcStyle();
  }
  const size_t liveBefore = dom::Document::liveDocumentCount();
  {
    Page q(u"<!DOCTYPE html><style>.a .b { order: 1 }</style><div id=x class=a><i class=b></i></div>");
    q.toggle(*q.el("x"), "a");  // still pending when the document goes
  }
  EXPECT_EQ(dom::Document::liveDocumentCount(), liveBefore);
}

TEST(InvalidationCounts, TextChangesWaitForTheEngineToForwardThem) {
  // StyleEngine::childrenChanged returns before the handler on TextChanged (a contract change request): the handler's
  // part is exercised directly here. `:empty` depends on whether the text is empty (Selectors 4 §14.2).
  Page p(u"<!DOCTYPE html><style>s:empty { order: 4 } div:has(> s:empty) { order: 5 }</style><div id=d><s id=e></s></div>");
  ExceptionState es;
  RefPtr<dom::Text> text = p.doc->createTextNode("");
  p.el("e")->appendChild(text, es);
  p.engine->recalcStyle();
  p.snapshot();
  EXPECT_EQ(p.order("e"), "4");
  text->setData(String("x"));
  dom::ChildChange change{dom::ChildChange::Type::TextChanged, nullptr, nullptr, text.get()};
  ASSERT_TRUE(selectorInvalidationHandler());
  selectorInvalidationHandler()->childrenChanged(*p.engine, *p.el("e"), change);
  EXPECT_EQ(p.recalculatedNames(), "d e");
  EXPECT_EQ(p.order("e"), "0");
  EXPECT_EQ(p.order("d"), "0");
}

TEST(InvalidationCounts, ScopeRootsAndLimitsRestyleTheirSubtrees) {
  Page p(u"<!DOCTYPE html><style>@scope (.a) to (.l) { .t { order: 1 } }</style><div id=a class=a><div id=m><i id=t class=t></i><i id=u></i></div></div><div id=o><i id=v class=t></i></div>");
  EXPECT_EQ(p.order("t"), "1");
  p.toggle(*p.el("m"), "l");
  EXPECT_EQ(p.recalculatedNames(), "m t u");
  EXPECT_EQ(p.order("t"), "0");
  p.toggle(*p.el("m"), "l");
  EXPECT_EQ(p.recalculatedNames(), "m t u");
  EXPECT_EQ(p.order("t"), "1");
  p.toggle(*p.el("o"), "a");
  EXPECT_EQ(p.recalculatedNames(), "o v");
  EXPECT_EQ(p.order("v"), "1");
}

// --- what was not restyled is still right -----------------------------------------------------------------------------

namespace {

// Random mutations over a small tree: after each, every element's stored style must agree with what the selector
// matches from scratch. Whatever invalidation misses shows up here.
void differential(const char* selector, uint32_t seed) {
  std::string html = "<!DOCTYPE html><style>";
  html += selector;
  html += " { order: 7 }</style><body id=root>";
  html += "<div id=e0 class=a><i id=e1 class=b></i><i id=e2></i><div id=e3 class=c><u id=e4></u><u id=e5 class=a></u></div></div>"
          "<div id=e6><i id=e7 class=c></i></div><section id=e8><p id=e9 class='a b'></p><p id=e10></p><p id=e11>t</p></section><div id=e12></div>";
  Page p(String::fromUtf8(html));
  ExceptionState es;
  std::mt19937 rng(seed);
  const char* classes[] = {"a", "b", "c", "d"};
  const char* tags[] = {"div", "i", "p", "u"};
  auto pick = [&]() -> dom::Element* {
    std::vector<dom::Element*> all;
    dom::Element* body = p.doc->body();
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*body); e; e = dom::ElementTraversal::next(*e, body)) all.push_back(e);
    return all.empty() ? body : all[rng() % all.size()];
  };
  int nextId = 100;
  for (int step = 0; step < 60; ++step) {
    dom::Element* e = pick();
    int action = static_cast<int>(rng() % 10);
    std::string what;
    switch (action) {
      case 0: case 1: case 2:
        p.toggle(*e, classes[rng() % 4]);
        what = "class";
        break;
      case 3:
        e->setAttribute(dom::QualifiedName::attribute("id"), AtomicString(String::fromUtf8("k" + std::to_string(rng() % 3))));
        what = "id";
        break;
      case 4:
        if (e->hasAttribute(dom::QualifiedName::attribute("data-x"))) e->removeAttribute(dom::QualifiedName::attribute("data-x"));
        else e->setAttribute(dom::QualifiedName::attribute("data-x"), AtomicString("v"));
        what = "attr";
        break;
      case 5: case 6: {
        RefPtr<dom::Element> n = p.doc->createElement(AtomicString(tags[rng() % 4]), es);
        if (rng() % 2) n->setAttribute(classAttr(), AtomicString(classes[rng() % 4]));
        n->setAttribute(dom::QualifiedName::attribute("id"), AtomicString(String::fromUtf8("n" + std::to_string(nextId++))));
        e->insertBefore(n, rng() % 2 ? e->firstChild() : nullptr, es);
        what = "insert";
        break;
      }
      case 7:
        if (e != p.doc->body()) e->remove();
        what = "remove";
        break;
      case 8: {
        dom::Element* target = pick();
        if (!e->contains(target) && e != p.doc->body()) target->appendChild(RefPtr<dom::Node>(e), es);
        what = "move";
        break;
      }
      default:
        p.doc->setHoverElement(rng() % 3 ? pick() : nullptr);
        if (rng() % 2) p.doc->setFocusedElement(rng() % 3 ? pick() : nullptr);
        what = "state";
        break;
    }
    p.engine->recalcStyle();
    std::set<dom::Element*> expected;
    {
      ExceptionState qes;
      RefPtr<dom::NodeList> list = p.doc->querySelectorAll(String(selector), qes);
      ASSERT_FALSE(qes.hadException());
      for (unsigned i = 0; i < list->length(); ++i) expected.insert(static_cast<dom::Element*>(list->item(i)));
    }
    for (dom::Element* a = dom::ElementTraversal::firstWithin(*p.doc); a; a = dom::ElementTraversal::next(*a)) {
      if (a->localName() == "style" || a->localName() == "head" || a->localName() == "title") continue;
      if (!a->computedStyle()) continue;
      const bool has = a->computedStyle()->order() == 7;
      const bool want = expected.count(a) > 0;
      if (has != want) {
        EXPECT_EQ(has, want) << selector << " seed " << seed << " step " << step << " after " << what << ": " << a->localName().toUtf8() << "#" << a->idAttribute().toUtf8();
        return;
      }
    }
  }
}

}  // namespace

TEST(InvalidationDifferential, RandomMutationsAgreeWithFreshMatching) {
  const char* selectors[] = {
      ".a", ".a .b", ".a > .b", ".a + .b", ".a ~ .b", ".a .b .c", ".a + .b .c", ".a ~ .b > .c", ".a .b + .c", ".a + .b + .c", ".a ~ .b ~ .c", "#k1", "#k1 .a", "#k2 + .b", "[data-x]", "[data-x] .a",
      "[data-x] + *", "*", "* *", "* + *", "i + i", "i ~ u", "div > i", "p:first-child", "p:last-child", "i:only-child", ":first-of-type", ":last-of-type", "u:only-of-type", ":nth-child(2)", ":nth-child(odd)",
      ":nth-last-child(2)", ":nth-of-type(2)", ":nth-last-of-type(2)", ":nth-child(2 of .a)", ":nth-last-child(1 of .b)", ".c:nth-child(1 of .a, .c)", ":first-child .a", ":last-child + .a", ":nth-child(2) .b", ":nth-child(2) + .b", ":empty", ":empty + .a", ":empty .a", ":not(:empty)",
      ".a:not(.b)", ":not(.a) .b", ":not(.a) + .b", ":not(.a):not(.b)", ":is(.a, .b)", ":is(.a, .b) .c", ":is(.a .b) .c", ":is(.a + .b) .c", ":is(.a .b) + .c", ":where(.a) > :where(.b)", ":is(i, p).a", "div:is(.a):not(.c) i",
      ":hover", ":hover .a", ":hover + .a", ".a:hover", ":focus", ":focus-within", ":focus-within .a", ":focus + .a", ":not(:hover)", ":not(:hover) > .a",
      ":has(.a)", ":has(> .a)", ":has(+ .a)", ":has(~ .a)", ".b:has(.a)", ".b:has(> .a)", ".b:has(+ .a)", ".b:has(~ .a)", ":has(.a .b)", ":has(> .a > .b)", ":has(.a + .b)", ":has(.a ~ .b)", ":has(+ .a + .b)", ":has(+ .a ~ .b)", ":has(~ .a .b)", ":has(+ .a > .b)", ":has(~ .a ~ .b .c)",
      ":has(.a) .b", ":has(.a) + .b", ":has(.a) ~ .b .c", ":has(> .a) > .b", ":not(:has(.a))", ":not(:has(.a)) .b", ":is(:has(.a), .c)", ":is(:has(.a) .b)", ":has(*)", ":has(> *)", ":has(+ *)", ":has(:not(.a))", ":has(i)", ":has(> u)", "div:has(> i + i)",
      ":has(:hover)", ":has(> :hover)", ":has(+ :hover)", ":has(:focus)", ".a:has(.b:hover)", ":has(:hover) .a", ":has(:first-child)", ":has(> :last-child.a)", ":has(:nth-child(2))", ":has(:empty)", ":has(:is(.a .b))", ":has(:is(.a + .b))", ":has(:not(.a .b))", ".a:has(:is(section .b))", ":has([data-x])", ":has(#k1)", "[data-x]:has(> .a)", "#k1:has(.a)", ":nth-child(2 of :has(.a))", ":nth-child(1 of :hover)",
  };
  for (const char* s : selectors) {
    for (uint32_t seed : {1u, 2u, 3u}) {
      differential(s, seed);
      if (web::testing::currentTestFailed()) return;
    }
  }
}

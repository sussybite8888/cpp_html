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

#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/template_content.h"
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

ExceptionState& es_for_test() {
  static ExceptionState es;
  return es;
}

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
  // A pending set is not a dirty bit yet, and the next rendering update must still run recalc.
  Page q(u"<!DOCTYPE html><style>:hover .x { order: 2 }</style><a id=a><b id=b class=x></b></a>");
  EXPECT_TRUE(q.idle());
  q.doc->setHoverElement(q.el("a"));
  EXPECT_FALSE(q.idle());
  EXPECT_EQ(q.recalculatedNames(), "b");
  EXPECT_TRUE(q.idle());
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

namespace {
RefPtr<dom::Element> madeElement(Page& p, const char* tag, const char* id = nullptr, const char* cls = nullptr) {
  ExceptionState es;
  RefPtr<dom::Element> e = p.doc->createElement(AtomicString(tag), es);
  if (id) e->setAttribute(dom::QualifiedName::attribute("id"), AtomicString(id));
  if (cls) e->setAttribute(classAttr(), AtomicString(cls));
  return e;
}
int orderOf(const dom::Element& e) { return e.computedStyle()->order(); }
}  // namespace

// dom links a whole fragment, then notifies per node with its real neighbours: only the first of them sees the old last
// child as its previous sibling, only the last of them sees the old first child as its next.
TEST(InvalidationCounts, FragmentsReachTheOldFirstAndLastChild) {
  Page p(u"<!DOCTYPE html><style>li:first-child { order: 1 } li:last-child { order: 2 } li:only-child { order: 3 } li:first-child span { order: 4 } li:last-child span { order: 5 }</style>"
         u"<ul id=a><li id=a1></li><li id=a2></li><li id=a3><span id=as></span></li></ul>"
         u"<ul id=b><li id=b1><span id=bs></span></li><li id=b2></li><li id=b3></li></ul>"
         u"<ul id=c><li id=c1></li></ul><ul id=d><li id=d1></li></ul>"
         u"<ul id=e>\n <li id=e1></li>\n <li id=e2></li>\n</ul>"
         u"<ul id=m><li id=m1></li><li id=m2></li></ul><ul id=s><li id=s1></li><li id=s2></li><li id=s3></li></ul>"
         u"<ul id=x><li id=x1></li><li id=x2></li></ul>"
         u"<ul id=t><li id=t1></li><li id=t2></li></ul><ul id=u><li id=u1></li><li id=u2></li></ul><template id=tpl><li></li>\n<li id=cloned></li>\n</template>"
         u"<ul id=q><li id=q1></li><li id=q2></li></ul><ul id=r><li id=r1></li><li id=r2></li></ul><ul id=v><li id=v1></li><li id=v2></li></ul>");
  ExceptionState es;
  auto fragmentOf = [&](std::vector<RefPtr<dom::Node>> nodes) { return nodes; };

  // append(a, b)
  EXPECT_EQ(p.order("a3"), "2");
  EXPECT_EQ(p.order("as"), "5");
  p.el("a")->append(fragmentOf({madeElement(p, "li", "a4"), madeElement(p, "li", "a5")}), es);
  EXPECT_EQ(p.recalculatedNames(), "a a3 as");
  EXPECT_EQ(p.order("a3"), "0");
  EXPECT_EQ(p.order("as"), "0");
  EXPECT_EQ(p.order("a4"), "0");
  EXPECT_EQ(p.order("a5"), "2");

  // prepend(a, b)
  EXPECT_EQ(p.order("b1"), "1");
  EXPECT_EQ(p.order("bs"), "4");
  RefPtr<dom::Element> front = madeElement(p, "li", "b0");
  p.el("b")->prepend(fragmentOf({front, madeElement(p, "li", "b00")}), es);
  EXPECT_EQ(p.recalculatedNames(), "b b1 bs");
  EXPECT_EQ(p.order("b1"), "0");
  EXPECT_EQ(p.order("bs"), "0");
  EXPECT_EQ(p.order("b0"), "1");
  EXPECT_EQ(p.order("b00"), "0");

  // :only-child goes either way.
  EXPECT_EQ(p.order("c1"), "3");
  p.el("c")->append(fragmentOf({madeElement(p, "li"), madeElement(p, "li")}), es);
  EXPECT_EQ(p.recalculatedNames(), "c c1");
  EXPECT_EQ(p.order("c1"), "1");
  EXPECT_EQ(p.order("d1"), "3");
  p.el("d")->prepend(fragmentOf({madeElement(p, "li"), madeElement(p, "li")}), es);
  EXPECT_EQ(p.recalculatedNames(), "d d1");
  EXPECT_EQ(p.order("d1"), "2");

  // Text around the elements, on both sides.
  std::vector<RefPtr<dom::Node>> mixed{p.doc->createTextNode("x"), madeElement(p, "li"), p.doc->createTextNode("y"), madeElement(p, "li"), p.doc->createTextNode("z")};
  p.el("e")->prepend(std::move(mixed), es);
  EXPECT_EQ(p.recalculatedNames(), "e e1");
  EXPECT_EQ(p.order("e1"), "0");
  std::vector<RefPtr<dom::Node>> mixedEnd{p.doc->createTextNode("x"), madeElement(p, "li"), p.doc->createTextNode("y"), madeElement(p, "li"), p.doc->createTextNode("z")};
  p.el("e")->append(std::move(mixedEnd), es);
  EXPECT_EQ(p.recalculatedNames(), "e e2");
  EXPECT_EQ(p.order("e2"), "0");

  // Elements that already had a style, from another list of the page.
  EXPECT_EQ(p.order("m2"), "2");
  EXPECT_EQ(p.order("s3"), "2");
  p.el("m")->append(fragmentOf({p.el("s1"), p.el("s2")}), es);
  EXPECT_EQ(p.recalculatedNames(), "m m2 s s1 s2 s3");
  EXPECT_EQ(p.order("m2"), "0");
  EXPECT_EQ(p.order("s1"), "0");
  EXPECT_EQ(p.order("s2"), "2");
  EXPECT_EQ(p.order("s3"), "3");

  // A fragment in the middle moves neither end.
  RefPtr<dom::DocumentFragment> middle = p.doc->createDocumentFragment();
  middle->appendChild(madeElement(p, "li"), es);
  middle->appendChild(madeElement(p, "li"), es);
  p.el("x")->insertBefore(RefPtr<dom::Node>(middle), p.el("x2"), es);
  EXPECT_EQ(p.recalculatedNames(), "x");
  EXPECT_EQ(p.order("x1"), "1");
  EXPECT_EQ(p.order("x2"), "2");

  // A cloned <template> whose content has whitespace between its elements.
  auto cloneOfTemplate = [&]() {
    return html::templateContentOf(*p.el("tpl"))->cloneNode(true);
  };
  p.el("t")->appendChild(cloneOfTemplate(), es);
  EXPECT_EQ(p.recalculatedNames(), "t t2");
  EXPECT_EQ(p.order("t2"), "0");
  p.el("u")->insertBefore(cloneOfTemplate(), p.el("u1"), es);
  EXPECT_EQ(p.recalculatedNames(), "u u1");
  EXPECT_EQ(p.order("u1"), "0");

  // One node at a time, as a list is usually built: the same element, each once.
  for (int i = 0; i < 3; ++i) p.el("q")->appendChild(madeElement(p, "li"), es);
  EXPECT_EQ(p.recalculatedNames(), "q q2");
  EXPECT_EQ(p.order("q2"), "0");
  for (int i = 0; i < 3; ++i) p.el("r")->insertBefore(madeElement(p, "li"), p.el("r")->firstChild(), es);
  EXPECT_EQ(p.recalculatedNames(), "r r1");
  EXPECT_EQ(p.order("r1"), "0");
  for (int i = 0; i < 3; ++i) p.el("v")->insertBefore(madeElement(p, "li"), p.el("v1"), es);
  EXPECT_EQ(p.recalculatedNames(), "v v1");
  EXPECT_EQ(p.order("v1"), "0");
  EXPECT_FALSE(es.hadException());
}

// The children of a shadow root keep their flags on the host.
TEST(InvalidationCounts, FragmentsInAShadowRootReachItsOldFirstAndLastChild) {
  Page p(u"<!DOCTYPE html><div id=h><template shadowrootmode=open><style>i:first-child { order: 1 } i:last-child { order: 2 }</style><i id=s1></i><i id=s2></i></template></div>");
  dom::ShadowRoot* root = p.el("h")->authorShadowRoot();
  ASSERT_TRUE(root);
  dom::Element* s2 = root->lastElementChild();
  dom::Element* s1 = s2->previousElementSibling();
  EXPECT_EQ(orderOf(*s2), 2);
  ExceptionState es;
  std::vector<RefPtr<dom::Node>> nodes{madeElement(p, "i"), madeElement(p, "i")};
  root->append(std::move(nodes), es);
  p.engine->recalcStyle();
  EXPECT_EQ(orderOf(*s2), 0);
  EXPECT_EQ(orderOf(*root->lastElementChild()), 2);
  // The <style> is the first element child of this root.
  EXPECT_EQ(orderOf(*s1), 0);
}

// A fragment filling an empty parent: each of its nodes sees the others already there.
TEST(InvalidationCounts, FragmentsFillAnEmptyParent) {
  Page p(u"<!DOCTYPE html><style>:empty + .a { order: 1 } div:empty span { order: 2 }</style>"
         u"<div id=e></div><i id=a class=a></i><div id=t></div><i id=b class=a></i><div id=m><u></u></div><i id=c class=a></i>");
  ExceptionState es;
  EXPECT_EQ(p.order("a"), "1");
  std::vector<RefPtr<dom::Node>> nodes{madeElement(p, "b"), madeElement(p, "b")};
  p.el("e")->append(std::move(nodes), es);
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("a"), "0");
  EXPECT_EQ(p.order("b"), "1");
  std::vector<RefPtr<dom::Node>> texts{p.doc->createTextNode("x"), p.doc->createTextNode("y")};
  p.el("t")->append(std::move(texts), es);
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("b"), "0");
  // Had content before: no change, and the sibling is not touched. (<u> is empty, so #c never had it.)
  p.snapshot();
  std::vector<RefPtr<dom::Node>> more{madeElement(p, "b"), madeElement(p, "b")};
  p.el("m")->append(std::move(more), es);
  EXPECT_EQ(p.recalculatedNames(), "m");
  EXPECT_EQ(p.order("c"), "0");
  EXPECT_FALSE(es.hadException());
}

// `+` and its chains: the element that loses its neighbour is further from it than the fragment's last node thinks. Each
// rule on its own page, since a longer chain in the same sheet widens how far every look-back goes.
TEST(InvalidationCounts, FragmentsSeparateAdjacentSiblings) {
  ExceptionState es;
  auto insert = [&](Page& p, const char* before, int count, const char* lastClass = nullptr) {
    RefPtr<dom::DocumentFragment> fragment = p.doc->createDocumentFragment();
    for (int i = 0; i < count; ++i) fragment->appendChild(madeElement(p, "i", nullptr, i + 1 == count ? lastClass : nullptr), es);
    p.el(before)->parentNode()->insertBefore(RefPtr<dom::Node>(fragment), p.el(before), es);
  };
  for (int count : {2, 3, 10, 100}) {
    {
      Page p(u"<!DOCTYPE html><style>.x + .y { order: 6 }</style><div id=a><i id=a1 class=x></i><i id=a2 class=y></i><i id=a3 class=y></i></div>");
      EXPECT_EQ(p.order("a2"), "6");
      insert(p, "a2", count);
      EXPECT_EQ(p.recalculatedNames(), "a a2 a3");  // the set went out twice, and then for every sibling
      EXPECT_EQ(p.order("a2"), "0");
    }
    {
      Page p(u"<!DOCTYPE html><style>.x + .w + .z { order: 7 }</style><div id=b><i id=b1 class=x></i><i id=b2 class=w></i><i id=b3 class=z></i></div>"
             u"<div id=c><i id=c1 class=x></i><i id=c2 class=w></i><i id=c3 class=z></i></div>");
      EXPECT_EQ(p.order("b3"), "7");
      insert(p, "b2", count);
      p.engine->recalcStyle();
      EXPECT_EQ(p.order("b3"), "0");
      EXPECT_EQ(p.order("c3"), "7");
      insert(p, "c3", count);
      p.engine->recalcStyle();
      EXPECT_EQ(p.order("c3"), "0");
    }
    {
      // The fragment's last node is the new neighbour, and `~` still holds across the fragment.
      Page p(u"<!DOCTYPE html><style>.n + .y { order: 8 } .x ~ .far { order: 9 }</style><div id=e><i id=e1></i><i id=e2 class=y></i></div>"
             u"<div id=f><i id=f1 class=x></i><i id=f2></i><i id=f3 class=far></i></div>");
      insert(p, "e2", count, "n");
      p.engine->recalcStyle();
      EXPECT_EQ(p.order("e2"), "8");
      insert(p, "f2", count);
      p.engine->recalcStyle();
      EXPECT_EQ(p.order("f3"), "9");
    }
    if (web::testing::currentTestFailed()) break;
  }
  EXPECT_FALSE(es.hadException());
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

TEST(InvalidationCounts, SpellingsThatDifferOnlyInCaseKeepTheirDependencies) {
  auto set = [](Page& p, const char* id, const char* attr, const char* value) { p.el(id)->setAttribute(dom::QualifiedName::attribute(attr), AtomicString(value)); };
  const char16_t* body = u"<div id=a><i id=x class=x></i><i id=y class=y></i><i id=z class=z></i></div><b id=s></b><i id=sx class=x></i><i id=sy class=y></i>";
  auto markup = [&](const char16_t* doctype) {
    return String(doctype) + String(u"<style>.foo .x { order: 1 } .FOO .y { order: 2 } .Foo .z { order: 3 } #Bar .x { order: 4 } #bar .y { order: 5 }"
                                    u".foo + .x { order: 6 } .FOO + * + .y { order: 7 }</style>") + String(body);
  };
  {  // Selectors 4 §6.6: case-sensitive here, and each rule still answers for its own spelling.
    Page p(markup(u"<!DOCTYPE html>"));
    set(p, "a", "class", "foo");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "1");
    EXPECT_EQ(p.order("y"), "0");
    EXPECT_EQ(p.order("z"), "0");
    set(p, "a", "class", "FOO");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "0");
    EXPECT_EQ(p.order("y"), "2");
    set(p, "a", "class", "Foo");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("y"), "0");
    EXPECT_EQ(p.order("z"), "3");
    set(p, "a", "class", "");
    set(p, "a", "id", "bar");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "0");
    EXPECT_EQ(p.order("y"), "5");
    p.el("bar")->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("Bar"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "4");
    EXPECT_EQ(p.order("y"), "0");
    set(p, "s", "class", "foo");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("sx"), "6");
    EXPECT_EQ(p.order("sy"), "0");
    set(p, "s", "class", "FOO");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("sx"), "0");
    EXPECT_EQ(p.order("sy"), "7");
  }
  {  // Quirks: any spelling on the element reaches every rule.
    Page p(markup(u""));
    set(p, "a", "class", "fOO");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "1");
    EXPECT_EQ(p.order("y"), "2");
    EXPECT_EQ(p.order("z"), "3");
    set(p, "a", "class", "");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "0");
    EXPECT_EQ(p.order("z"), "0");
    set(p, "a", "id", "BAR");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x"), "4");
    EXPECT_EQ(p.order("y"), "5");
    set(p, "s", "class", "foo");
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("sx"), "6");
    EXPECT_EQ(p.order("sy"), "7");
  }
  // The lookup answers for any spelling, and a merged copy keeps what each sheet said.
  auto add = [](RuleFeatureSet& to, const char* text) {
    auto tokens = css::TokenizedText::tokenize(String(text).view());
    RefPtr<const css::SelectorList> list = css::parseSelectorList(tokens->range(), css::SelectorParserContext{css::ParserMode::Standards, nullptr, false, false, false, true});
    for (size_t i = 0; i < list->size(); ++i) to.addSelector(list->at(i));
  };
  RuleFeatureSet a, b, merged;
  add(a, ".foo .x");
  add(b, ".FOO .y");
  merged.merge(a);
  merged.merge(b);
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("about:blank"));
  RefPtr<dom::Document> doc = dom::Document::create(init);
  RefPtr<dom::Element> y = doc->createElement(AtomicString("i"), es_for_test());
  y->setAttribute(classAttr(), AtomicString("y"));
  ASSERT_TRUE(merged.classInvalidation(AtomicString("foo")));
  EXPECT_TRUE(merged.classInvalidation(AtomicString("foo")) == merged.classInvalidation(AtomicString("FOO")));
  EXPECT_TRUE(merged.classInvalidation(AtomicString("Foo"))->invalidatesElement(*y));
}

// HTML §4.16.3: a form and a fieldset are :valid or :invalid by the controls they hold, and only the control tells.
TEST(InvalidationCounts, FormAndFieldsetValidityFollowTheirControls) {
  Page p(u"<!DOCTYPE html><style>form:invalid .x { order: 1 } form:valid .y { order: 2 } fieldset:invalid .z { order: 3 } fieldset:valid .w { order: 4 } .h:has(form:invalid) { order: 5 }</style>"
         u"<div id=h class=h><form id=f><fieldset id=fs><fieldset id=inner><input id=in required></fieldset><i id=z class=z></i><i id=w class=w></i></fieldset><i id=x class=x></i><i id=y class=y></i></form></div>"
         u"<form id=f2><i id=x2 class=x></i><i id=y2 class=y></i></form><form id=f3><i id=x3 class=x></i><i id=y3 class=y></i></form><input id=a2 required form=f2><b id=other></b>");
  auto input = [&](const char* id) { return static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(p.el(id))); };
  auto attr = [](const char* name) { return dom::QualifiedName::attribute(name); };
  auto expectForm = [&](const char* x, const char* y, const char* want) {
    EXPECT_EQ(p.order(x), std::string(want) == "invalid" ? "1" : "0");
    EXPECT_EQ(p.order(y), std::string(want) == "valid" ? "2" : "0");
  };
  expectForm("x", "y", "invalid");
  EXPECT_EQ(p.order("z"), "3");
  EXPECT_EQ(p.order("h"), "5");
  // Typing makes the control valid: the form, both fieldsets and the :has() anchor follow, and nothing else restyles.
  input("in")->setValue(String("v"), es_for_test());
  EXPECT_EQ(p.recalculatedNames(), "h w x y z");
  expectForm("x", "y", "valid");
  EXPECT_EQ(p.order("z"), "0");
  EXPECT_EQ(p.order("w"), "4");
  EXPECT_EQ(p.order("h"), "0");
  input("in")->setValue(String(""), es_for_test());
  EXPECT_EQ(p.recalculatedNames(), "h w x y z");
  expectForm("x", "y", "invalid");
  EXPECT_EQ(p.order("z"), "3");
  EXPECT_EQ(p.order("w"), "0");
  EXPECT_EQ(p.order("h"), "5");
  // Disabled controls are barred from validation (§4.10.20.1).
  p.el("in")->setAttribute(attr("disabled"), AtomicString(""));
  p.engine->recalcStyle();
  expectForm("x", "y", "valid");
  EXPECT_EQ(p.order("w"), "4");
  p.el("in")->removeAttribute(attr("disabled"));
  p.engine->recalcStyle();
  expectForm("x", "y", "invalid");
  // A control owned through the form attribute, outside the form (§4.10.18.3).
  expectForm("x2", "y2", "invalid");
  input("a2")->setValue(String("v"), es_for_test());
  p.engine->recalcStyle();
  expectForm("x2", "y2", "valid");
  input("a2")->setValue(String(""), es_for_test());
  p.engine->recalcStyle();
  expectForm("x2", "y2", "invalid");
  expectForm("x3", "y3", "valid");
  // It moves to another form: both change, though nothing tells the old one.
  p.el("a2")->setAttribute(attr("form"), AtomicString("f3"));
  p.engine->recalcStyle();
  expectForm("x2", "y2", "valid");
  expectForm("x3", "y3", "invalid");
  // The form that the attribute names gets another id.
  p.el("f3")->setAttribute(attr("id"), AtomicString("f4"));
  p.engine->recalcStyle();
  expectForm("x3", "y3", "valid");
  p.el("f4")->setAttribute(attr("id"), AtomicString("f3"));
  p.engine->recalcStyle();
  expectForm("x3", "y3", "invalid");
  p.el("a2")->removeAttribute(attr("form"));
  p.engine->recalcStyle();
  expectForm("x3", "y3", "valid");
  // Controls arriving and leaving, on their own and inside a subtree.
  input("in")->setValue(String("v"), es_for_test());
  p.engine->recalcStyle();
  expectForm("x", "y", "valid");
  RefPtr<dom::Element> added = p.doc->createElement(AtomicString("input"), es_for_test());
  added->setAttribute(attr("required"), AtomicString(""));
  p.el("inner")->appendChild(added, es_for_test());
  p.engine->recalcStyle();
  expectForm("x", "y", "invalid");
  EXPECT_EQ(p.order("z"), "3");
  EXPECT_EQ(p.order("h"), "5");
  added->remove();
  p.engine->recalcStyle();
  expectForm("x", "y", "valid");
  EXPECT_EQ(p.order("z"), "0");
  EXPECT_EQ(p.order("h"), "0");
  RefPtr<dom::Element> wrapper = p.doc->createElement(AtomicString("div"), es_for_test());
  RefPtr<dom::Element> inside = p.doc->createElement(AtomicString("input"), es_for_test());
  inside->setAttribute(attr("required"), AtomicString(""));
  wrapper->appendChild(inside, es_for_test());
  p.el("f")->appendChild(wrapper, es_for_test());
  p.engine->recalcStyle();
  expectForm("x", "y", "invalid");
  EXPECT_EQ(p.order("z"), "0");  // outside the fieldset
  wrapper->remove();
  p.engine->recalcStyle();
  expectForm("x", "y", "valid");
  // A removed control whose owner is named by attribute.
  RefPtr<dom::Element> remote = p.doc->createElement(AtomicString("input"), es_for_test());
  remote->setAttribute(attr("required"), AtomicString(""));
  remote->setAttribute(attr("form"), AtomicString("f"));
  p.doc->body()->appendChild(remote, es_for_test());
  p.engine->recalcStyle();
  expectForm("x", "y", "invalid");
  EXPECT_EQ(p.order("z"), "0");
  remote->remove();
  p.engine->recalcStyle();
  expectForm("x", "y", "valid");
  // A rule on any element's validity reaches the owner by its state alone; its filter is the rule's compound (one element).
  Page q(u"<!DOCTYPE html><style>input:invalid { order: 1 }</style><form id=f><i id=i></i><input id=in required></form>");
  static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(q.el("in")))->setValue(String("v"), es_for_test());
  EXPECT_EQ(q.recalculatedNames(), "f in");
  // Without a rule on validity none of this is looked at.
  Page r(u"<!DOCTYPE html><style>.x { order: 1 }</style><form id=f><i id=i></i><input id=in required></form>");
  static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(r.el("in")))->setValue(String("v"), es_for_test());
  EXPECT_EQ(r.recalculatedNames(), "");
}

// :has() arguments whose features are not where the changed element is looked for.
TEST(InvalidationCounts, HasFeaturesAwayFromTheWalkUp) {
  auto attr = [](const char* name) { return dom::QualifiedName::attribute(name); };
  {  // Attributes behind a pseudo-class, and states that inherit: the anchor can be at the change or below it.
    Page p(u"<!DOCTYPE html><style>.a:has(> :read-write) { order: 1 } .l:has(> :any-link) { order: 2 } .d:has(:dir(rtl)) { order: 3 } .g:has(:lang(de)) { order: 4 }</style>"
           u"<div id=a1 class=a><i id=c1></i></div><div id=a2 class=a><i id=c2></i></div><div id=top><div id=a3 class=a><i id=c3></i></div></div>"
           u"<div id=l class=l><a id=link></a></div><div id=dt><div id=d class=d><i></i></div></div><div id=gt><div id=g class=g><i></i></div></div><b id=other></b>");
    // Deliberately ahead of Chrome, which restyles only the subtree of the element and leaves a1 stale until something
    // else restyles it (tests/probes/style-selectors-invalidation/invalidation.js).
    p.el("c1")->setAttribute(attr("contenteditable"), AtomicString("true"));
    EXPECT_EQ(p.recalculatedNames(), "a1 c1");
    EXPECT_EQ(p.order("a1"), "1");
    p.el("c1")->removeAttribute(attr("contenteditable"));
    EXPECT_EQ(p.recalculatedNames(), "a1 c1");
    EXPECT_EQ(p.order("a1"), "0");
    // (The UA sheet's :read-write rules restyle the editable subtree itself.)
    p.el("a2")->setAttribute(attr("contenteditable"), AtomicString("true"));
    EXPECT_EQ(p.recalculatedNames(), "a2 c2");
    EXPECT_EQ(p.order("a2"), "1");
    p.el("top")->setAttribute(attr("contenteditable"), AtomicString("true"));
    EXPECT_EQ(p.recalculatedNames(), "a3 c3 top");
    EXPECT_EQ(p.order("a3"), "1");
    p.el("top")->removeAttribute(attr("contenteditable"));
    EXPECT_EQ(p.recalculatedNames(), "a3 c3 top");
    EXPECT_EQ(p.order("a3"), "0");
    p.el("link")->setAttribute(attr("href"), AtomicString("#x"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("l"), "2");
    p.el("dt")->setAttribute(attr("dir"), AtomicString("rtl"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("d"), "3");
    p.el("gt")->setAttribute(attr("lang"), AtomicString("de"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("g"), "4");
  }
  {  // A compound of a logical combination left of a sibling combinator: on a sibling left of the anchor or of its ancestor.
    Page p(u"<!DOCTYPE html><style>.x:has(:is(.q + .x .y)) { order: 1 } .xs:has(:is(.q ~ * > .y)) { order: 2 } .xn:has(+ .y:is(.q ~ *)) { order: 3 } .xa:has(:is(.q + * .y)) { order: 4 } .xp:has(:is(:hover + .xp .y)) { order: 5 }</style>"
           u"<div><i id=q1></i><div id=x1 class=x><i class=y></i></div></div>"
           u"<div><i id=q2></i><i></i><div id=x2 class=xs><i class=y></i></div></div>"
           u"<div><i id=q3></i><i id=x3 class=xn></i><i class=y></i></div>"
           u"<div><i id=q4></i><div id=up><div id=x4 class=xa><i class=y></i></div></div></div>"
           u"<div><i id=q5></i><div id=x5 class=xp><i class=y></i></div></div>"
           u"<div id=ins><div id=x6 class=x><i class=y></i></div></div><b id=other></b>");
    p.toggle(*p.el("q1"), "q");
    EXPECT_EQ(p.recalculatedNames(), "q1 x1");
    EXPECT_EQ(p.order("x1"), "1");
    p.toggle(*p.el("q2"), "q");
    EXPECT_EQ(p.recalculatedNames(), "q2 x2");
    EXPECT_EQ(p.order("x2"), "2");
    p.toggle(*p.el("q3"), "q");
    EXPECT_EQ(p.recalculatedNames(), "q3 x3");
    EXPECT_EQ(p.order("x3"), "3");
    p.toggle(*p.el("q4"), "q");
    EXPECT_EQ(p.recalculatedNames(), "q4 x4");
    EXPECT_EQ(p.order("x4"), "4");
    p.doc->setHoverElement(p.el("q5"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x5"), "5");
    p.doc->setHoverElement(nullptr);
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("x5"), "0");
    p.snapshot();
    // Arrival and departure of that left compound.
    RefPtr<dom::Element> left = p.doc->createElement(AtomicString("i"), es_for_test());
    left->setAttribute(classAttr(), AtomicString("q"));
    p.el("ins")->insertBefore(left, p.el("x6"), es_for_test());
    EXPECT_EQ(p.recalculatedNames(), "ins x6");
    EXPECT_EQ(p.order("x6"), "1");
    left->remove();
    EXPECT_EQ(p.recalculatedNames(), "ins x6");
    EXPECT_EQ(p.order("x6"), "0");
  }
  {  // On the anchor itself, in a rule that restyles something else.
    Page p(u"<!DOCTYPE html><style>.a:has(:is(.u .v)) .c { order: 1 } .b:has(:is(:focus .v)) .c { order: 2 }</style>"
           u"<div id=a class=a><i class=v></i><i id=c class=c></i></div><div id=b class=b tabindex=0><i class=v></i><i id=d class=c></i></div>");
    p.toggle(*p.el("a"), "u");
    EXPECT_EQ(p.recalculatedNames(), "a c");
    EXPECT_EQ(p.order("c"), "1");
    p.doc->setFocusedElement(p.el("b"));
    p.engine->recalcStyle();
    EXPECT_EQ(p.order("d"), "2");
  }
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

// Nested rules that combine sibling combinators on every level, at the parser's depth (css/parser/parser.h): every rule
// rereads its parents at every position they can take. No script, a few KB of CSS: this must not freeze a page.
TEST(InvalidationStress, DeepNestedRulesCannotFreezeTheFirstRecalc) {
  auto nested = [](int depth, bool distinct) {
    std::string css, close;
    for (int i = 0; i < depth; ++i) {
      const std::string n = distinct ? std::to_string(i) : "";
      css += ".a" + n + ", & .b" + n + ", & + .c" + n + " {";
      close += "}";
    }
    return css + "order: 1" + close;
  };
  for (int depth : {8, 20, 40, 60, 100, 128, 160, css::kMaxBlockNesting - 1}) {
    for (bool distinct : {false, true}) {
      // A nested `.a` means `& .a`: the innermost rule asks for a chain as deep as the nesting.
      std::string chain, close;
      for (int i = 0; i + 1 < depth; ++i) {
        chain += i ? "<i></i><div class='a b c'>" : "<div id=top class='a b c'>";
        close += "</div>";
      }
      const auto start = std::chrono::steady_clock::now();
      Page p(String::fromUtf8("<!DOCTYPE html><style>" + nested(depth, distinct) + " .p1 .t1 { order: 2 } .p2 + .t2 { order: 3 } .p3:has(.t3) { order: 4 }</style>"
                              "<div id=p1><i id=t1 class=t1></i></div><i id=p2></i><i id=t2 class=t2></i><div id=p3 class=p3><i id=t3></i></div>" + chain + "<i id=deep class='a b c'></i>" + close));
      const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      std::printf("[deep nesting] depth %d%s: first recalc %.0f ms; %s\n", depth, distinct ? " (distinct names)" : "", firstMs,
                  p.engine->authorRules(*p.doc)->features().invalidatesEverything() ? "read in part, any change restyles" : "read");
      EXPECT_LT(firstMs, 10000.0);  // about 100 ms on an idle machine
      if (web::testing::currentTestFailed()) return;
      // Whether or not the sheet was given up on, what depends on it stays right.
      if (!distinct) {
        EXPECT_EQ(p.order("deep"), "1");
        p.el("top")->setAttribute(classAttr(), AtomicString(""));
        p.engine->recalcStyle();
        EXPECT_EQ(p.order("deep"), "0");
        p.el("top")->setAttribute(classAttr(), AtomicString("a b c"));
        p.engine->recalcStyle();
        EXPECT_EQ(p.order("deep"), "1");
      }
      p.toggle(*p.el("p1"), "p1");
      p.toggle(*p.el("p2"), "p2");
      p.toggle(*p.el("t3"), "t3");
      p.engine->recalcStyle();
      EXPECT_EQ(p.order("t1"), "2");
      EXPECT_EQ(p.order("t2"), "3");
      EXPECT_EQ(p.order("p3"), "4");
      if (web::testing::currentTestFailed()) return;
    }
  }
  // Other ways of multiplying what is read, over a chain matching can walk.
  std::string chain, chainEnd;
  for (int i = 0; i < 40; ++i) {
    chain += "<i class='c d'></i><div class='a b c d e f g'>";
    chainEnd += "</div>";
  }
  for (const char* shape : {".a, & ~ .b, & + .c, &:is(.d, .e) ~ .f, :not(&) + .g", "&, & + .a, :has(& + .b), :is(& ~ .c) .d", ".a:has(& .b), & ~ .c:has(+ &)",
                            ":not(&) .a, :not(& .b) ~ .c, :nth-child(2n of &) + .d", "&.a, &.b, &.c, &.d, &.e, &.f",
                            ".a, .a1, .a2, .a3, .a4, .a5, .a6, .a7, .a8, .a9, & .b, & + .b1, & ~ .b2, & > .b3, & .b4 + .b5, :is(&) ~ .b6"}) {
    for (int depth : {10, 30, css::kMaxBlockNesting - 1}) {
      std::string css, close;
      for (int i = 0; i < depth; ++i) {
        css += std::string(shape) + " {";
        close += "}";
      }
      const auto start = std::chrono::steady_clock::now();
      Page p(String::fromUtf8("<!DOCTYPE html><style>" + css + "order: 1" + close + "</style>" + chain + "<i id=deep class='a b c'></i>" + chainEnd));
      const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      EXPECT_LT(firstMs, 10000.0);
      if (web::testing::currentTestFailed()) return;
    }
  }
}

// What the budget costs real sheets: nothing, however large they are.
TEST(InvalidationStress, ReadingBudgetLeavesOrdinarySheetsAlone) {
  std::string flat, nestedRules;
  for (int i = 0; i < 20000; ++i) flat += ".r" + std::to_string(i) + " > .q:is(.a, .b) + .s, #i" + std::to_string(i) + " .t { order: 1 }\n";
  for (int i = 0; i < 300; ++i) {
    const std::string n = std::to_string(i);
    nestedRules += ".p" + n + ", .q" + n + " { & .a, & > .b { & .c, & + .d { & .e, &:hover { order: 1 } } } }\n";
  }
  for (const std::string* css : {&flat, &nestedRules}) {
    Page p(String::fromUtf8("<!DOCTYPE html><style>" + *css + "</style><div id=p><i id=t class=s></i></div>"));
    const RuleSet* rules = p.engine->authorRules(*p.doc);
    ASSERT_TRUE(rules);
    EXPECT_FALSE(rules->features().invalidatesEverything());
  }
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

// What finds the old first and last child, or the old neighbour, across a fragment must not cost per node what the
// fragment or the list built so far costs. Nothing here recalculates until the end.
TEST(InvalidationStress, FragmentsAndNodeByNodeListsStayLinear) {
  Page p(u"<!DOCTYPE html><style>li:first-child { order: 1 } li:last-child { order: 2 } ul:empty + i { order: 3 } .x + li { order: 4 } li + li { order: 5 } .x ~ .y { order: 6 }</style>"
         u"<ul id=a><li class=x id=a1></li><li id=a2></li></ul><ul id=b><li class=x id=b1></li><li id=b2></li></ul><ul id=c></ul><i id=ci></i><ul id=d><li class=x id=d1></li><li id=d2></li></ul>");
  EXPECT_EQ(p.order("ci"), "3");
  ExceptionState es;
  auto timed = [&](const char* what, auto&& f) {
    const auto start = std::chrono::steady_clock::now();
    f();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("[invalidation] %s, before the recalc: %.1f ms\n", what, ms);
    EXPECT_LT(ms, 5000.0);
  };
  constexpr int kNodes = 10000;
  std::vector<RefPtr<dom::Node>> nodes;
  auto make = [&]() {
    nodes.clear();
    for (int i = 0; i < kNodes; ++i) nodes.push_back(madeElement(p, "li"));
  };
  make();
  timed("10,000 nodes in one append", [&] { p.el("a")->append(std::move(nodes), es); });
  make();
  timed("10,000 nodes in one prepend", [&] { p.el("a")->prepend(std::move(nodes), es); });
  make();
  timed("10,000 nodes appended one by one", [&] { for (auto& n : nodes) p.el("b")->appendChild(n, es); });
  make();
  timed("10,000 nodes inserted in front one by one", [&] { for (auto& n : nodes) p.el("b")->insertBefore(n, p.el("b")->firstChild(), es); });
  make();
  timed("10,000 nodes inserted in order before the same old child", [&] { for (auto& n : nodes) p.el("b")->insertBefore(n, p.el("b1"), es); });
  make();
  timed("10,000 nodes appended one by one to an empty list", [&] { for (auto& n : nodes) p.el("c")->appendChild(n, es); });
  make();
  timed("10,000 nodes inserted in order after the same old child", [&] {
    dom::Node* reference = p.el("d2");
    for (auto& n : nodes) p.el("d")->insertBefore(n, reference, es);
  });
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("a1"), "5");  // no longer first, no longer after a .x
  EXPECT_EQ(p.order("b1"), "5");
  EXPECT_EQ(p.order("ci"), "0");
  EXPECT_EQ(p.order("d2"), "2");
  EXPECT_FALSE(es.hadException());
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

TEST(InvalidationCounts, ElementStatesFromDomAndHtml) {
  Page p(u"<!DOCTYPE html><style>input:checked + .a { order: 1 } fieldset:disabled .b { order: 2 } :required ~ .c { order: 3 } details:open > .d { order: 4 }"
         u":read-write .e { order: 5 } :any-link .f { order: 6 } :lang(de) .g { order: 7 } :dir(rtl) .h { order: 8 } :defined > .i { order: 9 } :state(busy) .j { order: 10 }"
         u":popover-open .k { order: 11 } :placeholder-shown + .l { order: 12 } #tw:focus-within > .z { order: 13 }</style>"
         u"<input id=cb type=checkbox><i id=a class=a></i><fieldset id=fs><i id=b class=b></i></fieldset><input id=rq><i id=c class=c></i>"
         u"<details id=dt><i id=d class=d></i></details><div id=ce><i id=e class=e></i></div><a id=l><i id=f class=f></i></a>"
         u"<div id=lg><i id=g class=g></i></div><div id=dr><div><i id=h class=h></i></div></div><div id=ph><input id=pi placeholder=x><i id=lp class=l></i></div>"
         u"<div id=tw><i id=z class=z></i><div id=tt><input id=fi></div></div>");
  auto on = [&](const char* id, const char* name, const char* value = "") { p.el(id)->setAttribute(dom::QualifiedName::attribute(name), AtomicString(value)); };
  static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(p.el("cb")))->setChecked(true);
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("a"), "1");
  on("fs", "disabled");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("b"), "2");
  on("rq", "required");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("c"), "3");
  on("dt", "open");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("d"), "4");
  on("ce", "contenteditable");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("e"), "5");
  on("l", "href", "#x");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("f"), "6");
  on("lg", "lang", "de");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("g"), "7");
  on("dr", "dir", "rtl");
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("h"), "8");
  static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(p.el("pi")))->setValue(String("v"), es_for_test());
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("lp"), "0");
  static_cast<html::HTMLInputElement*>(static_cast<html::HTMLElement*>(p.el("pi")))->setValue(String(""), es_for_test());
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("lp"), "12");
  // :focus-within holds for the ancestors of the focused element; moving it out takes the state away from them, and
  // dom reports nothing about that.
  p.doc->setFocusedElement(p.el("fi"));
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("z"), "13");
  RefPtr<dom::Element> moved(p.el("tt"));
  moved->remove();
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("z"), "0");
  p.el("tw")->appendChild(moved, es_for_test());
  p.engine->recalcStyle();
  EXPECT_EQ(p.order("z"), "13");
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
    int action = static_cast<int>(rng() % 12);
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
      case 10: case 11: {
        // One fragment: dom links all of it before it tells style about the first node.
        std::vector<RefPtr<dom::Node>> nodes;
        for (uint32_t i = 0, n = 2 + rng() % 2; i < n; ++i) {
          RefPtr<dom::Element> made = p.doc->createElement(AtomicString(tags[rng() % 4]), es);
          if (rng() % 2) made->setAttribute(classAttr(), AtomicString(classes[rng() % 4]));
          made->setAttribute(dom::QualifiedName::attribute("id"), AtomicString(String::fromUtf8("n" + std::to_string(nextId++))));
          nodes.push_back(made);
          if (rng() % 4 == 0) nodes.push_back(p.doc->createTextNode("t"));
        }
        dom::Element* moved = pick();  // an element of the page among them, as in append(existing, new)
        if (rng() % 3 == 0 && moved != p.doc->body() && !moved->contains(e)) nodes.push_back(RefPtr<dom::Node>(moved));
        ExceptionState fes;
        const uint32_t where = rng() % 5;
        if (where == 0) e->prepend(std::move(nodes), fes);
        else if (where == 1) e->append(std::move(nodes), fes);
        else if (where == 2) e->replaceChildren(std::move(nodes), fes);
        else {
          RefPtr<dom::DocumentFragment> fragment = p.doc->createDocumentFragment();
          for (RefPtr<dom::Node>& n : nodes) fragment->appendChild(n, fes);
          dom::Node* reference = e->firstChild();
          for (uint32_t i = rng() % 4; reference && i; --i) reference = reference->nextSibling();
          e->insertBefore(RefPtr<dom::Node>(fragment), reference, fes);
        }
        what = "fragment";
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
      ":has(:hover)", ":has(> :hover)", ":has(+ :hover)", ":has(:focus)", ".a:has(.b:hover)", ":has(:hover) .a", ":has(:first-child)", ":has(> :last-child.a)", ":has(:nth-child(2))", ":has(:empty)", ":has(:is(.a .b))", ":has(:is(.a + .b))", ":has(:not(.a .b))", ".a:has(:is(section .b))", ".b:has(:is(.a + .c .b))", ".b:has(:is(.a ~ * > .b))", ".c:has(+ .b:is(.a ~ *))", ".a:has(:is(.c + * .b))", ":has(:is(.a ~ .b))", ".a .c, .A .b", "#k1 + .a, #K1 + .b", ":has([data-x])", ":has(#k1)", "[data-x]:has(> .a)", "#k1:has(.a)", ":nth-child(2 of :has(.a))", ":nth-child(1 of :hover)",
  };
  for (const char* s : selectors) {
    for (uint32_t seed : {1u, 2u, 3u}) {
      differential(s, seed);
      if (web::testing::currentTestFailed()) return;
    }
  }
}

namespace {

// The oracle for what a query cannot reach (shadow trees, ::part(), ::slotted(), pseudo-elements): the stored styles after
// the incremental recalc must equal a full restyle of the document.
void differentialFullRestyle(const char* docRule, const char* shadowRule, uint32_t seed) {
  std::string html = "<!DOCTYPE html><style>";
  html += docRule;
  html += " { order: 7; content: 'x' }</style><div id=c><div id=h1 class=host><template shadowrootmode=open><style>";
  html += shadowRule;
  html += " { order: 8; content: 'x' }</style><span id=s1 class=in part=p1><slot></slot></span><div id=s2 class=in2><slot name=n></slot><i id=s5></i></div>"
          "<x-i id=s3 exportparts='ip:fw'><template shadowrootmode=open><u id=t1 part=ip></u></template><q id=s4></q></x-i></template>"
          "<b id=l1 class=lc></b><b id=l2 slot=n></b><b id=l3></b></div></div><div id=o></div>";
  Page p(String::fromUtf8(html));
  ExceptionState es;
  std::mt19937 rng(seed);
  const char* classes[] = {"a", "b"};
  auto all = [&]() {
    std::vector<dom::Element*> out;
    p.forEachElement([&](dom::Element& e) {
      if (!(e.localName() == "style") && !(e.localName() == "html") && !(e.localName() == "head") && !(e.localName() == "body")) out.push_back(&e);
    });
    return out;
  };
  auto read = [&]() {
    std::vector<std::string> values;
    p.forEachElement([&](dom::Element& e) {
      std::string v = e.localName().toUtf8() + "#" + e.idAttribute().toUtf8() + "=";
      v += e.computedStyle() ? std::to_string(e.computedStyle()->order()) : "none";
      const auto& before = e.pseudoElementStyle(dom::PseudoKey(dom::PseudoId::Before));
      v += before ? "+b" + std::to_string(before->order()) : "";
      values.push_back(std::move(v));
    });
    return values;
  };
  for (int step = 0; step < 40; ++step) {
    auto elements = all();
    if (elements.empty()) return;
    dom::Element* e = elements[rng() % elements.size()];
    const char* what = "";
    switch (rng() % 8) {
      case 0: case 1: case 2:
        p.toggle(*e, classes[rng() % 2]);
        what = "class";
        break;
      case 3: {
        const auto name = dom::QualifiedName::attribute(rng() % 2 ? "part" : "exportparts");
        if (e->hasAttribute(name)) e->removeAttribute(name);
        else e->setAttribute(name, AtomicString(rng() % 2 ? "p1" : "ip:p1"));
        what = "part";
        break;
      }
      case 4: {
        const auto name = dom::QualifiedName::attribute("slot");
        if (e->hasAttribute(name)) e->removeAttribute(name);
        else e->setAttribute(name, AtomicString("n"));
        what = "slot";
        break;
      }
      case 5: {
        RefPtr<dom::Element> n = p.doc->createElement(AtomicString(rng() % 2 ? "i" : "b"), es);
        if (rng() % 2) n->setAttribute(classAttr(), AtomicString(classes[rng() % 2]));
        if (rng() % 2) {
          e->appendChild(n, es);
          what = "insert";
        } else {
          RefPtr<dom::Element> second = p.doc->createElement(AtomicString(rng() % 2 ? "i" : "b"), es);
          if (rng() % 2) second->setAttribute(classAttr(), AtomicString(classes[rng() % 2]));
          std::vector<RefPtr<dom::Node>> nodes{n, second};
          ExceptionState fes;
          if (rng() % 2) e->prepend(std::move(nodes), fes);
          else e->append(std::move(nodes), fes);
          what = "fragment";
        }
        break;
      }
      case 6:
        if (!(e->localName() == "slot") && !e->authorShadowRoot()) e->remove();
        what = "remove";
        break;
      default:
        p.doc->setHoverElement(rng() % 3 ? elements[rng() % elements.size()] : nullptr);
        what = "hover";
        break;
    }
    p.engine->recalcStyle();
    const std::vector<std::string> incremental = read();
    p.doc->documentElement()->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    p.engine->recalcStyle();
    const std::vector<std::string> full = read();
    if (incremental != full) {
      std::string difference;
      for (size_t i = 0; i < incremental.size() && i < full.size(); ++i) {
        if (incremental[i] != full[i]) difference += " [" + incremental[i] + " vs " + full[i] + "]";
      }
      EXPECT_EQ(difference, "") << docRule << " / " << shadowRule << " seed " << seed << " step " << step << " after " << what;
      return;
    }
  }
}

}  // namespace

TEST(InvalidationDifferential, ShadowRulesAgreeWithAFullRestyle) {
  const char* docRules[] = {".a::part(p1)", ".a::part(fw)", ".a ::part(p1)", "::part(p1):hover", ".a > .b", ".a .lc", ".a::before", ".a + .b::before", ":hover::before", ".a:has(.b)::before", ".host:has(.a)", ".a::part(p1)::before", "::part(p1):hover::before", ".a.host", ".a > .host > .lc::before"};
  const char* shadowRules[] = {":host(.a) .in", ":host(.a)", ":host(:hover) .in", ":host-context(.a) .in", ":host-context(.a)", ".a ::slotted(.b)", "::slotted(.a)", "slot::slotted(.a)", ".a::slotted(*)",
                               ":host(.a) ::slotted(*)", ":host:has(.a)", ":host:has(.a) .in", ":host(:not(.a)) .in", ":host(:is(.a, .b)) > *", ".a .b", ".a + .b", "x-i::part(ip)", ".a::part(ip)", ":host .a", ":host > .a", "slot + .a", ".a slot", "::slotted(:hover)", ":host(:hover)", ":host(:hover)::before", ":host-context(:hover) .in", ":host-context(.a)::before", ".a::slotted(*)::before", "::slotted(.a)::before", ":host(.a)::before", ":host::before", ".a::before", ":host:has(> .a)", ":host:has(> .a)::after", ":host:has(:hover)", ":host:has(:hover) .in", ".a:has(.b)", "*:has(.a)", ":has(+ .a)"};
  for (const char* rule : docRules) {
    for (uint32_t seed : {1u, 2u, 3u, 4u}) {
      differentialFullRestyle(rule, ".never", seed);
      if (web::testing::currentTestFailed()) return;
    }
  }
  for (const char* rule : shadowRules) {
    for (uint32_t seed : {1u, 2u, 3u, 4u}) {
      differentialFullRestyle(".never", rule, seed);
      if (web::testing::currentTestFailed()) return;
    }
  }
}

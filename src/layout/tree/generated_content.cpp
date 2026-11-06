// Generated boxes keyed by dom::PseudoKey (docs/design/layout.md §2-§3): ::before/::after from `content` (CSS Content 3
// §2, CSS Pseudo 4 §2.1), ::marker (CSS Lists 3 §3), ::backdrop, nested pseudos (::before::marker), argument pseudos
// (::view-transition-*(name), ::scroll-button(), ::picker()) and the scroll marker group (CSS Overflow 5 §3).
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/rule_set.h"
#include "style/types/content.h"

namespace web::layout {

namespace {

using dom::PseudoId;
using dom::PseudoKey;

// The items of `content`; a style built by hand may carry only the computed value (strings), not the typed data.
std::vector<style::ContentItem> contentItems(const style::ComputedStyle& s) {
  const style::ContentData& data = s.contentData();
  if (data.mode == style::ContentData::Mode::Items) return data.items;
  std::vector<style::ContentItem> out;
  const css::CSSValue* v = s.content().get();
  if (!v) return out;
  auto add = [&](const css::CSSValue& item) {
    if (!item.is<css::CSSStringValue>()) return;
    style::ContentItem text;
    text.text = item.to<css::CSSStringValue>().value();
    out.push_back(std::move(text));
  };
  if (v->is<css::CSSValueList>())
    for (const auto& item : v->to<css::CSSValueList>().items()) add(*item);
  else
    add(*v);
  return out;
}

bool contentIsNone(const style::ComputedStyle& s) {
  const style::ContentData& data = s.contentData();
  if (data.mode == style::ContentData::Mode::Items) return false;
  const css::CSSValue* v = s.content().get();
  return !v || v->isKeyword(css::Keyword::None) || v->isKeyword(css::Keyword::Normal);
}

// CSS Pseudo 4 §2.1 and the Chrome additions: these generate a box only with `content`; the rest always (their style
// exists only when the feature that creates them is active).
bool needsContentToGenerate(PseudoId id) {
  switch (id) {
    case PseudoId::Before: case PseudoId::After: case PseudoId::ScrollButton: case PseudoId::ScrollMarker:
    case PseudoId::Checkmark: case PseudoId::PickerIcon:
      return true;
    default:
      return false;
  }
}

css::PseudoElement cssPseudoFor(PseudoId id) {
  switch (id) {
    case PseudoId::ScrollButton: return css::PseudoElement::ScrollButton;
    case PseudoId::ScrollMarker: return css::PseudoElement::ScrollMarker;
    case PseudoId::ScrollMarkerGroup: return css::PseudoElement::ScrollMarkerGroup;
    case PseudoId::PickerIcon: return css::PseudoElement::PickerIcon;
    default: return css::PseudoElement::Picker;
  }
}

}  // namespace

// The style of a generated pseudo that style recalc does not store (only ::before, ::after, ::marker and ::backdrop are).
std::shared_ptr<const style::ComputedStyle> LayoutTreeBuilder::resolveExtraPseudo(dom::Element& element, const PseudoKey& key,
                                                                                 const style::ComputedStyle& parent) const {
  if (const auto& stored = element.pseudoElementStyle(key)) return stored;
  style::StyleEngine* engine = view_.styleEngine();
  if (!engine) return nullptr;
  // Rule lookup is per element; the rule-set check keeps pages that never use these pseudos from paying for it.
  const css::PseudoElement pseudo = cssPseudoFor(key.id);
  const style::RuleSet* doc = engine->authorRules(view_.document());
  const style::RuleSet* scope = engine->authorRules(element.treeScope());
  if ((!doc || !doc->pseudoElementRules(pseudo)) && (!scope || !scope->pseudoElementRules(pseudo)) &&
      !engine->userAgentRules().pseudoElementRules(pseudo))
    return nullptr;
  return engine->resolvePseudoStyle(element, key, parent);
}

// The children of a box generated from `content`: one text per string, counter, counters or quote, one image per image
// (CSS Content 3 §2). CounterTree fills in the counter and quote texts, in tree order, after building.
void LayoutTreeBuilder::attachGeneratedContent(const style::ComputedStyle& style, LayoutObject& box) {
  const std::shared_ptr<const style::ComputedStyle>& s = box.styleRef();
  for (const style::ContentItem& item : contentItems(style)) {
    if (item.kind == style::ContentItem::Kind::Image) {
      style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(*s);
      b.setDisplay(style::EDisplay::Inline);
      box.insertChild(std::make_unique<LayoutGeneratedImage>(b.build(), item.image), nullptr);
      continue;
    }
    if (item.kind == style::ContentItem::Kind::Text) {
      if (!item.text.isEmpty()) box.insertChild(std::make_unique<LayoutText>(nullptr, s, item.text), nullptr);
      continue;
    }
    auto text = std::make_unique<LayoutText>(nullptr, s, String());
    text->setContentItem(item);
    box.insertChild(std::move(text), nullptr);
    view_.setHasCounterUsers(true);
  }
  markChildListChanged(box);
}

// The style of a ::marker: the stored one, or resolved for those style recalc does not store (nested in a pseudo-element,
// on an inline list item). CSS Lists 3 §3.1 applies even with no engine to ask (hand-built styles).
std::shared_ptr<const style::ComputedStyle> LayoutTreeBuilder::markerStyle(dom::Element& element, const PseudoKey& key,
                                                                           const style::ComputedStyle& itemStyle) const {
  std::shared_ptr<const style::ComputedStyle> s = element.pseudoElementStyle(key);
  if (!s && view_.styleEngine()) s = view_.styleEngine()->resolvePseudoStyle(element, key, itemStyle);
  if (s) return s;
  style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(itemStyle);
  b.setDisplay(itemStyle.listStylePosition() == style::EListStylePosition::Inside ? style::EDisplay::Inline
                                                                                  : style::EDisplay::InlineBlock);
  return b.build();
}

// CSS Lists 3 §3.1-§3.5: `content: normal` shows list-style-image, else list-style-type, and nothing with neither; other
// `content` values generate like ::before. An outside marker is a LayoutListMarker, an inside one an inline.
LayoutTreeBuilder::MarkerPlan LayoutTreeBuilder::planMarker(dom::Element& element, const PseudoKey& key,
                                                            const style::ComputedStyle& itemStyle, const LayoutObject& item) const {
  MarkerPlan plan;
  plan.style = markerStyle(element, key, itemStyle);
  const style::ComputedStyle& s = *plan.style;
  if (s.isDisplayNone() || s.contentData().isNone()) return plan;
  plan.normal = s.contentData().isNormal();
  if (plan.normal) plan.image = s.listStyleImage();
  plan.showsImage = plan.image && !plan.image->errorOccurred();
  if (plan.normal && !plan.showsImage && s.listStyleType().kind == style::ListStyleType::Kind::None) return plan;
  plan.generates = true;
  plan.inside = s.display() == style::EDisplay::Inline || item.isInline();
  return plan;
}

// Whether `existing` is what attachMarker would make from `plan`. A style change does not say so by itself: list-style
// only asks for layout, and a nested marker's style is not stored, so no difference is ever merged for it. Compares with
// the style the marker box still has, which is the one it was built from: StyleImage objects are new on each resolve,
// their values are not, and the marker text follows the style when the counters run.
bool LayoutTreeBuilder::markerIsCurrent(const LayoutObject* existing, const MarkerPlan& plan) {
  if (!existing || !plan.generates) return !existing && !plan.generates;
  if (existing->isListMarker() == plan.inside) return false;
  const style::ComputedStyle& old = existing->style();
  if (!(old.contentData() == plan.style->contentData())) return false;
  if (!plan.normal) return true;
  const LayoutObject* child = existing->firstChild();
  const bool hasImage = child && child->kind() == LayoutObjectKind::Replaced;
  if (hasImage != plan.showsImage) return false;
  return !hasImage || old.listStyleImageValue() == plan.style->listStyleImageValue();
}

void LayoutTreeBuilder::attachMarker(dom::Element& element, const PseudoKey* outer, const style::ComputedStyle& itemStyle,
                                     LayoutObject& item) {
  PseudoKey key(PseudoId::Marker, AtomicString(), outer);
  MarkerPlan plan = planMarker(element, key, itemStyle, item);
  if (!plan.generates) return;
  const std::shared_ptr<const style::ComputedStyle>& s = plan.style;
  std::unique_ptr<LayoutObject> owned;
  if (plan.inside) owned = std::make_unique<LayoutInline>(&element, s, key);
  else owned = std::make_unique<LayoutListMarker>(element, s, key);
  LayoutObject* marker = owned.get();
  item.insertChild(std::move(owned), item.firstChild());
  if (!plan.normal) {
    attachGeneratedContent(*s, *marker);
  } else if (plan.showsImage) {
    style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(*s);
    b.setDisplay(style::EDisplay::Inline);
    marker->insertChild(std::make_unique<LayoutGeneratedImage>(b.build(), plan.image), nullptr);
  } else {
    marker->insertChild(std::make_unique<LayoutText>(nullptr, s, String()), nullptr);  // CounterTree fills it
  }
  view_.setHasCounterUsers(true);
  markChildListChanged(*marker);
  markChildListChanged(item);
}

// One generated box: `display: contents` on a pseudo-element is an inline without box decorations, so its content still
// has one object to hang from; everything else follows the computed display (blockified by style where it applies).
LayoutObject* LayoutTreeBuilder::attachPseudo(dom::Element& element, const PseudoKey& key,
                                              std::shared_ptr<const style::ComputedStyle> s, AttachContext& ctx) {
  if (!s || s->isDisplayNone() || ctx.depth >= kMaxTreeDepth) return nullptr;
  if (element.pseudoElementLayoutObject(key)) return nullptr;
  if (needsContentToGenerate(key.id) && contentIsNone(*s)) return nullptr;
  std::unique_ptr<LayoutObject> owned;
  if (s->isDisplayContents()) {
    style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(*s);
    b.setDisplay(style::EDisplay::Inline);
    owned = std::make_unique<LayoutInline>(&element, b.build(), key);
  } else if (s->display() == style::EDisplay::Inline || s->display() == style::EDisplay::RubyText) {
    owned = std::make_unique<LayoutInline>(&element, s, key);
  } else {
    owned = std::make_unique<LayoutBox>(&element, s, key);
  }
  LayoutObject* box = insert(std::move(owned), ctx);
  if (styleIsListItem(*s)) attachMarker(element, &key, *s, *box);
  attachGeneratedContent(*s, *box);
  attachNestedPseudos(element, key, *box, ctx.depth + 1);
  return box;
}

// Stored styles whose key nests inside `key` (`::after::marker`), and the ::view-transition tree: group(name) inside
// ::view-transition, image-pair(name) inside the group, old(name)/new(name) inside the pair (CSS View Transitions 1 §3).
void LayoutTreeBuilder::attachNestedPseudos(dom::Element& element, const PseudoKey& key, LayoutObject& box, int depth) {
  struct Child {
    std::shared_ptr<const style::ComputedStyle> style;
    PseudoId id;
    AtomicString argument;
    bool chained;
  };
  std::vector<Child> children;
  element.forEachPseudoElementData([&](const PseudoKey& k, const auto& s, LayoutObject*) {
    if (!s) return;
    const bool chained = k.parent && *k.parent == key;
    const bool flatTree = !k.parent &&
                          ((key.id == PseudoId::ViewTransition && k.id == PseudoId::ViewTransitionGroup) ||
                           (key.id == PseudoId::ViewTransitionGroup && k.id == PseudoId::ViewTransitionImagePair &&
                            k.argument == key.argument) ||
                           (key.id == PseudoId::ViewTransitionImagePair &&
                            (k.id == PseudoId::ViewTransitionOld || k.id == PseudoId::ViewTransitionNew) &&
                            k.argument == key.argument));
    if (chained || flatTree) children.push_back({s, k.id, k.argument, chained});
  });
  AttachContext ctx;
  ctx.parent = &box;
  ctx.depth = depth;
  for (const Child& c : children) {
    PseudoKey child(c.id, c.argument, c.chained ? &key : nullptr);
    attachPseudo(element, child, c.style, ctx);
  }
}

// Pseudo-elements of customizable selects and the like (CSS Form Control Styling 1, as Chrome ships it): whoever
// implements the control stores the style, or the rules target it on a base-select <select>.
void LayoutTreeBuilder::attachControlPseudos(dom::Element& element, const style::ComputedStyle& s, AttachContext& ctx) {
  static const AtomicString kSelect("select");
  const bool baseSelect = element.localName() == kSelect && s.appearance() == style::EAppearance::BaseSelect;
  for (const PseudoKey& key : {PseudoKey(PseudoId::PickerIcon), PseudoKey(PseudoId::Picker, kSelect)}) {
    std::shared_ptr<const style::ComputedStyle> pseudo = element.pseudoElementStyle(key);
    if (!pseudo && baseSelect) pseudo = resolveExtraPseudo(element, key, s);
    if (pseudo) attachPseudo(element, key, std::move(pseudo), ctx);
  }
}

void LayoutTreeBuilder::attachStandardPseudo(dom::Element& element, PseudoId id, AttachContext& ctx) {
  PseudoKey key(id);
  const auto& s = element.pseudoElementStyle(key);
  if (s) attachPseudo(element, key, s, ctx);
}

// CSS Overflow 5 §3: ::scroll-button() and ::scroll-marker-group are generated next to the scroll container, as
// siblings of its box (Blink's AttachPrecedingPseudoElements / AttachSucceedingPseudoElements).
void LayoutTreeBuilder::attachScrollPseudos(dom::Element& element, const style::ComputedStyle& s, AttachContext& ctx,
                                            bool preceding) {
  using style::EOverflow;
  auto scrolls = [](EOverflow o) { return o == EOverflow::Hidden || o == EOverflow::Scroll || o == EOverflow::Auto; };
  if (!scrolls(s.overflowX()) && !scrolls(s.overflowY())) return;
  const style::ScrollMarkerGroup& group = s.scrollMarkerGroup();
  if (!group.none && group.after != preceding) {
    PseudoKey key(PseudoId::ScrollMarkerGroup);
    if (LayoutObject* box = attachPseudo(element, key, resolveExtraPseudo(element, key, s), ctx))
      attachScrollMarkers(element, *box);
  }
  if (!preceding) return;
  // Chrome's order: the logical buttons, then the physical ones.
  static const char* const kDirections[] = {"block-start", "inline-start", "inline-end", "block-end",
                                            "up", "left", "right", "down"};
  for (const char* direction : kDirections) {
    PseudoKey key(PseudoId::ScrollButton, AtomicString(direction));
    attachPseudo(element, key, resolveExtraPseudo(element, key, s), ctx);
  }
}

// CSS Overflow 5 §3.2: the ::scroll-marker of each element whose nearest scroll container is `scroller` becomes a child
// of that scroller's group.
void LayoutTreeBuilder::attachScrollMarkers(dom::Element& scroller, LayoutObject& group) {
  AttachContext ctx;
  ctx.parent = &group;
  ctx.depth = depthOf(group);
  const PseudoKey key(PseudoId::ScrollMarker);
  for (dom::Node* n = dom::FlatTreeTraversal::firstChild(scroller); n;) {
    bool descend = true;
    if (n->isElementNode()) {
      auto& element = static_cast<dom::Element&>(*n);
      const auto& s = element.computedStyle();
      if (!s || s->isDisplayNone()) {
        descend = false;
      } else {
        attachPseudo(element, key, resolveExtraPseudo(element, key, *s), ctx);
        descend = s->overflowX() == style::EOverflow::Visible && s->overflowY() == style::EOverflow::Visible;
      }
    }
    n = descend ? dom::FlatTreeTraversal::next(*n, &scroller) : dom::FlatTreeTraversal::nextSkippingChildren(*n, &scroller);
  }
}

// The ::view-transition tree hangs from the root element's style and paints above the top layer: a child of the view.
void LayoutTreeBuilder::attachViewTransitionTree(dom::Element& root) {
  const PseudoKey key(PseudoId::ViewTransition);
  const auto& s = root.pseudoElementStyle(key);
  LayoutObject* existing = root.pseudoElementLayoutObject(key);
  if (!s) {
    if (existing) destroyObject(*existing);
    return;
  }
  if (existing) return;
  AttachContext ctx;
  ctx.parent = &view_;
  attachPseudo(root, key, s, ctx);
}

}  // namespace web::layout

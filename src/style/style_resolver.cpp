// StyleResolver, StyleResolverState, ElementRuleCollector (CSS Cascade 5 §6, Cascade 6 §2 @scope, CSS Scoping 1 §3.3
// cascade contexts, CSS Conditional 5 §6 @container, docs/design/style.md §4). Created by w0-style; owned by
// style-cascade.
#include "style/style_resolver.h"

#include <algorithm>
#include <cstring>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/animation/animation_engine.h"
#include "style/computed/computed_value.h"
#include "style/fonts/font_face_set.h"
#include "style/matched_properties_cache.h"
#include "style/perf_stats.h"
#include "style/rule_set.h"
#include "style/selector/selector_filter.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

ComputedStyleBuilder startingBuilder(StyleEngine& engine, const ComputedStyle* parent) {
  // CSS Cascade 5 §7.2: inherited properties start from the parent, the others from their initial values.
  return parent ? ComputedStyleBuilder::inheriting(*parent) : ComputedStyleBuilder(engine.initialStyle());
}

// The css pseudo-element a dom::PseudoId styles.
css::PseudoElement cssPseudoElementFor(dom::PseudoId id) {
  using P = css::PseudoElement;
  using D = dom::PseudoId;
  switch (id) {
    case D::Before: return P::Before;
    case D::After: return P::After;
    case D::Marker: return P::Marker;
    case D::FirstLine: return P::FirstLine;
    case D::FirstLetter: return P::FirstLetter;
    case D::Backdrop: return P::Backdrop;
    case D::Placeholder: return P::Placeholder;
    case D::Selection: return P::Selection;
    case D::FileSelectorButton: return P::FileSelectorButton;
    case D::Highlight: return P::Highlight;
    case D::TargetText: return P::TargetText;
    case D::SpellingError: return P::SpellingError;
    case D::GrammarError: return P::GrammarError;
    case D::ViewTransition: return P::ViewTransition;
    case D::ScrollMarker: return P::ScrollMarker;
    case D::DetailsContent: return P::DetailsContent;
    case D::Picker: return P::Picker;
    case D::PickerIcon: return P::PickerIcon;
    case D::Checkmark: return P::Checkmark;
    case D::Column: return P::Column;
    case D::ScrollMarkerGroup: return P::ScrollMarkerGroup;
    case D::ScrollButton: return P::ScrollButton;
    case D::Cue: return P::Cue;
    case D::Part: return P::Part;
    case D::ViewTransitionGroup: return P::ViewTransitionGroup;
    case D::ViewTransitionImagePair: return P::ViewTransitionImagePair;
    case D::ViewTransitionOld: return P::ViewTransitionOld;
    case D::ViewTransitionNew: return P::ViewTransitionNew;
    case D::WebkitScrollbar: return P::WebkitScrollbar;
    case D::WebkitScrollbarThumb: return P::WebkitScrollbarThumb;
    case D::WebkitScrollbarTrack: return P::WebkitScrollbarTrack;
    case D::WebkitScrollbarTrackPiece: return P::WebkitScrollbarTrackPiece;
    case D::WebkitScrollbarButton: return P::WebkitScrollbarButton;
    case D::WebkitScrollbarCorner: return P::WebkitScrollbarCorner;
    case D::WebkitResizer: return P::WebkitResizer;
    case D::SearchText: return P::SearchText;
    default: return P::Unknown;
  }
}

// CSS Inline 3 §4.3 / CSS Values 4 §6.1.1 lh: the used line height; `normal` uses the primary font's line spacing.
float resolvedLineHeight(const ComputedStyle& style) {
  const Length& l = style.lineHeight();
  const float em = style.fontDescription().computedSize;
  if (l.isPercent()) return em * l.value() / 100;
  if (l.isFixed()) return l.value();
  const fonts::ScaledMetrics& m = style.primaryFontMetrics();
  return m.lineSpacing > 0 ? m.lineSpacing : em * 1.2f;
}

const dom::Element* parentForScope(const dom::Element& e) {
  if (dom::Element* p = e.parentElement()) return p;
  if (dom::Node* p = e.parentNode(); p && p->isShadowRoot()) return &static_cast<dom::ShadowRoot*>(p)->host();
  return nullptr;
}

// CSS Cascade 6 §2.1.1: a prelude-less @scope's root is the parent element of the sheet's owner node (the shadow
// host when the owner sits directly in a shadow root), else the document element.
const dom::Element* implicitScopeRoot(const StyleScope& scope, const dom::Element& subject) {
  if (scope.ownerNode) {
    if (scope.ownerNode->isElementNode()) return parentForScope(static_cast<const dom::Element&>(*scope.ownerNode));
    if (scope.ownerNode->isShadowRoot()) return &static_cast<const dom::ShadowRoot*>(scope.ownerNode)->host();
  }
  return subject.document().documentElement();
}

void mergeFlags(ElementStyleFlags& to, const ElementStyleFlags& from) {
  to.affectedByHover |= from.affectedByHover;
  to.affectedByActive |= from.affectedByActive;
  to.affectedByFocus |= from.affectedByFocus;
  to.affectedByFocusWithin |= from.affectedByFocusWithin;
  to.affectedByFocusVisible |= from.affectedByFocusVisible;
  to.affectedByDrag |= from.affectedByDrag;
  to.affectedByHas |= from.affectedByHas;
  to.childrenAffectedByFirstChild |= from.childrenAffectedByFirstChild;
  to.childrenAffectedByLastChild |= from.childrenAffectedByLastChild;
  to.childrenAffectedByNth |= from.childrenAffectedByNth;
  to.affectedByEmpty |= from.affectedByEmpty;
  to.childrenAffectedByDirectAdjacent |= from.childrenAffectedByDirectAdjacent;
  to.childrenAffectedByIndirectAdjacent |= from.childrenAffectedByIndirectAdjacent;
}

// A pseudo-element with an argument (::highlight(x), ::view-transition-group(x), ::picker(select)) matches only
// selectors naming the same argument ("*" matches any view-transition name).
bool pseudoArgumentMatches(const css::ComplexSelectorView& v, const dom::PseudoKey& key) {
  if (key.argument.isNull()) return true;
  for (uint32_t k = 0; k < v.length; ++k) {
    const css::SimpleSelector& s = v.rightmost[k];
    if (s.match == css::SelectorMatch::PseudoElement) {
      if (s.value.isNull() || s.value == "*") return true;
      return s.value == key.argument;
    }
    if (s.relation != css::Combinator::SubSelector || s.isLastInComplex) break;
  }
  return true;
}

void applyFlags(ComputedStyleBuilder& b, const ElementStyleFlags& f) {
  b.setAffectedByHover(f.affectedByHover);
  b.setAffectedByActive(f.affectedByActive);
  b.setAffectedByFocus(f.affectedByFocus);
  b.setAffectedByFocusWithin(f.affectedByFocusWithin);
  b.setAffectedByFocusVisible(f.affectedByFocusVisible);
  b.setAffectedByDrag(f.affectedByDrag);
  b.setChildrenAffectedByFirstChild(f.childrenAffectedByFirstChild);
  b.setChildrenAffectedByLastChild(f.childrenAffectedByLastChild);
  b.setChildrenAffectedByNth(f.childrenAffectedByNth);
  b.setAffectedByEmpty(f.affectedByEmpty);
  b.setAffectedByHas(f.affectedByHas);
  b.setChildrenAffectedByDirectAdjacent(f.childrenAffectedByDirectAdjacent);
  b.setChildrenAffectedByIndirectAdjacent(f.childrenAffectedByIndirectAdjacent);
}

}  // namespace

// --- StyleImageLoader -------------------------------------------------------------------------------------------

namespace {
StyleImageFactory gStyleImageFactory = nullptr;
CorrespondingElementLookup gCorrespondingElement = nullptr;
}

void setStyleImageFactory(StyleImageFactory f) { gStyleImageFactory = f; }
void setCorrespondingElementLookup(CorrespondingElementLookup f) { gCorrespondingElement = f; }

// CSS Images 3 §2: images are created by the factory the image group installs (types/image.cpp); without one, no
// StyleImage exists (the value still computes and serializes through the generic path).
RefPtr<StyleImage> StyleImageLoader::load(const css::CSSValue& value, const ComputedStyle& forZoom) {
  return gStyleImageFactory ? gStyleImageFactory(document_, value, forZoom) : nullptr;
}

// --- StyleResolverState -----------------------------------------------------------------------------------------

StyleResolverState::StyleResolverState(StyleEngine& engine, dom::Element& element, const dom::PseudoKey& pseudo,
                                       const ComputedStyle* parent, const ComputedStyle* layoutParent,
                                       const StyleRecalcContext* recalcContext)
    : engine_(engine),
      element_(element),
      pseudo_(pseudo),
      parent_(parent),
      layoutParent_(layoutParent ? layoutParent : parent),
      recalcContext_(recalcContext),
      builder_(startingBuilder(engine, parent)),
      imageLoader_(element.document()) {
  const css::MediaEnvironment& env = engine.mediaEnvironment();
  const ComputedStyle& base = parent ? *parent : engine.initialStyle();
  conversion_ = CSSToLengthConversionData({}, {env.viewportWidth, env.viewportHeight}, nullptr, base.effectiveZoom());
  conversion_.setHorizontalRoot(rootStyle().isHorizontalWritingMode());
  setupFontSizes(base, false);
  // Values 5 sibling-index() / sibling-count(): the element's 1-based index among its element siblings.
  conversion_.setSiblingProvider([&element]() -> std::pair<double, double> {
    dom::ContainerNode* p = element.parentNode();
    if (!p) return {1, 1};
    double index = 1, count = 0;
    for (dom::Element* c = dom::ElementTraversal::firstChild(*p); c; c = dom::ElementTraversal::nextSibling(*c)) {
      ++count;
      if (c == &element) index = count;
    }
    return {index, count > 0 ? count : 1};
  });
  parserContext_.mode = element.document().inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
  parserContext_.baseURL = element.document().baseURL();
  // :link state for currentcolor-free link handling (internal flags; :visited never matches).
  insideLink_ = parent && (parent->isLink() || parent->insideLink());
  builder_.setIsLink(pseudo.isNone() && element.isLink());
  builder_.setInsideLink(insideLink_);
  builder_.setWebFontProvider(&engine.fontFaceSet());
  builder_.setFontGeneration(engine.fontFaceSet().generation());  // a web font load changes the style (diff: layout)
  builder_.setHasExplicitInheritance(false);
  builder_.setDependsOnAttributes(false);
}

StyleResolverState::~StyleResolverState() = default;

dom::Document& StyleResolverState::document() const { return element_.document(); }

bool StyleResolverState::isRootElement() const {
  return pseudo_.isNone() && element_.document().documentElement() == &element_;
}

const ComputedStyle& StyleResolverState::rootStyle() const {
  dom::Element* root = element_.document().documentElement();
  if (root && root != &element_ && root->computedStyle()) return *root->computedStyle();
  return engine_.initialStyle();
}

void StyleResolverState::markExplicitInheritance() { builder_.setHasExplicitInheritance(true); }

// CSS Values 4 §6.1.1: em/ex/ch/ic/cap/lh from `base` (the parent while font-size applies, then the element's own
// font); rem/rex/... from the root element (the element's own font on the root).
void StyleResolverState::setupFontSizes(const ComputedStyle& base, bool root) {
  CSSToLengthConversionData::FontSizes sizes = conversion_.fontSizes();
  const float em = base.fontDescription().computedSize;
  sizes.em = sizes.quirkyEm = em;
  sizes.ex = sizes.ch = em / 2;
  sizes.ic = em;
  sizes.cap = em * 0.7f;
  const ComputedStyle& rs = root ? base : rootStyle();
  const float rem = rs.fontDescription().computedSize;
  sizes.rem = rem;
  sizes.rex = sizes.rch = rem / 2;
  sizes.ric = rem;
  sizes.rcap = rem * 0.7f;
  const ComputedStyle* metricsBase = &base;
  const ComputedStyle* metricsRoot = &rs;
  sizes.lh = sizes.rlh = em * 1.2f;
  conversion_.setFontSizes(sizes);
  conversion_.setMetricsProvider([metricsBase, metricsRoot](CSSToLengthConversionData::FontSizes& f, bool r) {
    if (r) {
      fontUnitsFromMetrics(metricsRoot->primaryFontMetrics(), f.rem, f.rex, f.rch, f.ric, f.rcap);
      f.rlh = resolvedLineHeight(*metricsRoot);
    } else {
      fontUnitsFromMetrics(metricsBase->primaryFontMetrics(), f.em, f.ex, f.ch, f.ic, f.cap);
      f.lh = resolvedLineHeight(*metricsBase);
    }
  });
}

void StyleResolverState::applyFont() {
  if (fontBuilder_.hasChanges()) builder_.setFontDescription(fontBuilder_.build(parent_, document()));
  fontBuilder_.reset();
  setupFontSizes(builder_.style(), isRootElement());
}

void StyleResolverState::updateLineHeightUnits() {
  // The lh unit reads the element's computed line-height through the metrics provider set by applyFont(), which
  // now sees the applied line-height.
  setupFontSizes(builder_.style(), isRootElement());
}

// CSS Viewport 1 §3: the effective zoom is the parent's times the element's zoom (`normal` = 1, `reset` = 1 from
// the root, Chrome); every absolute length after this point is multiplied by it.
void StyleResolverState::applyZoom() {
  RefPtr<const css::CSSValue> zoom = computedValueForProperty(css::PropertyId::Zoom, builder_.style(), {});
  double factor = 1;
  bool reset = false;
  if (zoom && zoom->kind() == css::CSSValue::Kind::Numeric) {
    const auto& n = zoom->to<css::CSSNumericValue>();
    factor = n.unit() == css::Unit::Percentage ? n.value() / 100 : n.value();
    if (!(factor > 0)) factor = 1;  // zoom: 0 is treated as 1 (Chrome)
  } else if (zoom && zoom->isKeyword(css::Keyword::Reset)) {
    reset = true;
  }
  const float parentZoom = parent_ ? parent_->effectiveZoom() : 1;
  const float effective = reset ? 1 : static_cast<float>(std::clamp(parentZoom * factor, 1e-6, 1e6));
  builder_.setEffectiveZoom(effective);
  conversion_.setZoom(effective);
}

void StyleResolverState::recordUnitFlags() {
  builder_.setHasViewportUnits(builder_.hasViewportUnits() || conversion_.usedViewportUnits());
  builder_.setHasRemUnits(builder_.hasRemUnits() || conversion_.usedRemUnits());
  builder_.setHasContainerUnits(builder_.hasContainerUnits() || conversion_.usedContainerUnits());
  builder_.setUsesFontMetrics(builder_.usesFontMetrics() || conversion_.usedFontMetrics());
}

// --- ScopeActivationCache (CSS Cascade 6 §2.1, Blink's StyleScopeFrame) -----------------------------------------

size_t ScopeActivationCache::KeyHash::operator()(const Key& k) const {
  const std::hash<const void*> h;
  return (h(k.scope) * 31 + h(k.sheetScope)) * 31 + h(k.element);
}

void ScopeActivationCache::endSession() {
  if (sessions_ > 0 && --sessions_ == 0) clear();
}

void ScopeActivationCache::clear() {
  path_.clear();
  levels_.clear();
  entries_.clear();
  progress_.clear();
  caches_.clear();
}

// Makes the path the ancestor chain of `e`, keeping the levels it shares with the current one (in recalc order the
// parent is usually the last level, so this is O(1)); the entries of the levels that leave the path are dropped.
uint32_t ScopeActivationCache::align(const dom::Element& e) {
  if (!path_.empty() && path_.back().element == &e) return static_cast<uint32_t>(path_.size() - 1);
  std::vector<const dom::Element*> chain;
  size_t keep = 0;
  for (const dom::Element* a = &e; a; a = parentForScope(*a)) {
    if (auto it = levels_.find(a); it != levels_.end()) {
      keep = it->second + 1;
      break;
    }
    chain.push_back(a);
  }
  while (path_.size() > keep) {
    for (const Key& k : path_.back().keys) entries_.erase(k);
    levels_.erase(path_.back().element);
    path_.pop_back();
  }
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    levels_.emplace(*it, static_cast<uint32_t>(path_.size()));
    path_.push_back({*it, nextId_++, {}});
  }
  return static_cast<uint32_t>(path_.size() - 1);
}

// The levels of a scope's computed prefix still on the path: a level that was replaced has a newer id than the
// deepest computed one had, and ids increase along the path.
uint32_t ScopeActivationCache::computedLevels(const Progress& p) const {
  const uint32_t n = std::min<uint32_t>(p.levels, static_cast<uint32_t>(path_.size()));
  if (n && n == p.levels && path_[n - 1].id == p.id) return n;
  return static_cast<uint32_t>(std::upper_bound(path_.begin(), path_.begin() + n, p.id,
                                                [](uint64_t id, const Level& l) { return id < l.id; }) -
                               path_.begin());
}

const ScopeActivationCache::Entry& ScopeActivationCache::stored(const StyleScope& scope, uint32_t level,
                                                                  const dom::TreeScope* sheetScope) const {
  static const Entry kEmpty;
  auto it = entries_.find({&scope, sheetScope, path_[level].element});
  return it == entries_.end() ? kEmpty : it->second;
}

const ScopeActivationCache::Entry& ScopeActivationCache::activations(const StyleScope& scope, const dom::Element& e,
                                                                       const dom::TreeScope* sheetScope) {
  return at(scope, align(e), sheetScope);
}

// A scope's results are known for a prefix of the path; the missing levels down to `level` are computed top-down.
const ScopeActivationCache::Entry& ScopeActivationCache::at(const StyleScope& scope, uint32_t level,
                                                              const dom::TreeScope* sheetScope) {
  Progress& progress = progress_[{&scope, sheetScope, nullptr}];
  const uint32_t known = computedLevels(progress);
  for (uint32_t l = known; l <= level; ++l) compute(scope, l, sheetScope);
  if (known <= level) progress = {level + 1, path_[level].id};
  return stored(scope, level, sheetScope);
}

// Blink's SelectorChecker::CalculateActivations, which walks down from the farthest root of the enclosing scope (from
// the document for an outermost @scope) to `e` with e's roots of the enclosing scope: each element keeps the roots it
// is not a scoping limit of (:scope in <scope-end> is the root, which can limit itself) and becomes a root when it
// matches <scope-start> relative to one of those enclosing roots. The parent's result is that walk's prefix as long
// as the enclosing roots only grow, so it is extended (sharing its list); an enclosing root that left its scope at
// `e` takes away the roots found only relative to it (Chrome 156, tests/probes/style-cascade/scope.html), and only
// roots at or below it can depend on it.
void ScopeActivationCache::compute(const StyleScope& scope, uint32_t level, const dom::TreeScope* sheetScope) {
  const dom::Element& e = *path_[level].element;
  const Entry* parent = level ? &stored(scope, level - 1, sheetScope) : nullptr;
  const Entry* outer = scope.parent ? &at(*scope.parent, level, sheetScope) : nullptr;
  Entry entry;
  entry.depth = level;
  MatchContext ctx;
  ctx.sheetScope = sheetScope;
  ctx.caches = &caches_;
  ctx.flags = &entry.flags;
  auto limits = [&](const dom::Element& a, const dom::Element& root) {
    ctx.scope = &root;
    return scope.end && SelectorChecker::matchList(*scope.end, a, ctx);
  };
  // <scope-start> matches `a` (at depth `d`) relative to an enclosing root at or above it.
  auto starts = [&](const dom::Element& a, uint32_t d) {
    if (!scope.start) return &a == implicitScopeRoot(scope, a);
    if (!outer) {
      ctx.scope = nullptr;
      return SelectorChecker::matchList(*scope.start, a, ctx);
    }
    for (const Activation* o = outer->head; o && level - o->rootDepth <= kMaxDistance; o = o->next) {
      ctx.scope = o->root;
      if (o->rootDepth <= d && SelectorChecker::matchList(*scope.start, a, ctx)) return true;
    }
    return false;
  };
  if (outer) mergeFlags(entry.flags, outer->flags);
  if (!outer || outer->head) {
    // The depth of the farthest enclosing root of the parent that `e` is outside of.
    uint32_t lostFrom = UINT32_MAX;
    if (outer && level) {
      const Activation* o = outer->head;
      for (const Activation* p = stored(*scope.parent, level - 1, sheetScope).head;
           p && level - p->rootDepth <= kMaxDistance; p = p->next) {
        while (o && o->rootDepth > p->rootDepth) o = o->next;
        if (!o || o->rootDepth != p->rootDepth) lostFrom = p->rootDepth;
      }
    }
    // The parent's roots stay unless `e` limits them or they lost their enclosing root: the ones before the last
    // dropped root are copied, the list after it is shared.
    std::vector<const Activation*> kept, pending;
    const Activation* tail = nullptr;
    if (parent && (!outer || outer->farthest != &e)) {
      mergeFlags(entry.flags, parent->flags);
      tail = parent->head;
      entry.farthest = parent->farthest;
      for (const Activation* a = parent->head; a && level - a->rootDepth <= kMaxDistance; a = a->next) {
        if (!scope.end && a->rootDepth < lostFrom) break;
        if (limits(e, *a->root) || (a->rootDepth >= lostFrom && !starts(*a->root, a->rootDepth))) {
          kept.insert(kept.end(), pending.begin(), pending.end());
          pending.clear();
          tail = a->next;
        } else {
          pending.push_back(a);
        }
      }
      if (!tail) entry.farthest = kept.empty() ? nullptr : kept.back()->root;
    }
    const bool root = starts(e, level) && !limits(e, e);
    entry.own.reserve(kept.size() + (root ? 1 : 0));
    for (const Activation* a : kept) entry.own.push_back({a->root, a->rootDepth, nullptr});
    for (size_t i = 0; i < entry.own.size(); ++i) entry.own[i].next = i + 1 < entry.own.size() ? &entry.own[i + 1] : tail;
    entry.head = entry.own.empty() ? tail : &entry.own[0];
    if (root) {
      entry.own.push_back({&e, level, entry.head});
      entry.head = &entry.own.back();
      if (!entry.farthest) entry.farthest = &e;
    }
  }
  const ElementStyleFlags none;
  if (!entry.head && std::memcmp(&entry.flags, &none, sizeof none) == 0) return;  // empty results are implied
  const Key key{&scope, sheetScope, &e};
  entries_.emplace(key, std::move(entry));
  path_[level].keys.push_back(key);
}

// --- ElementRuleCollector ---------------------------------------------------------------------------------------

ElementRuleCollector::ElementRuleCollector(const dom::Element& element, const dom::PseudoKey& pseudo,
                                           StyleEngine* engine)
    : element_(element), pseudo_(pseudo), engine_(engine) {
  if (engine_) {
    scopeCache_ = &engine_->resolver().scopeActivations();
    scopeCache_->beginSession();
  }
}

ElementRuleCollector::~ElementRuleCollector() {
  if (scopeCache_) scopeCache_->endSession();
}

MatchContext ElementRuleCollector::baseContext(const dom::TreeScope* sheetScope) {
  MatchContext ctx;
  ctx.forPseudoElement = !pseudo_.isNone();
  ctx.pseudoElement = cssPseudoElementFor(pseudo_.id);
  ctx.sheetScope = sheetScope;
  ctx.caches = &caches_;
  ctx.flags = &flags_;
  return ctx;
}

// CSS Conditional 5 §6.1: every @container around the rule must hold for its own nearest eligible container (a
// flat-tree ancestor, or the originating element of a pseudo-element). Size and scroll-state features need the
// container's laid-out size (StyleRecalcContext::containerSize, set by layout's container recalc); style()
// features read the container's computed custom properties.
bool ElementRuleCollector::containerConditionsHold(const RuleData& r, const RuleSet& set) {
  const auto* chain = set.containerChain(r.containerIndex);
  if (!chain) return true;
  for (const css::ContainerQuery* q : *chain) {
    const uint32_t axes = q->requiredAxes();
    bool matched = false;
    const dom::Element* start = pseudo_.isNone() ? dom::FlatTreeTraversal::parentElement(element_) : &element_;
    for (const dom::Element* c = start; c; c = dom::FlatTreeTraversal::parentElement(*c)) {
      const ComputedStyle* style = c->computedStyle().get();
      if (!style) continue;
      // Eligibility: size queries need a size container of the right type, scroll-state a scroll-state container;
      // every element is a style container.
      RefPtr<const css::CSSValue> type = computedValueForProperty(css::PropertyId::ContainerType, *style, {});
      bool size = false, inlineSize = false, scrollState = false;
      auto visit = [&](const css::CSSValue& v) {
        if (v.isKeyword(css::Keyword::Size)) size = true;
        if (v.isKeyword(css::Keyword::InlineSize)) inlineSize = true;
        if (v.isKeyword(css::Keyword::ScrollState)) scrollState = true;
      };
      if (type && type->kind() == css::CSSValue::Kind::List) {
        for (const auto& i : type->to<css::CSSValueList>().items()) {
          if (i) visit(*i);
        }
      } else if (type) {
        visit(*type);
      }
      const bool needsBlock = axes & (css::ContainerQuery::kBlock | (style->isHorizontalWritingMode()
                                                                         ? css::ContainerQuery::kHeight
                                                                         : css::ContainerQuery::kWidth));
      if (axes && !(size || (inlineSize && !needsBlock))) continue;
      if (q->needsScrollState() && !scrollState) continue;
      if (!q->names().empty()) {
        RefPtr<const css::CSSValue> names = computedValueForProperty(css::PropertyId::ContainerName, *style, {});
        bool named = false;
        auto check = [&](const css::CSSValue& v) {
          if (v.kind() != css::CSSValue::Kind::CustomIdent) return;
          for (const AtomicString& n : q->names()) {
            if (v.to<css::CSSCustomIdentValue>().value() == n) named = true;
          }
        };
        if (names && names->kind() == css::CSSValue::Kind::List) {
          for (const auto& i : names->to<css::CSSValueList>().items()) {
            if (i) check(*i);
          }
        } else if (names) {
          check(*names);
        }
        if (!named) continue;
      }
      css::ContainerInfo info;
      info.horizontalWritingMode = style->isHorizontalWritingMode();
      info.writingMode = style->writingMode();
      info.direction = style->direction();
      info.fontSizePx = style->computedFontSize();
      if (engine_) {
        if (const ContainerSize* size = engine_->containerSize(*c)) {
          info.width = size->width;
          info.height = size->height;
          info.inlineSize = size->inlineSize;
          info.blockSize = size->blockSize;
        }
      }
      if (dom::Element* root = c->document().documentElement(); root && root->computedStyle()) {
        info.rootFontSizePx = root->computedStyle()->computedFontSize();
      }
      if (engine_) {
        info.viewportWidth = engine_->mediaEnvironment().viewportWidth;
        info.viewportHeight = engine_->mediaEnvironment().viewportHeight;
      }
      info.styleQuery = [style](const AtomicString& property, css::TokenRange value) {
        const css::CSSValue* actual = style->customProperties().get(property);
        String expected = value.trimmed().serialize();
        if (!actual) return expected.isEmpty();
        return actual->cssText().stripWhitespace() == expected.stripWhitespace();
      };
      matched = q->evaluate(info);
      break;
    }
    if (!matched) return false;
  }
  return true;
}

bool ElementRuleCollector::matchRule(const RuleData& r, const RuleSet& set, MatchContext& ctx, uint16_t& distance) {
  distance = CascadePriority::kUnscoped;
  if (r.containerIndex && !containerConditionsHold(r, set)) return false;
  const css::ComplexSelectorView view = r.selector();
  if (!pseudo_.isNone() && !pseudoArgumentMatches(view, pseudo_)) return false;
  if (const StyleScope* scope = set.scope(r.scopeIndex)) {
    // CSS Cascade 6 §2.4: the nearest root the selector matches from gives the proximity.
    if (!scopeCache_ && !ownScopeCache_) ownScopeCache_ = std::make_unique<ScopeActivationCache>();
    ScopeActivationCache& cache = scopeCache_ ? *scopeCache_ : *ownScopeCache_;
    const ScopeActivationCache::Entry& roots = cache.activations(*scope, element_, ctx.sheetScope);
    mergeFlags(flags_, roots.flags);
    for (const ScopeActivationCache::Activation* a = roots.head;
         a && roots.depth - a->rootDepth <= ScopeActivationCache::kMaxDistance; a = a->next) {
      MatchContext scoped = ctx;
      scoped.scope = a->root;
      if (SelectorChecker::match(view, element_, scoped)) {
        distance = static_cast<uint16_t>(roots.depth - a->rootDepth);
        return true;
      }
    }
    return false;
  }
  return SelectorChecker::match(view, element_, ctx);
}

void ElementRuleCollector::considerRule(const RuleData& r, const RuleSet& set, CascadeOrigin origin,
                                        uint16_t treeContextOrder, const dom::TreeScope* sheetScope) {
  if (r.startingStyle && !includeStartingStyle_) return;
  if (r.descendantHashes[0]) {
    // The ancestor filter rejects most rules with descendant combinators without matching anything (the checker
    // asks the same filter after the subject compound; matching may move it, so it is aligned for each rule).
    SelectorFilter& filter = selectorFilterForPass(element_.document());
    filter.alignToParent(element_.parentElement());
    if (filter.fastReject(r)) return;
  }
  MatchContext ctx = baseContext(sheetScope);
  uint16_t distance = CascadePriority::kUnscoped;
  PerfStats& stats = perfStats();
  ++stats.rulesConsidered;
  if (matchRule(r, set, ctx, distance)) {
    ++stats.rulesMatched;
    matched_.push_back({&r, origin, treeContextOrder, distance, sheetScope});
  }
}

void ElementRuleCollector::considerList(const std::vector<RuleData>* list, const RuleSet& set, CascadeOrigin origin,
                                        uint16_t treeContextOrder, const dom::TreeScope* sheetScope) {
  if (!list) return;
  for (const RuleData& r : *list) considerRule(r, set, origin, treeContextOrder, sheetScope);
}

void ElementRuleCollector::considerIndices(const std::vector<uint32_t>* indices, const std::vector<RuleData>& rules,
                                           const RuleSet& set, CascadeOrigin origin, uint16_t treeContextOrder,
                                           const dom::TreeScope* sheetScope) {
  if (!indices) return;
  for (uint32_t i : *indices) considerRule(rules[i], set, origin, treeContextOrder, sheetScope);
}

void ElementRuleCollector::collectMatchingRules(const RuleSet& rules, CascadeOrigin origin, uint16_t treeContextOrder,
                                                const dom::TreeScope* sheetScope) {
  if (!pseudo_.isNone()) {
    // The pseudo-element's rules under the originating element's id, classes, attribute names and tag (the order
    // rules are considered in does not matter: sortAndTransferMatchedRules orders them).
    css::PseudoElement p = cssPseudoElementFor(pseudo_.id);
    if (p == css::PseudoElement::Unknown) return;
    const std::vector<RuleData>* all = rules.pseudoElementRules(p);
    const RuleSet::PseudoIndex* index = rules.pseudoElementIndex(p);
    if (!all || !index) return;
    auto find = [](const std::unordered_map<AtomicString, std::vector<uint32_t>>& map, const AtomicString& key) {
      auto it = map.find(key);
      return it == map.end() ? nullptr : &it->second;
    };
    if (!index->id.empty() && element_.hasID()) {
      considerIndices(find(index->id, element_.idAttribute()), *all, rules, origin, treeContextOrder, sheetScope);
    }
    if (!index->cls.empty() && element_.hasClass()) {
      const auto& classes = element_.classNames();
      for (size_t i = 0; i < classes.size(); ++i) {
        if (std::find(classes.begin(), classes.begin() + i, classes[i]) == classes.begin() + i) {
          considerIndices(find(index->cls, classes[i]), *all, rules, origin, treeContextOrder, sheetScope);
        }
      }
    }
    if (!index->attr.empty() && element_.hasAttributes()) {
      std::vector<AtomicString> seen;
      for (const dom::Attribute& a : element_.attributes()) {
        AtomicString name = a.name.localName().toLowerASCII();
        if (std::find(seen.begin(), seen.end(), name) != seen.end()) continue;
        seen.push_back(name);
        considerIndices(find(index->attr, name), *all, rules, origin, treeContextOrder, sheetScope);
      }
    }
    if (!index->tag.empty()) {
      considerIndices(find(index->tag, element_.localName().toLowerASCII()), *all, rules, origin, treeContextOrder,
                      sheetScope);
    }
    if (!index->root.empty() && element_.document().documentElement() == &element_)
      considerIndices(&index->root, *all, rules, origin, treeContextOrder, sheetScope);
    considerIndices(&index->universal, *all, rules, origin, treeContextOrder, sheetScope);
    return;
  }
  if (element_.hasID()) considerList(rules.idRules(element_.idAttribute()), rules, origin, treeContextOrder, sheetScope);
  if (element_.hasClass()) {
    const auto& classes = element_.classNames();
    for (size_t i = 0; i < classes.size(); ++i) {
      if (std::find(classes.begin(), classes.begin() + i, classes[i]) == classes.begin() + i) {
        considerList(rules.classRules(classes[i]), rules, origin, treeContextOrder, sheetScope);
      }
    }
  }
  if (element_.hasAttributes()) {
    std::vector<AtomicString> seen;
    for (const dom::Attribute& a : element_.attributes()) {
      AtomicString name = a.name.localName().toLowerASCII();
      if (std::find(seen.begin(), seen.end(), name) != seen.end()) continue;
      seen.push_back(name);
      considerList(rules.attributeRules(name), rules, origin, treeContextOrder, sheetScope);
    }
  }
  considerList(rules.tagRules(element_.localName().toLowerASCII()), rules, origin, treeContextOrder, sheetScope);
  if (!rules.rootRules().empty() && element_.document().documentElement() == &element_)
    considerList(&rules.rootRules(), rules, origin, treeContextOrder, sheetScope);
  considerList(&rules.universalRules(), rules, origin, treeContextOrder, sheetScope);
}

void ElementRuleCollector::collectHostRules(const RuleSet& rules, const dom::ShadowRoot& root,
                                            uint16_t treeContextOrder) {
  considerList(&rules.hostRules(), rules, CascadeOrigin::Author, treeContextOrder, &root);
}

void ElementRuleCollector::collectSlottedRules(const RuleSet& rules, const dom::TreeScope& slotScope,
                                               uint16_t treeContextOrder) {
  considerList(&rules.slottedRules(), rules, CascadeOrigin::Author, treeContextOrder, &slotScope);
}

void ElementRuleCollector::collectPartRules(const RuleSet& rules, const dom::TreeScope& outerScope,
                                            uint16_t treeContextOrder) {
  considerList(&rules.partRules(), rules, CascadeOrigin::Author, treeContextOrder, &outerScope);
}

void ElementRuleCollector::collectShadowPseudoRules(const RuleSet& rules, const dom::TreeScope& hostScope,
                                                    uint16_t treeContextOrder, CascadeOrigin origin) {
  if (!pseudo_.isNone()) {
    // A pseudo-element style request for p matches only rules whose subject compound names ::p.
    css::PseudoElement p = cssPseudoElementFor(pseudo_.id);
    if (p != css::PseudoElement::Unknown) {
      considerIndices(rules.shadowPseudoRulesFor(p), rules.shadowPseudoRules(), rules, origin, treeContextOrder,
                      &hostScope);
      return;
    }
  }
  considerList(&rules.shadowPseudoRules(), rules, origin, treeContextOrder, &hostScope);
}

// Cascade 5 §6.1 / Cascade 6 §2.4 as Chrome 156 orders them: specificity, then scope proximity (nearer wins), then
// order of appearance (tests/probes/style-cascade: an unscoped rule of higher specificity beats a scoped one). A rule
// matched through several selectors of its list counts once, with the most specific one (Selectors 4 §16).
// Deliberate deviation from the style.md §4 table, which puts proximity in CascadePriority::high above specificity:
// the proximity is folded into `position` instead and every rule is passed as kUnscoped.
void ElementRuleCollector::sortAndTransferMatchedRules(MatchResult& result) {
  std::sort(matched_.begin(), matched_.end(), [](const Matched& a, const Matched& b) {
    if (a.rule->properties != b.rule->properties) return a.rule->properties < b.rule->properties;
    if (a.treeContextOrder != b.treeContextOrder) return a.treeContextOrder < b.treeContextOrder;
    if (a.rule->specificity != b.rule->specificity) return a.rule->specificity > b.rule->specificity;
    return a.scopeDistance < b.scopeDistance;
  });
  matched_.erase(std::unique(matched_.begin(), matched_.end(),
                             [](const Matched& a, const Matched& b) {
                               return a.rule->properties == b.rule->properties &&
                                      a.treeContextOrder == b.treeContextOrder;
                             }),
                 matched_.end());
  std::stable_sort(matched_.begin(), matched_.end(), [](const Matched& a, const Matched& b) {
    if (a.rule->specificity != b.rule->specificity) return a.rule->specificity < b.rule->specificity;
    if (a.scopeDistance != b.scopeDistance) return a.scopeDistance > b.scopeDistance;  // nearer later
    return a.rule->position < b.rule->position;
  });
  for (const Matched& m : matched_) {
    if (!m.rule->properties) continue;
    result.addMatched(*m.rule->properties, m.origin, m.treeContextOrder, false, m.rule->layerOrder,
                      CascadePriority::kUnscoped, m.rule->linkMatchType, false, false, m.scope);
  }
  matched_.clear();
}

// --- StyleResolver ----------------------------------------------------------------------------------------------

StyleResolver::StyleResolver(StyleEngine& engine) : engine_(engine), cache_(std::make_unique<MatchedPropertiesCache>()) {}
StyleResolver::~StyleResolver() = default;

// CSS Cascade 5 §6.2 origins in increasing priority: UA, user, presentational hints, author
// rules from the CSS Scoping 1 §3.3 contexts (:host rules of the element's shadow root, ::slotted() rules of the
// slots it is assigned to, its own tree's rules, ::part() rules of outer trees), the style attribute.
void StyleResolver::matchAllRules(dom::Element& element, const dom::PseudoKey& pseudo, MatchResult& result,
                                  bool& anyRuleMatched, ElementStyleFlags* flags, bool includeStartingStyle) {
  dom::TreeScope& scope = element.treeScope();
  const uint16_t depth = StyleEngine::shadowDepth(scope);
  const uint16_t ownContext = CascadePriority::treeContextOrderForDepth(depth);

  ElementRuleCollector ua(element, pseudo, &engine_);
  ua.setIncludeStartingStyle(includeStartingStyle);
  ua.collectMatchingRules(engine_.userAgentRules(), CascadeOrigin::UserAgent, ownContext, &scope);
  if (scope.rootNode().isShadowRoot() && static_cast<dom::ShadowRoot&>(scope.rootNode()).isUserAgent()) {
    // Elements of UA shadow trees are styled by the UA sheets' shadow pseudo-element rules.
    ua.collectShadowPseudoRules(engine_.userAgentRules(), scope, ownContext, CascadeOrigin::UserAgent);
  } else if (!pseudo.isNone()) {
    ua.collectShadowPseudoRules(engine_.userAgentRules(), scope, ownContext, CascadeOrigin::UserAgent);
  }
  anyRuleMatched |= ua.hasMatches();
  ua.sortAndTransferMatchedRules(result);

  if (const RuleSet* userRules = engine_.userRules()) {
    ElementRuleCollector user(element, pseudo, &engine_);
    user.setIncludeStartingStyle(includeStartingStyle);
    user.collectMatchingRules(*userRules, CascadeOrigin::User, ownContext, &scope);
    anyRuleMatched |= user.hasMatches();
    user.sortAndTransferMatchedRules(result);
  }

  if (pseudo.isNone()) {
    if (RefPtr<css::CSSPropertyValueSet> hints = engine_.presentationalHints(element)) {
      result.addMatched(*hints, CascadeOrigin::PresentationalHint, ownContext, false, 0, CascadePriority::kUnscoped,
                        0, false, false, &scope);
      result.keepAlive.push_back(std::move(hints));  // the same block while the element's hints stay the same
    }
  }

  ElementRuleCollector author(element, pseudo, &engine_);
  author.setIncludeStartingStyle(includeStartingStyle);
  if (dom::ShadowRoot* root = element.authorShadowRoot()) {
    if (const RuleSet* rules = engine_.authorRules(*root)) {
      author.collectHostRules(*rules, *root, CascadePriority::treeContextOrderForDepth(StyleEngine::shadowDepth(*root)));
    }
  }
  {
    // CSS Scoping 1 section 3.3 ::slotted(): the slots the element is assigned to, also for its pseudo-element styles
    // (`::slotted(x)::before`).
    int guard = 0;
    for (dom::Element* slot = element.assignedSlotInternal(); slot && guard < 64; slot = slot->assignedSlotInternal(), ++guard) {
      dom::TreeScope& slotScope = slot->treeScope();
      if (const RuleSet* rules = engine_.authorRules(slotScope)) {
        author.collectSlottedRules(*rules, slotScope,
                                   CascadePriority::treeContextOrderForDepth(StyleEngine::shadowDepth(slotScope)));
      }
    }
  }
  if (const RuleSet* rules = engine_.authorRules(scope)) {
    author.collectMatchingRules(*rules, CascadeOrigin::Author, ownContext, &scope);
    if (!pseudo.isNone()) author.collectShadowPseudoRules(*rules, scope, ownContext, CascadeOrigin::Author);
  }
  if (gCorrespondingElement && scope.rootNode().isShadowRoot() && static_cast<dom::ShadowRoot&>(scope.rootNode()).isUserAgent()) {
    // SVG use instances (see setCorrespondingElementLookup): the original's tree's author rules, on the instance.
    if (const dom::Element* original = gCorrespondingElement(element)) {
      dom::TreeScope& originalScope = original->treeScope();
      if (const RuleSet* rules = engine_.authorRules(originalScope)) {
        const uint16_t context = CascadePriority::treeContextOrderForDepth(StyleEngine::shadowDepth(originalScope));
        author.collectMatchingRules(*rules, CascadeOrigin::Author, context, &originalScope);
      }
    }
  }
  {
    // CSS Scoping 1 section 3 / CSS Shadow Parts 1 section 4: UA shadow pseudo-elements (::placeholder, ::-webkit-*) are
    // styled from the host's tree, and ::part() rules of every enclosing tree reach a part element (the selector
    // checker follows the `exportparts` chain from the element up to the sheet's tree, so a rule from a tree the part
    // was not exported to simply does not match).
    const bool hasPartAttribute = element.hasAttribute(dom::QualifiedName::attribute("part"));
    dom::TreeScope* inner = &scope;
    for (int guard = 0; inner->rootNode().isShadowRoot() && guard < 64; ++guard) {
      dom::ShadowRoot& shadow = static_cast<dom::ShadowRoot&>(inner->rootNode());
      dom::TreeScope& hostScope = shadow.host().treeScope();
      const uint16_t hostContext = CascadePriority::treeContextOrderForDepth(StyleEngine::shadowDepth(hostScope));
      if (const RuleSet* rules = engine_.authorRules(hostScope)) {
        if (inner == &scope && shadow.isUserAgent()) author.collectShadowPseudoRules(*rules, hostScope, hostContext, CascadeOrigin::Author);
        else if (hasPartAttribute && !shadow.isUserAgent()) author.collectPartRules(*rules, hostScope, hostContext);
      }
      inner = &hostScope;
    }
  }
  anyRuleMatched |= author.hasMatches();
  author.sortAndTransferMatchedRules(result);

  if (pseudo.isNone()) {
    if (const css::CSSPropertyValueSet* inlineStyle = engine_.inlineStyle(element)) {
      result.addMatched(*inlineStyle, CascadeOrigin::Author, ownContext, true, CascadePriority::kUnlayered,
                        CascadePriority::kUnscoped, 0, false, false, &scope);
    }
  }
  if (flags) {
    *flags = ua.flags();
    mergeFlags(*flags, author.flags());
  }
}

std::shared_ptr<const ComputedStyle> StyleResolver::cascadeAndBuild(StyleResolverState& state, const MatchResult& r,
                                                                    const ElementStyleFlags* flags, bool cacheable) {
  // The Animation and Transition origins (CSS Cascade 5 §6.1; Web Animations 1 §5.4, CSS Transitions 1 §3) of the
  // element or of its pseudo-element (not nested ones): an element they animate neither reads nor fills the cache,
  // whose entries hold only the matched declarations' result.
  const ActiveInterpolations* interpolations[2] = {nullptr, nullptr};
  if (AnimationEngine* animations = state.engine().animationsIfCreated(); animations && !state.pseudoKey().parent) {
    interpolations[0] = animations->interpolationsFor(state.element(), state.pseudoId(), CascadeOrigin::Animation);
    interpolations[1] = animations->interpolationsFor(state.element(), state.pseudoId(), CascadeOrigin::Transition);
  }
  std::optional<MatchedPropertiesCache::Key> key;
  // The root element inherits from the initial style (StyleResolverState), its parent for the cache.
  const ComputedStyle* cacheParent =
      state.parentStyle() ? state.parentStyle() : state.isRootElement() ? &engine_.initialStyle() : nullptr;
  if (cacheable && cacheParent && !interpolations[0] && !interpolations[1])
    key = MatchedPropertiesCache::keyFor(r);
  if (key) {
    if (std::shared_ptr<const ComputedStyle> cached = cache_->find(*key, *cacheParent)) {
      ComputedStyleBuilder copy(*cached);
      copy.setIsLink(state.pseudoKey().isNone() && state.element().isLink());
      copy.setInsideLink(state.isInsideLink());
      state.style() = std::move(copy);
      if (flags) applyFlags(state.style(), *flags);
      adjustComputedStyle(state);
      return state.style().build();
    }
  }
  StyleCascade cascade(state);
  cascade.addMatchResult(r);
  if (interpolations[0]) cascade.addInterpolations(*interpolations[0], CascadeOrigin::Animation);
  if (interpolations[1]) cascade.addInterpolations(*interpolations[1], CascadeOrigin::Transition);
  cascade.apply();
  state.recordUnitFlags();
  // sibling-index() / sibling-count() make the style depend on the element's position among its siblings.
  if (key && MatchedPropertiesCache::isCacheable(state.style().style()) &&
      !state.lengthConversion().usedSiblingFunctions()) {
    cache_->add(*key, *cacheParent, std::make_shared<const ComputedStyle>(state.style().style()), r);
  }
  if (flags) applyFlags(state.style(), *flags);
  adjustComputedStyle(state);
  return state.style().build();
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolveStyle(dom::Element& element, const StyleRecalcContext& rc,
                                                                 const ComputedStyle* parent,
                                                                 const ComputedStyle* layoutParent) {
  StyleResolverState state(engine_, element, dom::PseudoKey(), parent, layoutParent, &rc);
  MatchResult result;
  ElementStyleFlags flags;
  bool any = false;
  matchAllRules(element, dom::PseudoKey(), result, any, &flags);
  const bool cacheable = !rc.tryRule && !rc.containerSize;
  return cascadeAndBuild(state, result, &flags, cacheable);
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolvePseudoStyle(dom::Element& element,
                                                                       dom::Element::PseudoId pseudo,
                                                                       const AtomicString& argument,
                                                                       const ComputedStyle& elementStyle,
                                                                       const StyleRecalcContext& rc) {
  return resolvePseudoStyle(element, dom::PseudoKey(pseudo, argument), elementStyle, elementStyle, rc, true);
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolvePseudoStyle(dom::Element& element,
                                                                       const dom::PseudoKey& key,
                                                                       const ComputedStyle& parentStyle,
                                                                       const ComputedStyle& originatingStyle,
                                                                       const StyleRecalcContext& rc,
                                                                       bool requireRules,
                                                                       bool ignoreUserAgentRules) {
  ++perfStats().pseudoResolves;
  MatchResult result;
  bool any = false;
  matchAllRules(element, key, result, any, nullptr);
  if (requireRules && any && ignoreUserAgentRules) {
    any = std::any_of(result.declarations.begin(), result.declarations.end(), [](const MatchedDeclarations& d) {
      return d.priority.origin() != CascadeOrigin::UserAgent;
    });
  }
  if (requireRules && !any) return nullptr;
  ++perfStats().pseudoStylesBuilt;
  StyleResolverState state(engine_, element, key, &parentStyle, &originatingStyle, &rc);
  return cascadeAndBuild(state, result, nullptr, false);
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolveGeneratedContentStyle(dom::Element& element,
                                                                                 const dom::PseudoKey& key,
                                                                                 const ComputedStyle& elementStyle,
                                                                                 const StyleRecalcContext& rc,
                                                                                 bool hadStyle) {
  ++perfStats().pseudoResolves;
  MatchResult result;
  bool any = false;
  matchAllRules(element, key, result, any, nullptr);
  if (!any) return nullptr;
  if (!hadStyle) {
    bool content = false;
    for (const MatchedDeclarations& d : result.declarations) {
      if (d.properties && (d.properties->find(css::PropertyId::Content) || d.properties->find(css::PropertyId::All))) {
        content = true;
        break;
      }
    }
    AnimationEngine* animations = engine_.animationsIfCreated();
    if (!content && animations && !key.parent &&
        (animations->interpolationsFor(element, key.id, CascadeOrigin::Animation) ||
         animations->interpolationsFor(element, key.id, CascadeOrigin::Transition))) {
      content = true;
    }
    if (!content) {
      ++perfStats().pseudoSkipped;
      return nullptr;
    }
  }
  ++perfStats().pseudoStylesBuilt;
  StyleResolverState state(engine_, element, key, &elementStyle, &elementStyle, &rc);
  return cascadeAndBuild(state, result, nullptr, false);
}

// CSS Paged Media 3 §4-§5: the page context cascades the matching @page rules (selector specificity per §4.2: name,
// then :first / :blank, then :left / :right) over a style inheriting from the root element.
std::shared_ptr<const ComputedStyle> StyleResolver::styleForPage(int pageIndex, const AtomicString& pageName) {
  dom::Document& doc = engine_.document();
  dom::Element* root = doc.documentElement();
  if (!root) return std::make_shared<const ComputedStyle>(engine_.initialStyle());
  std::shared_ptr<const ComputedStyle> rootStyle = root->computedStyle() ? root->computedStyle()
                                                                         : engine_.ensureComputedStyle(*root);
  StyleResolverState state(engine_, *root, dom::PseudoKey(), rootStyle.get(), rootStyle.get());
  struct PageMatch {
    const css::CSSPropertyValueSet* props;
    CascadeOrigin origin;
    uint32_t specificity;
    uint16_t layer;
    size_t order;
  };
  std::vector<PageMatch> matches;
  size_t order = 0;
  const bool right = (pageIndex % 2) == 0;  // the first page is a right page in a left-to-right document
  auto collect = [&](const RuleSet& set, CascadeOrigin origin) {
    const auto& rules = set.pageRules();
    for (size_t i = 0; i < rules.size(); ++i) {
      const css::CSSPageRule* rule = rules[i];
      uint32_t spec = 0;
      bool ok = true;
      if (const css::SelectorList* sel = rule->selectors(); sel && sel->size()) {
        css::ComplexSelectorView v = sel->at(0);
        spec = v.specificity;
        for (uint32_t k = 0; k < v.length && ok; ++k) {
          const css::SimpleSelector& s = v.rightmost[k];
          if (s.match == css::SelectorMatch::Tag) ok = s.name == pageName;
          else if (s.pseudoClass == css::PseudoClass::PageFirst) ok = pageIndex == 0;
          else if (s.pseudoClass == css::PseudoClass::PageLeft) ok = !right;
          else if (s.pseudoClass == css::PseudoClass::PageRight) ok = right;
          else if (s.pseudoClass == css::PseudoClass::PageBlank) ok = false;
        }
      }
      if (ok) matches.push_back({&rule->properties(), origin, spec, set.pageRuleLayerOrder(i), order++});
    }
  };
  collect(engine_.userAgentRules(), CascadeOrigin::UserAgent);
  collect(engine_.authorRules(), CascadeOrigin::Author);
  std::stable_sort(matches.begin(), matches.end(), [](const PageMatch& a, const PageMatch& b) {
    if (a.specificity != b.specificity) return a.specificity < b.specificity;
    return a.order < b.order;
  });
  MatchResult result;
  for (const PageMatch& m : matches) {
    result.addMatched(*m.props, m.origin, 0xFFFF, false, m.layer, CascadePriority::kUnscoped, 0, false, false,
                      &doc);
  }
  StyleCascade cascade(state);
  cascade.addMatchResult(result);
  cascade.apply();
  return state.style().build();
}

// CSS Animations 1 §3: a keyframe's declarations cascade over the element's base style (as the animation origin).
std::shared_ptr<const ComputedStyle> StyleResolver::styleForKeyframe(dom::Element& element, const ComputedStyle& base,
                                                                     const css::CSSPropertyValueSet& keyframe) {
  dom::Element* parent = dom::FlatTreeTraversal::parentElement(element);
  const ComputedStyle* parentStyle = parent ? parent->computedStyle().get() : nullptr;
  StyleResolverState state(engine_, element, dom::PseudoKey(), parentStyle, parentStyle);
  state.style() = ComputedStyleBuilder(base);
  MatchResult result;
  result.addMatched(keyframe, CascadeOrigin::Animation);
  StyleCascade cascade(state);
  cascade.addMatchResult(result);
  cascade.apply();
  state.recordUnitFlags();
  return state.style().build();
}

namespace {

// CSS Anchor Positioning 1 §5.1 try tactics: flip-block swaps the block-axis insets and margins, flip-inline the
// inline-axis ones, flip-start swaps the axes (insets, margins and sizes along the diagonal).
void applyTryTactics(ComputedStyleBuilder& b, TryTactics t) {
  const bool horizontal = b.style().isHorizontalWritingMode();
  auto swapInsets = [&](bool vertical) {
    if (vertical) {
      Length top = b.top(), bottom = b.bottom(), mt = b.marginTop(), mb = b.marginBottom();
      b.setTop(bottom);
      b.setBottom(top);
      b.setMarginTop(mb);
      b.setMarginBottom(mt);
    } else {
      Length left = b.left(), right = b.right(), ml = b.marginLeft(), mr = b.marginRight();
      b.setLeft(right);
      b.setRight(left);
      b.setMarginLeft(mr);
      b.setMarginRight(ml);
    }
  };
  if (t.flipBlock) swapInsets(horizontal);
  if (t.flipInline) swapInsets(!horizontal);
  if (t.flipStart) {
    Length top = b.top(), left = b.left(), bottom = b.bottom(), right = b.right();
    b.setTop(left);
    b.setLeft(top);
    b.setBottom(right);
    b.setRight(bottom);
    Length mt = b.marginTop(), ml = b.marginLeft(), mb = b.marginBottom(), mr = b.marginRight();
    b.setMarginTop(ml);
    b.setMarginLeft(mt);
    b.setMarginBottom(mr);
    b.setMarginRight(mb);
    Length w = b.width(), h = b.height(), minW = b.minWidth(), minH = b.minHeight(), maxW = b.maxWidth(),
           maxH = b.maxHeight();
    b.setWidth(h);
    b.setHeight(w);
    b.setMinWidth(minH);
    b.setMinHeight(minW);
    b.setMaxWidth(maxH);
    b.setMaxHeight(maxW);
  }
}

}  // namespace

std::shared_ptr<const ComputedStyle> StyleResolver::styleForPositionTry(dom::Element& element,
                                                                        const css::CSSPositionTryRule* tryRule,
                                                                        TryTactics tactics,
                                                                        const ComputedStyle* parent,
                                                                        const ComputedStyle* layoutParent) {
  StyleRecalcContext rc;
  rc.tryRule = tryRule;
  rc.tactics = tactics;
  StyleResolverState state(engine_, element, dom::PseudoKey(), parent, layoutParent, &rc);
  MatchResult result;
  ElementStyleFlags flags;
  bool any = false;
  matchAllRules(element, dom::PseudoKey(), result, any, &flags);
  if (tryRule) {
    // §5: the @position-try declarations sit above the author's normal declarations (isTryStyle).
    dom::TreeScope& scope = element.treeScope();
    result.addMatched(tryRule->properties(), CascadeOrigin::Author,
                      CascadePriority::treeContextOrderForDepth(StyleEngine::shadowDepth(scope)), false,
                      CascadePriority::kUnlayered, CascadePriority::kUnscoped, 0, true, false, &scope);
  }
  StyleCascade cascade(state);
  cascade.addMatchResult(result);
  cascade.apply();
  state.recordUnitFlags();
  applyTryTactics(state.style(), tactics);
  applyFlags(state.style(), flags);
  adjustComputedStyle(state);
  return state.style().build();
}

}  // namespace web::style

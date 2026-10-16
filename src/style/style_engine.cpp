// StyleEngine (docs/design/style.md §3, §11). Created by w0-style as the stub engine: document <style> sheets and
// the UA sheets, naive matching, whole-subtree invalidation. Later owned by style-cascade.
#include "style/style_engine.h"

#include "css/om/css_style_sheet.h"
#include "dom/character_data.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/animation/animation_engine.h"
#include "style/fonts/font_face_set.h"
#include "style/presentational_hints.h"
#include "style/rule_set.h"
#include "style/style_sheet_collection.h"
#include "style/ua_stylesheets.h"

namespace web::style {

namespace {

bool isStyleElement(const dom::Node& n) {
  return n.isElementNode() && static_cast<const dom::Element&>(n).isHTMLElement() &&
         static_cast<const dom::Element&>(n).localName() == "style";
}

bool hasGeneratedContent(const ComputedStyle& style) {
  const css::CSSValue* content = style.content().get();
  return content && !content->isKeyword(css::Keyword::None) && !content->isKeyword(css::Keyword::Normal);
}

}  // namespace

StyleEngine::StyleEngine(dom::Document& document)
    : document_(document), resolver_(std::make_unique<StyleResolver>(*this)),
      authorRules_(std::make_unique<RuleSet>()) {
  initialStyle_ = ComputedStyle::initialStyle();
}

StyleEngine::~StyleEngine() {
  if (document_.renderingHost() == this) document_.setRenderingHost(nullptr);
  if (document_.selectorEngine() == this) document_.setSelectorEngine(nullptr);
}

StyleEngine& StyleEngine::from(dom::Document& document) {
  return static_cast<StyleEngine&>(*document.renderingHost());
}

// Media Queries 5 §2: a changed environment re-evaluates @media (RuleSets are rebuilt) and restyles everything when
// any rule depended on it or a style used viewport units.
void StyleEngine::setMediaEnvironment(const css::MediaEnvironment& env) {
  media_ = env;
  sheetsDirty_ = true;
  if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void StyleEngine::updateActiveStyleSheets() {
  auto& collection = collections_[&document_];
  if (!collection) collection = std::make_unique<StyleSheetCollection>(document_);
  collection->update(media_);
  auto rules = std::make_unique<RuleSet>();
  CascadeLayerMap layers;
  uint16_t order = 0;
  for (const auto& sheet : collection->activeSheets()) rules->addSheet(*sheet, media_, layers, order++);
  authorRules_ = std::move(rules);
  hintCache_.clear();
  sheetsDirty_ = false;
  document_.setStyleSheetsDirty(false);
  // CSS Cascade 5: a changed sheet set restyles the whole scope (ARCHITECTURE.md §8.2 granularity).
  if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

bool StyleEngine::needsStyleRecalc() const { return sheetsDirty_ || document_.needsStyleRecalc(); }

const RuleSet& StyleEngine::userAgentRules() const { return uaRuleSet(document_.inQuirksMode()); }
const RuleSet& StyleEngine::authorRules() const { return *authorRules_; }

const ComputedStyle& StyleEngine::initialStyle() const { return *initialStyle_; }

// style.md §11: walk the flat tree from the document element, restyling dirty elements and descending where the
// change is subtree-wide, inherited data changed, or children are dirty.
void StyleEngine::recalcStyle() {
  if (sheetsDirty_ || document_.styleSheetsDirty()) updateActiveStyleSheets();
  if (dom::Element* root = document_.documentElement()) {
    recalcElement(*root, nullptr, nullptr, false);
  }
  document_.clearNeedsStyleRecalc();
  document_.setChildNeedsStyleRecalc(false);
}

void StyleEngine::recalcElement(dom::Element& element, const ComputedStyle* parent, const ComputedStyle* layoutParent,
                                bool force) {
  const bool dirty = force || element.needsStyleRecalc() || !element.computedStyle();
  if (!dirty && !element.childNeedsStyleRecalc()) return;
  bool forceChildren = force;
  if (dirty) {
    const bool subtree = element.styleChangeType() == dom::StyleChangeType::SubtreeChange ||
                         element.styleChangeType() == dom::StyleChangeType::Reattach;
    std::shared_ptr<const ComputedStyle> old = element.computedStyle();
    StyleRecalcContext ctx;
    ctx.oldStyle = old.get();
    std::shared_ptr<const ComputedStyle> style = resolver_->resolveStyle(element, ctx, parent, layoutParent);
    StyleRecalcChange change;
    change.element = &element;
    change.diff = old ? old->diff(*style) : StyleDifference{true};
    change.reattach = change.diff.reattach || element.needsReattachLayoutTree();
    if (animations_) animations_->updateCSSAnimations(element, dom::PseudoId::None, old.get(), *style);
    element.setComputedStyle(style);
    if (!style->isDisplayNone()) updatePseudoStyles(element, *style, change);
    if (!change.diff.isEmpty() || change.reattach) recalcChanges_.push_back(change);
    forceChildren = force || subtree || !old || !old->inheritedEqual(*style);
  }
  // Dirty bits of shadow trees and slotted light children climb to the host through the DOM tree, not the flat
  // tree; the stub restyles a dirty host's whole flat subtree (style-selectors-invalidation narrows this).
  for (dom::ShadowRoot* root : {element.authorShadowRoot(), element.userAgentShadowRoot()}) {
    if (!root) continue;
    if (element.childNeedsStyleRecalc()) forceChildren = true;
    root->clearNeedsStyleRecalc();
    root->setChildNeedsStyleRecalc(false);
  }
  element.clearNeedsStyleRecalc();
  element.setChildNeedsStyleRecalc(false);
  const ComputedStyle& style = *element.computedStyle();
  if (style.isDisplayNone()) {  // display:none subtrees are not styled (ensureComputedStyle computes on demand)
    clearSubtreeStyles(element);
    return;
  }
  // display: contents boxes are skipped by layout; their children's layout parent is the nearest box ancestor.
  const ComputedStyle* childLayoutParent = style.isDisplayContents() && layoutParent ? layoutParent : &style;
  for (dom::Node* child = dom::FlatTreeTraversal::firstChild(element); child;
       child = dom::FlatTreeTraversal::nextSibling(*child)) {
    if (child->isElementNode()) {
      recalcElement(static_cast<dom::Element&>(*child), &style, childLayoutParent, forceChildren);
    }
  }
}

// CSS Pseudo 4 §2-§3: ::before/::after exist when `content` computes to something other than none/normal;
// ::marker for list items (CSS Lists 3 §2).
void StyleEngine::updatePseudoStyles(dom::Element& element, const ComputedStyle& style, StyleRecalcChange& change) {
  StyleRecalcContext ctx;
  for (dom::PseudoId id : {dom::PseudoId::Before, dom::PseudoId::After, dom::PseudoId::Marker}) {
    std::shared_ptr<const ComputedStyle> pseudo;
    if (id != dom::PseudoId::Marker || style.display() == EDisplay::ListItem) {
      pseudo = resolver_->resolvePseudoStyle(element, id, AtomicString(), style, ctx);
      if (pseudo && id != dom::PseudoId::Marker && (!hasGeneratedContent(*pseudo) || pseudo->isDisplayNone())) {
        pseudo = nullptr;
      }
    }
    const auto& old = element.pseudoElementStyle(dom::PseudoKey(id));
    if (!old && !pseudo) continue;
    if (!old || !pseudo) change.reattach = true;
    else change.diff.merge(old->diff(*pseudo));
    element.setPseudoElementStyle(dom::PseudoKey(id), std::move(pseudo));
  }
}

void StyleEngine::clearSubtreeStyles(dom::Element& element) {
  for (dom::Element* e = dom::ElementTraversal::firstWithin(element); e; e = dom::ElementTraversal::next(*e, &element)) {
    if (!e->computedStyle()) continue;
    e->setComputedStyle(nullptr);
    e->clearPseudoElementData();
    e->clearNeedsStyleRecalc();
    e->setChildNeedsStyleRecalc(false);
  }
}

std::vector<StyleRecalcChange> StyleEngine::takeRecalcChanges() { return std::move(recalcChanges_); }

// CSSOM §9: styles of elements outside the rendered tree (display:none subtrees) are computed on demand from their
// ancestors' and not stored.
std::shared_ptr<const ComputedStyle> StyleEngine::ensureComputedStyle(dom::Element& element, const dom::PseudoKey& key) {
  if (needsStyleRecalc()) recalcStyle();
  std::shared_ptr<const ComputedStyle> style = element.computedStyle();
  if (!style) {
    dom::Element* parent = dom::FlatTreeTraversal::parentElement(element);
    std::shared_ptr<const ComputedStyle> parentStyle = parent ? ensureComputedStyle(*parent) : nullptr;
    style = resolver_->resolveStyle(element, {}, parentStyle.get(), parentStyle.get());
  }
  if (key.isNone()) return style;
  if (const auto& stored = element.pseudoElementStyle(key)) return stored;
  auto pseudo = resolvePseudoStyle(element, key, *style);
  // CSSOM §9: a pseudo-element without matching rules still has a style inheriting from its originating element.
  return pseudo ? pseudo : std::make_shared<const ComputedStyle>(ComputedStyleBuilder::inheriting(*style).style());
}

std::shared_ptr<const ComputedStyle> StyleEngine::resolvePseudoStyle(dom::Element& element, const dom::PseudoKey& key,
                                                                     const ComputedStyle& parentStyle) {
  return resolver_->resolvePseudoStyle(element, key.id, key.argument, parentStyle, {});
}

// CSS Anchor Positioning 1 §5: wave 0 has no @position-try rules, so every attempt keeps the element's style.
std::shared_ptr<const ComputedStyle> StyleEngine::styleForPositionTry(dom::Element& element,
                                                                      const css::CSSPositionTryRule*, TryTactics) {
  return element.computedStyle() ? element.computedStyle() : ensureComputedStyle(element);
}

// style.md §9: container-query interleaving belongs to style-layout-container-queries; without @container support
// a container's size never changes any style.
std::vector<StyleRecalcChange> StyleEngine::recalcStyleForContainer(dom::Element&, const ContainerSize&) { return {}; }

css::StyleSheetList& StyleEngine::styleSheetsFor(dom::TreeScope& scope) {
  auto& collection = collections_[&scope];
  if (!collection) {
    collection = std::make_unique<StyleSheetCollection>(scope);
    collection->update(media_);
  }
  return collection->styleSheetList();
}

FontFaceSet& StyleEngine::fontFaceSet() {
  if (!fontFaceSet_) fontFaceSet_ = makeRef<FontFaceSet>(document_);
  return *fontFaceSet_;
}

AnimationEngine& StyleEngine::animations() {
  if (!animations_) animations_ = std::make_unique<AnimationEngine>(*this);
  return *animations_;
}

// Rule lookups by name: the stub RuleSet does not index these at-rules yet (style-cascade, props-layout).
const css::CSSKeyframesRule* StyleEngine::keyframesRule(const AtomicString&, const dom::TreeScope&) const {
  return nullptr;
}
const css::CSSCounterStyleRule* StyleEngine::counterStyleRule(const AtomicString&) const { return nullptr; }
const css::CSSPositionTryRule* StyleEngine::positionTryRule(const AtomicString&, const dom::TreeScope&) const {
  return nullptr;
}
const css::CSSPropertyRule* StyleEngine::propertyRegistration(const AtomicString&) const { return nullptr; }

// CSS Properties and Values API 1 §4.1 registerProperty(): a name may be registered once.
void StyleEngine::registerProperty(const PropertyRegistration& registration, ExceptionState& es) {
  if (registrations_.count(registration.name)) {
    es.throwDOMException(DOMExceptionCode::InvalidModificationError, String("The name has already been registered."));
    return;
  }
  registrations_.emplace(registration.name, registration);
  if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

const PropertyRegistration* StyleEngine::registeredProperty(const AtomicString& name) const {
  auto it = registrations_.find(name);
  return it == registrations_.end() ? nullptr : &it->second;
}

// CSS Style Attributes §3: the style attribute's declarations, parsed in the document's mode.
const css::CSSPropertyValueSet* StyleEngine::inlineStyle(const dom::Element& element) {
  const AtomicString& text = element.getAttribute(dom::QualifiedName::attribute("style"));
  if (text.isNull()) {
    inlineStyles_.erase(&element);
    return nullptr;
  }
  CachedDeclarations& cached = inlineStyles_[&element];
  if (!cached.set || !(cached.source == text)) {
    css::ParserContext ctx;
    ctx.mode = document_.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
    ctx.baseURL = document_.baseURL();
    cached.source = text;
    cached.set = css::CSSPropertyValueSet::parseDeclarations(text.view(), ctx);
  }
  return cached.set.get();
}

const css::CSSPropertyValueSet* StyleEngine::presentationalHints(const dom::Element& element) {
  auto it = hintCache_.find(&element);
  if (it == hintCache_.end()) it = hintCache_.emplace(&element, collectPresentationalHints(element)).first;
  return it->second.get();
}

// --- dom::RenderingHost: wave-0 invalidation is whole-subtree (style-selectors-invalidation narrows it) ----------

void StyleEngine::markSheetsDirtyIfStyleElement(const dom::Node& node) {
  if (isStyleElement(node)) {
    sheetsDirty_ = true;
    return;
  }
  if (!node.isElementNode() && !node.isShadowRoot() && node.nodeType() != dom::NodeType::DocumentFragment) return;
  for (const dom::Element* e = dom::ElementTraversal::firstWithin(node); e; e = dom::ElementTraversal::next(*e, &node)) {
    if (isStyleElement(*e)) {
      sheetsDirty_ = true;
      return;
    }
  }
}

void StyleEngine::invalidateForSelectorChange(dom::Element& element) {
  // Sibling combinators and structural pseudo-classes can reach the parent's other children.
  dom::Element* parent = element.parentElement();
  (parent ? *parent : element).setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void StyleEngine::nodeWillBeDestroyed(dom::Node& node) {
  if (!node.isElementNode()) return;
  auto* element = static_cast<const dom::Element*>(&node);
  inlineStyles_.erase(element);
  hintCache_.erase(element);
}

void StyleEngine::nodeWillBeRemoved(dom::Node& child) {
  if (layoutDetachClient_) layoutDetachClient_->detachSubtree(child);
  markSheetsDirtyIfStyleElement(child);
}

void StyleEngine::subtreeRemoved(dom::Node& root) {
  if (root.isElementNode()) {
    auto& element = static_cast<dom::Element&>(root);
    element.setComputedStyle(nullptr);
    element.clearPseudoElementData();
    clearSubtreeStyles(element);
  }
}

void StyleEngine::childrenChanged(dom::ContainerNode& parent, const dom::ChildChange& change) {
  if (isStyleElement(parent)) sheetsDirty_ = true;
  if (change.changed) markSheetsDirtyIfStyleElement(*change.changed);
  if (change.type == dom::ChildChange::Type::TextChanged) return;
  if (change.changed && change.changed->isElementNode()) {
    static_cast<dom::Element*>(change.changed)->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  }
  // :empty, :first/last-child, :nth-*, + and ~ (Blink CheckForChildrenAdjacentRuleChanges): restyle the siblings.
  if (parent.isElementNode()) static_cast<dom::Element&>(parent).setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void StyleEngine::styleInvalidated(dom::Node&, dom::StyleChangeType) {}

void StyleEngine::attributeChanged(dom::Element& element, const dom::QualifiedName& name) {
  if (name.localName() == "style" && name.namespaceURI().isNull()) {
    inlineStyles_.erase(&element);
    element.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
    return;
  }
  hintCache_.erase(&element);
  if (isStyleElement(element) && name.localName() == "media") sheetsDirty_ = true;
  invalidateForSelectorChange(element);
}

void StyleEngine::classAttributeChanged(dom::Element& element, const std::vector<AtomicString>&,
                                        const std::vector<AtomicString>&) {
  invalidateForSelectorChange(element);
}

void StyleEngine::idChanged(dom::Element& element, const AtomicString&, const AtomicString&) {
  invalidateForSelectorChange(element);
}

void StyleEngine::pseudoStateChanged(dom::Element& element, dom::PseudoState) {
  invalidateForSelectorChange(element);
}

void StyleEngine::textChanged(dom::CharacterData& node) {
  if (dom::Node* parent = node.parentNode(); parent && isStyleElement(*parent)) sheetsDirty_ = true;
}

void StyleEngine::styleSheetsChanged(dom::Document&) { sheetsDirty_ = true; }

}  // namespace web::style

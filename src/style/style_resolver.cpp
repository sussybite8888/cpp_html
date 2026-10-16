// StyleResolver, StyleResolverState, ElementRuleCollector (CSS Cascade 5 §6, docs/design/style.md §4). Created by
// w0-style; later owned by style-cascade (shadow-tree contexts, @scope, layers, user origin, matched-properties
// cache).
#include "style/style_resolver.h"

#include <algorithm>

#include "dom/document.h"
#include "style/fonts/font_face_set.h"
#include "style/rule_set.h"
#include "style/selector/selector_checker.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

ComputedStyleBuilder startingBuilder(StyleEngine& engine, const ComputedStyle* parent) {
  // CSS Cascade 5 §7.2: inherited properties start from the parent, the others from their initial values.
  return parent ? ComputedStyleBuilder::inheriting(*parent) : ComputedStyleBuilder(engine.initialStyle());
}

// CSS Values 4 §6.1.1: font-relative units against a font size (ex, ch, cap and ic approximated from the em size
// until props-fonts-text reads the primary font's metrics).
void setFontUnits(CSSToLengthConversionData::FontSizes& f, float em) {
  f.em = f.quirkyEm = em;
  f.ex = f.ch = em / 2;
  f.ic = em;
  f.cap = em * 0.7f;
}

float resolvedLineHeight(const ComputedStyle& style) {
  const Length& l = style.lineHeight();
  const float em = style.fontDescription().computedSize;
  if (l.isPercent()) return em * l.value() / 100;
  if (l.isFixed()) return l.value();
  return em * 1.2f;  // normal: props-fonts-text uses the primary font's metrics (ARCHITECTURE.md §15)
}

// The css pseudo-element a dom::PseudoId styles (wave 0 resolves the tree-abiding and highlight pseudos).
css::PseudoElement cssPseudoElementFor(dom::PseudoId id) {
  using P = css::PseudoElement;
  static constexpr std::pair<dom::PseudoId, P> kMap[] = {
      {dom::PseudoId::Before, P::Before}, {dom::PseudoId::After, P::After}, {dom::PseudoId::Marker, P::Marker},
      {dom::PseudoId::FirstLine, P::FirstLine}, {dom::PseudoId::FirstLetter, P::FirstLetter},
      {dom::PseudoId::Backdrop, P::Backdrop}, {dom::PseudoId::Placeholder, P::Placeholder},
      {dom::PseudoId::Selection, P::Selection}, {dom::PseudoId::FileSelectorButton, P::FileSelectorButton},
      {dom::PseudoId::Highlight, P::Highlight}, {dom::PseudoId::TargetText, P::TargetText},
      {dom::PseudoId::DetailsContent, P::DetailsContent}};
  for (const auto& [d, c] : kMap) {
    if (d == id) return c;
  }
  return P::Unknown;
}

}  // namespace

// --- StyleImageLoader -------------------------------------------------------------------------------------------

RefPtr<StyleImage> StyleImageLoader::load(const css::CSSValue&, const ComputedStyle&) {
  (void)document_;
  return nullptr;  // wave 0: images are props-backgrounds-borders' (types/image.h)
}

// --- StyleResolverState -----------------------------------------------------------------------------------------

StyleResolverState::StyleResolverState(StyleEngine& engine, dom::Element& element, const dom::PseudoKey& pseudo,
                                       const ComputedStyle* parent, const ComputedStyle* layoutParent)
    : engine_(engine),
      element_(element),
      pseudo_(pseudo),
      parent_(parent),
      layoutParent_(layoutParent ? layoutParent : parent),
      builder_(startingBuilder(engine, parent)),
      imageLoader_(element.document()) {
  const css::MediaEnvironment& env = engine.mediaEnvironment();
  const ComputedStyle& base = parent ? *parent : engine.initialStyle();
  CSSToLengthConversionData::FontSizes sizes;
  setFontUnits(sizes, base.fontDescription().computedSize);
  sizes.lh = resolvedLineHeight(base);
  const ComputedStyle& root = rootStyle();
  sizes.rem = root.fontDescription().computedSize;
  sizes.rex = sizes.rch = sizes.rem / 2;
  sizes.ric = sizes.rem;
  sizes.rcap = sizes.rem * 0.7f;
  sizes.rlh = resolvedLineHeight(root);
  conversion_ = CSSToLengthConversionData(sizes, {env.viewportWidth, env.viewportHeight}, nullptr, 1);
  parserContext_.mode = css::ParserMode::Standards;
  parserContext_.baseURL = element.document().baseURL();
  // :link state for currentcolor-free link handling (internal flags; :visited never matches).
  insideLink_ = parent && (parent->isLink() || parent->insideLink());
  builder_.setIsLink(pseudo.isNone() && element.isLink());
  builder_.setInsideLink(insideLink_);
  builder_.setWebFontProvider(&engine.fontFaceSet());
}

StyleResolverState::~StyleResolverState() = default;

dom::Document& StyleResolverState::document() const { return element_.document(); }

const ComputedStyle& StyleResolverState::rootStyle() const {
  dom::Element* root = element_.document().documentElement();
  if (root && root != &element_ && root->computedStyle()) return *root->computedStyle();
  return engine_.initialStyle();
}

void StyleResolverState::applyFont() {
  if (fontBuilder_.hasChanges()) builder_.setFontDescription(fontBuilder_.build(parent_, document()));
  fontBuilder_.reset();
  CSSToLengthConversionData::FontSizes sizes = conversion_.fontSizes();
  const float em = builder_.fontDescription().computedSize;
  setFontUnits(sizes, em);
  if (element_.document().documentElement() == &element_ && pseudo_.isNone()) {  // rem on the root: its own font
    sizes.rem = em;
    sizes.rex = sizes.rch = em / 2;
    sizes.ric = em;
    sizes.rcap = em * 0.7f;
  }
  const css::MediaEnvironment& env = engine_.mediaEnvironment();
  conversion_ = CSSToLengthConversionData(sizes, {env.viewportWidth, env.viewportHeight}, nullptr, 1);
}

void StyleResolverState::updateLineHeightUnits() {
  CSSToLengthConversionData::FontSizes sizes = conversion_.fontSizes();
  sizes.lh = resolvedLineHeight(builder_.style());
  if (element_.document().documentElement() == &element_ && pseudo_.isNone()) sizes.rlh = sizes.lh;
  const css::MediaEnvironment& env = engine_.mediaEnvironment();
  bool vp = conversion_.usedViewportUnits(), rem = conversion_.usedRemUnits(), cq = conversion_.usedContainerUnits();
  conversion_ = CSSToLengthConversionData(sizes, {env.viewportWidth, env.viewportHeight}, nullptr, 1);
  if (vp || rem || cq) {  // keep the flags raised by font-* and line-height
    builder_.setHasViewportUnits(builder_.hasViewportUnits() || vp);
    builder_.setHasRemUnits(builder_.hasRemUnits() || rem);
    builder_.setHasContainerUnits(builder_.hasContainerUnits() || cq);
  }
}

void StyleResolverState::recordUnitFlags() {
  builder_.setHasViewportUnits(builder_.hasViewportUnits() || conversion_.usedViewportUnits());
  builder_.setHasRemUnits(builder_.hasRemUnits() || conversion_.usedRemUnits());
  builder_.setHasContainerUnits(builder_.hasContainerUnits() || conversion_.usedContainerUnits());
}

// --- ElementRuleCollector ---------------------------------------------------------------------------------------

ElementRuleCollector::ElementRuleCollector(const dom::Element& element, const dom::PseudoKey& pseudo)
    : element_(element), pseudo_(pseudo) {}

void ElementRuleCollector::collectMatchingRules(const RuleSet& rules, CascadeOrigin origin, uint16_t treeContextOrder) {
  MatchContext ctx;
  ctx.forPseudoElement = !pseudo_.isNone();
  ctx.pseudoElement = cssPseudoElementFor(pseudo_.id);
  auto consider = [&](const std::vector<RuleData>* list) {
    if (!list) return;
    for (const RuleData& r : *list) {
      if (SelectorChecker::match(r.selector(), element_, ctx)) matched_.push_back({&r, origin, treeContextOrder});
    }
  };
  if (ctx.forPseudoElement) {
    if (ctx.pseudoElement != css::PseudoElement::Unknown) consider(rules.pseudoElementRules(ctx.pseudoElement));
    return;
  }
  if (element_.hasID()) consider(rules.idRules(element_.idAttribute()));
  if (element_.hasClass()) {
    const auto& classes = element_.classNames();
    for (size_t i = 0; i < classes.size(); ++i) {
      if (std::find(classes.begin(), classes.begin() + i, classes[i]) == classes.begin() + i) {
        consider(rules.classRules(classes[i]));
      }
    }
  }
  consider(rules.tagRules(element_.localName().toLowerASCII()));
  consider(&rules.universalRules());
}

// Cascade 5 §6.1: matched rules ordered by specificity, then order of appearance. A rule matched through several
// selectors of its list counts once, with the most specific one (Selectors 4 §16).
void ElementRuleCollector::sortAndTransferMatchedRules(MatchResult& result) {
  std::sort(matched_.begin(), matched_.end(), [](const Matched& a, const Matched& b) {
    if (a.rule->rule != b.rule->rule) return a.rule->rule < b.rule->rule;
    return a.rule->specificity > b.rule->specificity;
  });
  matched_.erase(std::unique(matched_.begin(), matched_.end(),
                             [](const Matched& a, const Matched& b) { return a.rule->rule == b.rule->rule; }),
                 matched_.end());
  std::sort(matched_.begin(), matched_.end(), [](const Matched& a, const Matched& b) {
    if (a.rule->specificity != b.rule->specificity) return a.rule->specificity < b.rule->specificity;
    return a.rule->position < b.rule->position;
  });
  for (const Matched& m : matched_) {
    result.addMatched(m.rule->rule->properties(), m.origin, m.treeContextOrder, false, m.rule->layerOrder,
                      CascadePriority::kUnscoped, m.rule->linkMatchType);
  }
  matched_.clear();
}

// --- StyleResolver ----------------------------------------------------------------------------------------------

StyleResolver::StyleResolver(StyleEngine& engine) : engine_(engine) {}

// Cascade 5 §6.2 origins in increasing priority: UA, (user: none in this engine), presentational hints, author
// rules, the style attribute.
void StyleResolver::matchAllRules(dom::Element& element, const dom::PseudoKey& pseudo, MatchResult& result,
                                  bool& anyRuleMatched) {
  ElementRuleCollector ua(element, pseudo);
  ua.collectMatchingRules(engine_.userAgentRules(), CascadeOrigin::UserAgent);
  anyRuleMatched |= ua.hasMatches();
  ua.sortAndTransferMatchedRules(result);
  if (pseudo.isNone()) {
    if (const css::CSSPropertyValueSet* hints = engine_.presentationalHints(element)) {
      result.addMatched(*hints, CascadeOrigin::PresentationalHint, 0xFFFF, false, 0);
    }
  }
  ElementRuleCollector author(element, pseudo);
  author.collectMatchingRules(engine_.authorRules(), CascadeOrigin::Author);
  anyRuleMatched |= author.hasMatches();
  author.sortAndTransferMatchedRules(result);
  if (pseudo.isNone()) {
    if (const css::CSSPropertyValueSet* inlineStyle = engine_.inlineStyle(element)) {
      result.addMatched(*inlineStyle, CascadeOrigin::Author, 0xFFFF, true);
    }
  }
}

std::shared_ptr<const ComputedStyle> StyleResolver::cascadeAndBuild(StyleResolverState& state, const MatchResult& r) {
  StyleCascade cascade(state);
  cascade.addMatchResult(r);
  cascade.apply();
  adjustComputedStyle(state);
  state.recordUnitFlags();
  return state.style().build();
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolveStyle(dom::Element& element, const StyleRecalcContext&,
                                                                 const ComputedStyle* parent,
                                                                 const ComputedStyle* layoutParent) {
  StyleResolverState state(engine_, element, dom::PseudoKey(), parent, layoutParent);
  MatchResult result;
  bool any = false;
  matchAllRules(element, dom::PseudoKey(), result, any);
  return cascadeAndBuild(state, result);
}

std::shared_ptr<const ComputedStyle> StyleResolver::resolvePseudoStyle(dom::Element& element,
                                                                       dom::Element::PseudoId pseudo,
                                                                       const AtomicString& argument,
                                                                       const ComputedStyle& elementStyle,
                                                                       const StyleRecalcContext&) {
  dom::PseudoKey key(pseudo, argument);
  MatchResult result;
  bool any = false;
  matchAllRules(element, key, result, any);
  if (!any) return nullptr;
  StyleResolverState state(engine_, element, key, &elementStyle, &elementStyle);
  return cascadeAndBuild(state, result);
}

// CSS Paged Media 3 §5: wave 0 has no @page rules; the page box gets the initial style.
std::shared_ptr<const ComputedStyle> StyleResolver::styleForPage(int, const AtomicString&) {
  return std::make_shared<const ComputedStyle>(engine_.initialStyle());
}

// CSS Animations 1 §3: a keyframe's declarations cascade over the element's base style.
std::shared_ptr<const ComputedStyle> StyleResolver::styleForKeyframe(dom::Element& element, const ComputedStyle& base,
                                                                     const css::CSSPropertyValueSet& keyframe) {
  dom::Element* parent = element.parentElement();
  StyleResolverState state(engine_, element, dom::PseudoKey(), parent ? parent->computedStyle().get() : nullptr,
                           nullptr);
  state.style() = ComputedStyleBuilder(base);
  MatchResult result;
  result.addMatched(keyframe, CascadeOrigin::Animation);
  return cascadeAndBuild(state, result);
}

}  // namespace web::style

// StyleEngine (docs/design/style.md §3, §11): per-tree-scope sheet collections and rule sets, registered custom
// properties (CSS Properties and Values API 1), the recalc walk over the flat tree (CSS Scoping 1 §3.1) with
// display:contents and pseudo-element styles, ensureComputedStyle for unrendered elements (CSSOM §9) and the
// conservative selector invalidation used until a SelectorInvalidationHandler is installed. Created by w0-style;
// owned by style-cascade.
#include "style/style_engine.h"

#include "css/om/css_style_declaration.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/om/descriptors.h"
#include "dom/character_data.h"
#include "generated/dom/element_names.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/animation/animation_engine.h"
#include "style/computed/computed_value.h"
#include "style/fonts/font_face_set.h"
#include "style/matched_properties_cache.h"
#include "style/perf_stats.h"
#include "style/presentational_hints.h"
#include "style/style_sheet_collection.h"
#include "style/ua_stylesheets.h"

namespace web::style {

namespace {

// Displays whose in-flow children become blockified items (flex, grid, -webkit-box).
bool formatsItemsAsBlocks(EDisplay d) {
  return d == EDisplay::Flex || d == EDisplay::InlineFlex || d == EDisplay::Grid || d == EDisplay::InlineGrid ||
         d == EDisplay::WebkitBox || d == EDisplay::WebkitInlineBox;
}

SelectorInvalidationHandler* gInvalidationHandler = nullptr;

// Keeps the resolver's @scope activations across one pass (style_resolver.h ScopeActivationCache).
class ScopeActivationSession {
 public:
  explicit ScopeActivationSession(ScopeActivationCache& cache) : cache_(cache) { cache_.beginSession(); }
  ~ScopeActivationSession() { cache_.endSession(); }
  ScopeActivationSession(const ScopeActivationSession&) = delete;
  ScopeActivationSession& operator=(const ScopeActivationSession&) = delete;

 private:
  ScopeActivationCache& cache_;
};

const AtomicString& svgNamespace() {
  static const AtomicString ns("http://www.w3.org/2000/svg");
  return ns;
}

bool isStyleElement(const dom::Node& n) {
  if (!n.isElementNode()) return false;
  const auto& e = static_cast<const dom::Element&>(n);
  return e.localName() == "style" && (e.isHTMLElement() || e.namespaceURI() == svgNamespace());
}

// CSS Content 3 §2 / CSS Pseudo 4 §2: ::before and ::after generate a box unless content computes to none (normal
// computes to none for them).
bool generatesBox(const ComputedStyle& pseudo) {
  if (pseudo.isDisplayNone()) return false;
  RefPtr<const css::CSSValue> content = computedValueForProperty(css::PropertyId::Content, pseudo, {});
  return content && !content->isKeyword(css::Keyword::None) && !content->isKeyword(css::Keyword::Normal);
}

bool isHighlightPseudo(dom::PseudoId id) {
  return id == dom::PseudoId::Selection || id == dom::PseudoId::Highlight || id == dom::PseudoId::TargetText ||
         id == dom::PseudoId::SpellingError || id == dom::PseudoId::GrammarError;
}

bool inTopLayer(const dom::Element& e) {
  for (const auto& t : e.document().topLayerElements()) {
    if (t.get() == &e) return true;
  }
  return false;
}

}  // namespace

void setSelectorInvalidationHandler(SelectorInvalidationHandler* h) { gInvalidationHandler = h; }
SelectorInvalidationHandler* selectorInvalidationHandler() { return gInvalidationHandler; }

StyleEngine::StyleEngine(dom::Document& document)
    : document_(document), resolver_(std::make_unique<StyleResolver>(*this)), emptyRules_(std::make_unique<RuleSet>()) {
  CascadeLayerMap layers;
  emptyRules_->finalize(layers);
  initialStyle_ = ComputedStyle::initialStyle();
  // Created before anything is styled, so that a transition started before the first rendering update is not missed
  // (CSS Transitions 1 §3: every style change event can start one).
  animations_ = std::make_unique<AnimationEngine>(*this);
}

StyleEngine::~StyleEngine() {
  if (document_.renderingHost() == this) document_.setRenderingHost(nullptr);
  if (document_.selectorEngine() == this) document_.setSelectorEngine(nullptr);
}

StyleEngine& StyleEngine::from(dom::Document& document) {
  return static_cast<StyleEngine&>(*document.renderingHost());
}

// Media Queries 5 §2: a changed environment re-evaluates @media (RuleSets are rebuilt) and restyles everything when
// any rule or sheet depended on it, or a style used viewport units.
void StyleEngine::setMediaEnvironment(const css::MediaEnvironment& env) {
  ++mediaEpoch_;  // every rule set evaluated its @media against the old environment
  media_ = env;
  sheetsDirty_ = true;
  if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

uint16_t StyleEngine::shadowDepth(const dom::TreeScope& scope) {
  uint16_t depth = 0;
  for (const dom::TreeScope* s = scope.parentTreeScope(); s && depth < 0xFFF0; s = s->parentTreeScope()) ++depth;
  return depth;
}

StyleEngine::ScopedStyle& StyleEngine::scopedStyle(dom::TreeScope& scope) {
  auto& slot = scopes_[&scope];
  if (!slot) {
    slot = std::make_unique<ScopedStyle>();
    slot->scope = &scope;
    slot->collection = std::make_unique<StyleSheetCollection>(scope);
  }
  return *slot;
}

// The document and every shadow root of its shadow-including tree (CSSOM §6.2: each has its own sheets).
void StyleEngine::collectTreeScopes(std::vector<dom::TreeScope*>& out) {
  out.push_back(&document_);
  for (dom::Node* n = dom::ShadowIncludingTraversal::next(document_, &document_); n;
       n = dom::ShadowIncludingTraversal::next(*n, &document_)) {
    if (n->isShadowRoot()) out.push_back(static_cast<dom::ShadowRoot*>(n));
  }
}

void StyleEngine::updateActiveStyleSheets() {
  PerfStats& stats = perfStats();
  PerfTimer timer(stats.sheetUpdateMs);
  ++stats.sheetUpdates;
  resolver_->scopeActivations().clear();  // its keys name the StyleScopes of the rule sets rebuilt here
  std::vector<dom::TreeScope*> scopes;
  collectTreeScopes(scopes);
  std::unordered_map<const dom::TreeScope*, std::unique_ptr<ScopedStyle>> next;
  std::vector<std::pair<dom::TreeScope*, SheetInvalidation>> invalidations;
  css::MediaQueryResultFlags flags;
  auto merge = [&flags](const css::MediaQueryResultFlags& f) {
    flags.viewport |= f.viewport;
    flags.device |= f.device;
    flags.preferences |= f.preferences;
  };
  for (dom::TreeScope* scope : scopes) {
    std::unique_ptr<ScopedStyle> data;
    if (auto it = scopes_.find(scope); it != scopes_.end()) data = std::move(it->second);
    if (!data) {
      data = std::make_unique<ScopedStyle>();
      data->scope = scope;
      data->collection = std::make_unique<StyleSheetCollection>(*scope);
    }
    data->collection->update(media_);
    SheetInvalidation invalidation;
    updateScopeRules(*data, invalidation);
    if (data->rules) merge(data->rules->rules.mediaFlags());
    merge(data->collection->mediaFlags());
    if (!invalidation.empty()) invalidations.push_back({scope, std::move(invalidation)});
    next[scope] = std::move(data);
  }
  scopes_ = std::move(next);
  for (auto it = ruleCache_.begin(); it != ruleCache_.end();) {
    if (it->second.expired()) it = ruleCache_.erase(it);
    else ++it;
  }
  // User sheets: one RuleSet with its own layer order (Cascade 5 §6.4: layers are per origin). addUserStyleSheet
  // restyles the document itself.
  userRules_ = nullptr;
  if (!userSheets_.empty()) {
    auto rules = std::make_unique<RuleSet>();
    rules->setExactIdsAndClasses(!document_.inQuirksMode());
    CascadeLayerMap layers;
    uint16_t order = 0;
    for (const auto& sheet : userSheets_) {
      if (sheet->disabled()) continue;
      css::MediaQueryResultFlags f;
      bool matches = sheet->mediaQueries().empty() || sheet->mediaQueries().evaluate(media_, &f);
      merge(f);
      if (matches) rules->addSheet(*sheet, media_, layers, order++);
    }
    rules->finalize(layers);
    merge(rules->mediaFlags());
    userRules_ = std::move(rules);
  }
  mediaFlags_ = flags;
  rebuildRegistrations();
  if (const RuleSet* rules = authorRules(document_)) fontFaceSet().rebuildFromRules(rules->fontFaceRules());
  else fontFaceSet().rebuildFromRules({});
  resolver_->cache().clear();
  sheetsDirty_ = false;
  document_.setStyleSheetsDirty(false);
  for (auto& [scope, invalidation] : invalidations) invalidateForSheetChange(*scope, invalidation);
}

namespace {

std::vector<uint64_t> versionsOf(const std::vector<RefPtr<css::CSSStyleSheet>>& sheets) {
  std::vector<uint64_t> versions;
  versions.reserve(sheets.size());
  for (const auto& sheet : sheets) versions.push_back(sheet->version());
  return versions;
}

}  // namespace

// One tree scope's rule set after its collection was updated (style.md §3): kept while its active sheets (and their
// versions) and the media environment are those it was built from; sheets added after the others are indexed into
// it in place; any other change builds a new one. Shadow trees with the same active sheets (one adopted sheet in
// every instance of a component) share one rule set. `invalidation` gets what the change can restyle: the new rules'
// subjects when sheets were only added (anywhere in the list), else everything in the scope.
void StyleEngine::updateScopeRules(ScopedStyle& data, SheetInvalidation& invalidation) {
  PerfStats& stats = perfStats();
  const auto& active = data.collection->activeSheets();
  std::shared_ptr<ScopeRules> old = data.rules;
  if (active.empty()) {
    if (old) invalidation.everything = true;
    data.rules = nullptr;
    return;
  }
  const std::vector<uint64_t> versions = versionsOf(active);
  const bool exact = !document_.inQuirksMode();
  const bool sameEnvironment = old && old->mediaEpoch == mediaEpoch_ && old->rules.exactIdsAndClasses() == exact;
  if (sameEnvironment && old->sheets == active && old->versions == versions) return;
  // Which active sheets are new: the old ones must all still be there, in order and unchanged.
  std::vector<bool> isNew(active.size(), true);
  bool added = sameEnvironment;
  size_t prefix = 0;
  if (added) {
    size_t j = 0;
    for (size_t i = 0; i < active.size() && j < old->sheets.size(); ++i) {
      if (active[i] == old->sheets[j] && versions[i] == old->versions[j]) {
        isNew[i] = false;
        if (prefix == i) ++prefix;
        ++j;
      }
    }
    added = j == old->sheets.size();
  }
  if (!added) invalidation.everything = true;
  // CSS Cascade 5 §6.4.3: a layer's order is that of its first declaration, so a new sheet before an old one that
  // declares layers (`@layer b, a;`, an empty `@layer b {}`, `@import ... layer(b)`) can reorder the old layers and
  // change which old rules win, on elements no new key names.
  if (added) {
    size_t lastOld = 0;
    for (size_t i = 0; i < active.size(); ++i) {
      if (!isNew[i]) lastOld = i;
    }
    for (size_t i = 0; i < lastOld && !invalidation.everything; ++i) {
      if (isNew[i] && RuleSet::declaresLayers(*active[i])) invalidation.everything = true;
    }
  }
  SheetInvalidation* record = added ? &invalidation : nullptr;
  // In place: the new sheets all follow the old ones and declare no layer, and nobody else uses the set.
  bool append = added && prefix == old->sheets.size() && !old->shared && old.use_count() == 2;
  for (size_t i = prefix; append && i < active.size(); ++i) append = !RuleSet::declaresLayers(*active[i]);
  if (append) {
    const size_t before = old->rules.ruleDataCount();
    for (size_t i = prefix; i < active.size(); ++i) old->rules.appendSheet(*active[i], media_, old->layers, record);
    old->sheets = active;
    old->versions = versions;
    ++stats.ruleSetAppends;
    stats.rulesIndexed += old->rules.ruleDataCount() - before;
    return;
  }
  const bool shareable = data.scope != &document_;
  std::vector<std::pair<const void*, uint64_t>> key;
  if (shareable) {
    key.reserve(active.size() + 1);
    key.push_back({exact ? &document_ : nullptr, mediaEpoch_});
    for (size_t i = 0; i < active.size(); ++i) key.push_back({active[i].get(), versions[i]});
    if (auto it = ruleCache_.find(key); it != ruleCache_.end()) {
      if (std::shared_ptr<ScopeRules> shared = it->second.lock()) {
        data.rules = std::move(shared);
        invalidation.everything = true;  // what changed is not recorded for a shared set
        return;
      }
    }
  }
  auto rules = std::make_shared<ScopeRules>();
  rules->rules.setExactIdsAndClasses(exact);
  ++stats.ruleSetBuilds;
  // CSS Cascade 5 §6.4: one layer order per tree scope, shared by all of its sheets.
  uint16_t order = 0;
  for (size_t i = 0; i < active.size(); ++i) {
    rules->rules.addSheet(*active[i], media_, rules->layers, order++, isNew[i] ? record : nullptr);
  }
  rules->rules.finalize(rules->layers);
  stats.rulesIndexed += rules->rules.ruleDataCount();
  rules->sheets = active;
  rules->versions = versions;
  rules->mediaEpoch = mediaEpoch_;
  if (shareable) {
    rules->shared = true;
    ruleCache_[key] = rules;
  }
  data.rules = std::move(rules);
}

// Marks what a sheet change restyles in one tree scope (Blink's StyleSheetInvalidationAnalysis): its whole tree (the
// document's, or the shadow host's flat subtree, which holds the host, its shadow tree and its slotted children), or
// the elements carrying a key of the new rules (their style changes; inheritance reaches their descendants through
// the recalc). The walk includes nested shadow trees: marking more than needed only costs time.
void StyleEngine::invalidateForSheetChange(dom::TreeScope& scope, const SheetInvalidation& invalidation) {
  const bool isDocument = &scope == &document_;
  if (invalidation.everything || (invalidation.root && !isDocument)) {
    if (isDocument) {
      if (dom::Element* root = document_.documentElement()) {
        root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
        ++perfStats().sheetUpdateFullRestyles;
      }
    } else if (dom::Element* host = static_cast<dom::ShadowRoot&>(scope.rootNode()).hostElement()) {
      host->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    }
    return;
  }
  if (invalidation.root) {
    if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
  if (!invalidation.keyframes.empty()) {
    // Keyframes names are tree-scoped references (CSS Scoping 1 §3.5): looked up from the referencing scope outwards,
    // so a scope's @keyframes reach its own tree, the trees nested in it and, through :host rules, the host.
    dom::Node* top = &scope.rootNode();
    if (!isDocument) top = static_cast<dom::ShadowRoot&>(scope.rootNode()).hostElement();
    auto animates = [&](const ComputedStyle* style) {
      if (!style) return false;
      for (const AnimationList::Name& n : style->animationName()) {
        if (!n.none && invalidation.keyframes.count(n.name)) return true;
      }
      return false;
    };
    for (dom::Node* n = top; n; n = dom::ShadowIncludingTraversal::next(*n, top)) {
      if (!n->isElementNode()) continue;
      auto& e = static_cast<dom::Element&>(*n);
      bool hit = animates(e.computedStyle().get());
      for (dom::PseudoId id : {dom::PseudoId::Before, dom::PseudoId::After, dom::PseudoId::Marker, dom::PseudoId::Backdrop}) {
        hit = hit || animates(e.pseudoElementStyle(dom::PseudoKey(id)).get());
      }
      if (hit) e.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
    }
  }
  // Ids and classes compare ASCII case-insensitively in quirks mode (Selectors 4 §6.6).
  const bool quirks = document_.inQuirksMode();
  auto folded = [quirks](const std::unordered_set<AtomicString>& keys) {
    if (!quirks) return keys;
    std::unordered_set<AtomicString> out;
    for (const AtomicString& k : keys) out.insert(k.toLowerASCII());
    return out;
  };
  const std::unordered_set<AtomicString> ids = folded(invalidation.ids), classes = folded(invalidation.classes),
                                         subtreeIds = folded(invalidation.subtreeIds),
                                         subtreeClasses = folded(invalidation.subtreeClasses),
                                         parentIds = folded(invalidation.parentSubtreeIds),
                                         parentClasses = folded(invalidation.parentSubtreeClasses);
  auto carries = [quirks](const dom::Element& e, const std::unordered_set<AtomicString>& ids,
                          const std::unordered_set<AtomicString>& classes) {
    if (!ids.empty() && e.hasID() && ids.count(quirks ? e.idAttribute().toLowerASCII() : e.idAttribute())) return true;
    if (!classes.empty() && e.hasClass()) {
      for (const AtomicString& c : e.classNames()) {
        if (classes.count(quirks ? c.toLowerASCII() : c)) return true;
      }
    }
    return false;
  };
  const bool anyKeys = !invalidation.ids.empty() || !invalidation.classes.empty() || !invalidation.attributes.empty() ||
                       !invalidation.tags.empty() || !subtreeIds.empty() || !subtreeClasses.empty() ||
                       !parentIds.empty() || !parentClasses.empty();
  if (!anyKeys) return;
  dom::Node& top = scope.rootNode();
  for (dom::Node* n = dom::ShadowIncludingTraversal::next(top, &top); n; n = dom::ShadowIncludingTraversal::next(*n, &top)) {
    if (!n->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*n);
    if (carries(e, subtreeIds, subtreeClasses)) e.setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    if (carries(e, parentIds, parentClasses)) {
      if (dom::Element* parent = e.parentElement()) parent->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
      else if (dom::ContainerNode* p = e.parentNode(); p && p->isShadowRoot())
        static_cast<dom::ShadowRoot*>(p)->hostElement()->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    }
    bool hit = !invalidation.tags.empty() && invalidation.tags.count(e.localName().toLowerASCII());
    hit = hit || carries(e, ids, classes);
    if (!hit && e.hasAttributes() && !invalidation.attributes.empty()) {
      for (const dom::Attribute& a : e.attributes()) {
        if (invalidation.attributes.count(a.name.localName().toLowerASCII())) {
          hit = true;
          break;
        }
      }
    }
    if (hit) e.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
}

bool StyleEngine::needsStyleRecalc() const {
  return sheetsDirty_ || document_.needsStyleRecalc() || !fontRefresh_.empty();
}

const RuleSet& StyleEngine::userAgentRules() const { return uaRuleSet(document_.inQuirksMode()); }

const RuleSet& StyleEngine::authorRules() const {
  const RuleSet* r = authorRules(document_);
  return r ? *r : *emptyRules_;
}

const RuleSet* StyleEngine::authorRules(const dom::TreeScope& scope) const {
  auto it = scopes_.find(&scope);
  return it == scopes_.end() || !it->second || !it->second->rules ? nullptr : &it->second->rules->rules;
}

const ComputedStyle& StyleEngine::initialStyle() const { return *initialStyle_; }

void StyleEngine::addUserStyleSheet(RefPtr<css::CSSStyleSheet> sheet) {
  if (!sheet) return;
  userSheets_.push_back(std::move(sheet));
  sheetsDirty_ = true;
  if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

// --- registered custom properties (CSS Properties and Values API 1) ----------------------------------------------

namespace {

// §2.1 / §3.1: the initial value must parse against the syntax; its computed value is context-free (absolute and
// viewport lengths, colors) and is computed against the root (or a detached element) for viewport units.
RefPtr<const css::CSSValue> computeInitial(StyleEngine& engine, const PropertyRegistration& reg,
                                           const css::CSSValue* specified) {
  if (!specified) return nullptr;
  if (!reg.grammar) {
    if (specified->kind() == css::CSSValue::Kind::Unparsed) return RefPtr<const css::CSSValue>(specified);
    String text = specified->cssText();
    RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(text.view());
    return css::parseCustomPropertyValue(t->range(), css::ParserContext());
  }
  css::TokenRange range;
  RefPtr<const css::TokenizedText> keep;
  if (specified->kind() == css::CSSValue::Kind::Unparsed) {
    range = specified->to<css::CSSUnparsedValue>().tokens();
  } else {
    keep = css::TokenizedText::tokenize(specified->cssText().view());
    range = keep->range();
  }
  RefPtr<const css::CSSValue> parsed = reg.grammar->parse(range, css::ParserContext());
  if (!parsed) return nullptr;
  dom::Element* root = engine.document().documentElement();
  if (!root) return parsed;
  StyleResolverState state(engine, *root, dom::PseudoKey(), nullptr, nullptr);
  RefPtr<const css::CSSValue> computed = computeRegisteredValue(&state, *parsed);
  return computed ? computed : parsed;
}

bool sameRegistration(const PropertyRegistration& a, const PropertyRegistration& b) {
  return a.syntax == b.syntax && a.inherits == b.inherits &&
         css::valuesEqual(a.initialValue.get(), b.initialValue.get());
}

}  // namespace

// §2.1: a registration made with CSS.registerProperty() wins over @property rules; among @property rules the one
// the cascade picks (highest layer, last in order) applies. Invalid @property rules were dropped by the parser.
void StyleEngine::rebuildRegistrations() {
  std::unordered_map<AtomicString, PropertyRegistration> regs;
  if (const RuleSet* rules = authorRules(document_)) {
    for (const css::CSSPropertyRule* rule : rules->propertyRules()) {
      if (regs.count(rule->name())) continue;
      const css::CSSPropertyRule* winner = rules->propertyRule(rule->name());
      if (!winner) continue;
      PropertyRegistration reg;
      reg.name = winner->name();
      reg.syntax = winner->syntax();
      reg.inherits = winner->inherits();
      if (!compileRegistrationSyntax(reg.syntax, reg.grammar)) continue;
      reg.initialValue = computeInitial(*this, reg, winner->descriptors().find("initial-value"));
      if (reg.grammar && !reg.initialValue) continue;
      regs.emplace(reg.name, std::move(reg));
    }
  }
  for (const auto& [name, reg] : registrations_) regs[name] = reg;
  bool changed = regs.size() != effectiveRegistrations_.size();
  for (const auto& [name, reg] : regs) {
    auto it = effectiveRegistrations_.find(name);
    if (it == effectiveRegistrations_.end() || !sameRegistration(it->second, reg)) changed = true;
  }
  effectiveRegistrations_ = std::move(regs);
  if (changed) {
    resolver_->cache().clear();
    if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  }
}

// CSS Properties and Values API 1 §3.1 registerProperty(): the name must be a custom property name not yet
// registered; the syntax must parse; unless it is "*", the initial value must be present, match the syntax and be
// computationally independent.
void StyleEngine::registerProperty(const PropertyRegistration& registration, ExceptionState& es) {
  StringView name = registration.name.view();
  if (name.size() < 3 || name[0] != '-' || name[1] != '-') {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("The name provided is not a valid custom property name."));
    return;
  }
  if (registrations_.count(registration.name)) {
    es.throwDOMException(DOMExceptionCode::InvalidModificationError, String("The name has already been registered."));
    return;
  }
  PropertyRegistration reg = registration;
  if (!compileRegistrationSyntax(reg.syntax, reg.grammar)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("The syntax provided is not a valid custom property syntax."));
    return;
  }
  if (reg.grammar) {
    if (!registration.initialValue) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, String("An initial value must be provided if the syntax is not '*'"));
      return;
    }
    String text = registration.initialValue->cssText();
    RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(text.view());
    if (!css::validPropertyInitialValue(reg.syntax.view(), t->range(), css::ParserContext())) {
      es.throwDOMException(DOMExceptionCode::SyntaxError,
                           String("The initial value provided does not parse for the given syntax, or is not "
                                  "computationally independent."));
      return;
    }
  }
  reg.initialValue = computeInitial(*this, reg, registration.initialValue.get());
  registrations_.emplace(reg.name, std::move(reg));
  rebuildRegistrations();
}

const PropertyRegistration* StyleEngine::registeredProperty(const AtomicString& name) const {
  auto it = effectiveRegistrations_.find(name);
  return it == effectiveRegistrations_.end() ? nullptr : &it->second;
}

const std::unordered_map<AtomicString, PropertyRegistration>& StyleEngine::registeredProperties() const {
  return effectiveRegistrations_;
}

const css::CSSPropertyRule* StyleEngine::propertyRegistration(const AtomicString& name) const {
  const RuleSet* rules = authorRules(document_);
  return rules ? rules->propertyRule(name) : nullptr;
}

// Tree-scoped names (CSS Scoping 1 §3.5): the name resolves in the given tree scope, then its ancestors.
const css::CSSKeyframesRule* StyleEngine::keyframesRule(const AtomicString& name, const dom::TreeScope& scope) const {
  for (const dom::TreeScope* s = &scope; s; s = s->parentTreeScope()) {
    if (const RuleSet* rules = authorRules(*s)) {
      if (const auto* r = rules->keyframesRule(name)) return r;
    }
  }
  return userAgentRules().keyframesRule(name);
}

const css::CSSCounterStyleRule* StyleEngine::counterStyleRule(const AtomicString& name) const {
  if (const RuleSet* rules = authorRules(document_)) {
    if (const auto* r = rules->counterStyleRule(name)) return r;
  }
  return userAgentRules().counterStyleRule(name);
}

const css::CSSPositionTryRule* StyleEngine::positionTryRule(const AtomicString& name,
                                                            const dom::TreeScope& scope) const {
  for (const dom::TreeScope* s = &scope; s; s = s->parentTreeScope()) {
    if (const RuleSet* rules = authorRules(*s)) {
      if (const auto* r = rules->positionTryRule(name)) return r;
    }
  }
  return nullptr;
}

const css::CSSFunctionRule* StyleEngine::functionRule(const AtomicString& name, const dom::TreeScope* scope) const {
  for (const dom::TreeScope* s = scope ? scope : &document_; s; s = s->parentTreeScope()) {
    if (const RuleSet* rules = authorRules(*s)) {
      if (const auto* r = rules->functionRule(name)) return r;
    }
  }
  return userAgentRules().functionRule(name);
}

// --- recalc (style.md §11) --------------------------------------------------------------------------------------

void StyleEngine::recalcStyle() {
  if (inRecalc_) return;
  inRecalc_ = true;
  PerfStats& stats = perfStats();
  const uint64_t restyledBefore = stats.elementsRestyled;
  const double start = perfNowMs(), sheetMsBefore = stats.sheetUpdateMs;
  if (gInvalidationHandler) gInvalidationHandler->beforeRecalc(*this);
  if (sheetsDirty_ || document_.styleSheetsDirty()) updateActiveStyleSheets();
  // CSS Animations 1 §3 / CSS Transitions 1 §3: an animation or transition started by this style change applies in
  // the same style change event (getComputedStyle sees its start), so the elements whose ones started in the walk
  // are resolved once more. Each pass starts nothing new unless a style read by the first changed; two at most.
  for (int pass = 0; pass < 2; ++pass) {
    if (dom::Element* root = document_.documentElement()) {
      ScopeActivationSession session(resolver_->scopeActivations());  // @scope roots shared along the walk
      RecalcFlags flags;
      flags.visitAll = !fontRefresh_.empty();  // scheduleFontRefresh marks no dirty bits
      recalcElement(*root, nullptr, nullptr, flags);
    }
    fontRefresh_.clear();
    document_.clearNeedsStyleRecalc();
    document_.setChildNeedsStyleRecalc(false);
    if (pass || !animations_ || !animations_->applyDeferredRestyles()) break;
  }
  ++stats.recalcs;
  if (!stats.inRenderingUpdate) {
    const uint64_t restyled = stats.elementsRestyled - restyledBefore;
    ++stats.forcedRecalcs;
    stats.forcedElementsRestyled += restyled;
    if (restyled > stats.maxRestyledPerForced) stats.maxRestyledPerForced = restyled;
  }
  stats.recalcMs += perfNowMs() - start - (stats.sheetUpdateMs - sheetMsBefore);  // sheet updates counted apart
  inRecalc_ = false;
}

// The walk keeps its own stack (pre-order, the order of the recursive description): script-built trees can be far
// deeper than the parser's 512 levels.
void StyleEngine::recalcElement(dom::Element& rootElement, const ComputedStyle* rootParent,
                                const ComputedStyle* rootLayoutParent, RecalcFlags rootFlags) {
  struct Frame {
    dom::Element* element;
    const ComputedStyle* parent;        // owned by the parent element, unchanged while its subtree is walked
    const ComputedStyle* layoutParent;
    RecalcFlags flags;
  };
  std::vector<Frame> stack{{&rootElement, rootParent, rootLayoutParent, rootFlags}};
  std::vector<Frame> children;
  while (!stack.empty()) {
    const Frame frame = stack.back();
    stack.pop_back();
    dom::Element& element = *frame.element;
    const RecalcFlags flags = frame.flags;
    bool dirty = flags.force || element.needsStyleRecalc() || !element.computedStyle();
    if (!dirty && !element.childNeedsStyleRecalc() && !flags.visitAll) continue;
    RecalcFlags childFlags{flags.force, false, false};
    bool nonInheritedChanged = false;
    if (!dirty && (flags.fonts || (!fontRefresh_.empty() && fontRefresh_.count(&element)))) {
      // A web font load: the style only needs the new font generation, unless a value read the font's metrics.
      if (canRefreshFonts(element)) {
        refreshFonts(element);
        childFlags.fonts = true;
      } else {
        dirty = true;
      }
    }
    if (dirty) {
      const dom::StyleChangeType change = element.styleChangeType();
      std::shared_ptr<const ComputedStyle> old = element.computedStyle();
      StyleRecalcContext ctx;
      ctx.oldStyle = old.get();
      std::shared_ptr<const ComputedStyle> style = resolver_->resolveStyle(element, ctx, frame.parent, frame.layoutParent);
      ++perfStats().elementsRestyled;
      // Equal custom properties keep the old map's nodes, so the descendants' maps (built on this one) stay the
      // objects they were and comparing them is O(1) (pages declare thousands of variables on :root).
      if (old && !old->customProperties().sameObject(style->customProperties()) &&
          old->customProperties() == style->customProperties()) {
        ComputedStyleBuilder builder(*style);
        builder.adoptCustomProperties(old->customProperties());
        style = builder.build();
      }
      StyleRecalcChange record;
      record.element = &element;
      record.diff = old ? old->diff(*style) : StyleDifference{true};
      record.reattach = record.diff.reattach || element.needsReattachLayoutTree();
      if (animations_) animations_->updateCSSAnimations(element, dom::PseudoId::None, old.get(), *style);
      element.setComputedStyle(style);
      if (!style->isDisplayNone()) updatePseudoStyles(element, *style, record);
      if (!record.diff.isEmpty() || record.reattach) recalcChanges_.push_back(record);
      // Descend when the change is subtree-wide or the inherited data changed (custom properties included); a child
      // that inherited a non-inherited property explicitly follows non-inherited changes too.
      childFlags.force = flags.force || change == dom::StyleChangeType::SubtreeChange ||
                         change == dom::StyleChangeType::Reattach || !old || !old->inheritedEqual(*style);
      // A web font load changed only the font generation: the descendants need it, not the cascade (refreshFonts).
      if (childFlags.force && !flags.force && change != dom::StyleChangeType::SubtreeChange &&
          change != dom::StyleChangeType::Reattach && old &&
          old->fontGeneration() != style->fontGeneration()) {
        ComputedStyleBuilder sameGeneration(*style);
        sameGeneration.refreshFonts(old->fontGeneration());
        if (old->inheritedEqual(*sameGeneration.build())) {
          childFlags.force = false;
          childFlags.fonts = true;
        }
      }
      // The root's font is every rem unit's base (CSS Values 4 §6.1.1).
      if (old && document_.documentElement() == &element && !(old->fontDescription() == style->fontDescription())) {
        childFlags.force = true;
      }
      nonInheritedChanged = old && !old->nonInheritedEqual(*style);
      // CSS Display 3 §2.7: the children of a flex or grid container are blockified, so they go stale when only the parent's
      // display crosses that line (a script toggling a class from block to flex).
      if (old && (formatsItemsAsBlocks(old->display()) != formatsItemsAsBlocks(style->display()))) childFlags.force = true;
    }
    // Dirty bits of shadow trees and slotted light children climb to the host through the DOM tree, not the flat
    // tree: a host whose descendants are dirty visits its whole flat subtree (restyling only what is dirty).
    if (element.isShadowHost() && element.childNeedsStyleRecalc()) childFlags.visitAll = true;
    for (dom::ShadowRoot* root : {element.authorShadowRoot(), element.userAgentShadowRoot()}) {
      if (!root) continue;
      if (root->childNeedsStyleRecalc() || root->needsStyleRecalc()) childFlags.visitAll = true;
      root->clearNeedsStyleRecalc();
      root->setChildNeedsStyleRecalc(false);
    }
    if (flags.visitAll) childFlags.visitAll = true;
    element.clearNeedsStyleRecalc();
    element.setChildNeedsStyleRecalc(false);
    const ComputedStyle& style = *element.computedStyle();
    if (style.isDisplayNone()) {  // display:none subtrees are not styled (ensureComputedStyle computes on demand)
      clearSubtreeStyles(element);
      continue;
    }
    // display: contents boxes are skipped by layout; their children's layout parent is the nearest box ancestor.
    const ComputedStyle* childLayoutParent =
        style.isDisplayContents() && frame.layoutParent ? frame.layoutParent : &style;
    children.clear();
    for (dom::Node* child = dom::FlatTreeTraversal::firstChild(element); child;
         child = dom::FlatTreeTraversal::nextSibling(*child)) {
      if (!child->isElementNode()) continue;
      auto& e = static_cast<dom::Element&>(*child);
      RecalcFlags f = childFlags;
      if (nonInheritedChanged && e.computedStyle() && e.computedStyle()->hasExplicitInheritance()) f.force = true;
      children.push_back({&e, &style, childLayoutParent, f});
    }
    stack.insert(stack.end(), children.rbegin(), children.rend());  // first child on top
  }
}

// CSS Pseudo 4 §2-§3: ::before/::after exist when `content` generates something; ::marker for list items (CSS Lists
// 3 §2); ::backdrop for elements in the top layer (CSS Position 4 §4). Their parent style is the element's.
void StyleEngine::updatePseudoStyles(dom::Element& element, const ComputedStyle& style, StyleRecalcChange& change) {
  StyleRecalcContext ctx;
  const bool topLayer = inTopLayer(element);
  for (dom::PseudoId id : {dom::PseudoId::Before, dom::PseudoId::After, dom::PseudoId::Marker, dom::PseudoId::Backdrop}) {
    std::shared_ptr<const ComputedStyle> pseudo;
    const dom::PseudoKey key(id);
    if (id == dom::PseudoId::Before || id == dom::PseudoId::After) {
      const bool hadStyle = element.pseudoElementStyle(key) != nullptr;
      pseudo = resolver_->resolveGeneratedContentStyle(element, key, style, ctx, hadStyle);
      if (pseudo && !generatesBox(*pseudo)) pseudo = nullptr;
    } else if (id == dom::PseudoId::Marker) {
      if (style.display() == EDisplay::ListItem) {
        pseudo = resolver_->resolvePseudoStyle(element, key, style, style, ctx, false);
        if (pseudo && pseudo->isDisplayNone()) pseudo = nullptr;
      }
    } else if (topLayer) {
      pseudo = resolver_->resolvePseudoStyle(element, key, style, style, ctx, false);
      if (pseudo && pseudo->isDisplayNone()) pseudo = nullptr;
    }
    const auto& old = element.pseudoElementStyle(key);
    if (!old && !pseudo) continue;
    // CSS Animations 1 §3 / CSS Transitions 1 §3: pseudo-elements run CSS animations and transitions too; one that
    // stops generating a box cancels them.
    if (animations_ && pseudo) animations_->updateCSSAnimations(element, id, old.get(), *pseudo);
    else if (animations_) animations_->pseudoElementRemoved(element, id);
    if (!old || !pseudo) change.reattach = true;
    else change.diff.merge(old->diff(*pseudo));
    element.setPseudoElementStyle(key, std::move(pseudo));
  }
  // CSS Pseudo 4 section 2.4 ::first-letter: the letter box is built by layout (updateFirstLetter) from this style, and
  // runs when the element's change is not empty, so a restyle that only changes which ::first-letter rules match (a class
  // toggle) must show up as a difference. Its presence flipping asks for a layout pass, not for a reattach.
  {
    const dom::PseudoKey key(dom::PseudoId::FirstLetter);
    std::shared_ptr<const ComputedStyle> letter = firstLetterStyle(element);
    const auto& old = element.pseudoElementStyle(key);
    if (old || letter) {
      if (!old || !letter) change.diff.layout = true;
      else change.diff.merge(old->diff(*letter));
      element.setPseudoElementStyle(key, std::move(letter));
    }
  }
}

void StyleEngine::scheduleFontRefresh(dom::Element& element) {
  fontRefresh_.insert(&element);
  document_.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);  // makes the next rendering update run recalc
}

// The style of `element` and its pseudo-elements stays what the cascade gives once the fonts changed, except for the
// font generation (and the FontList it caches): nothing read the primary font's metrics (ex, ch, ic, cap, lh, and
// font-size-adjust, which scales by them), and no animation or transition runs on the element.
bool StyleEngine::canRefreshFonts(const dom::Element& element) const {
  auto independent = [](const ComputedStyle* style) {
    return !style || (!style->usesFontMetrics() && !style->fontSizeAdjustSpec().get());
  };
  const ComputedStyle* style = element.computedStyle().get();
  if (!style || !independent(style) || element.animationData()) return false;
  for (dom::PseudoId id : {dom::PseudoId::Before, dom::PseudoId::After, dom::PseudoId::Marker, dom::PseudoId::Backdrop,
                           dom::PseudoId::FirstLetter}) {
    if (!independent(element.pseudoElementStyle(dom::PseudoKey(id)).get())) return false;
  }
  return true;
}

// What resolving the style again would give (the change is a layout difference: text is shaped again).
void StyleEngine::refreshFonts(dom::Element& element) {
  const uint32_t generation = fontFaceSet().generation();
  std::shared_ptr<const ComputedStyle> old = element.computedStyle();
  if (old->fontGeneration() == generation) return;
  auto refreshed = [generation](const ComputedStyle& style) {
    ComputedStyleBuilder builder(style);
    builder.refreshFonts(generation);
    return builder.build();
  };
  std::shared_ptr<const ComputedStyle> style = refreshed(*old);
  StyleRecalcChange record;
  record.element = &element;
  record.diff = old->diff(*style);
  record.reattach = record.diff.reattach || element.needsReattachLayoutTree();
  element.setComputedStyle(style);
  for (dom::PseudoId id : {dom::PseudoId::Before, dom::PseudoId::After, dom::PseudoId::Marker, dom::PseudoId::Backdrop,
                           dom::PseudoId::FirstLetter}) {
    const dom::PseudoKey key(id);
    const std::shared_ptr<const ComputedStyle>& pseudo = element.pseudoElementStyle(key);
    if (!pseudo) continue;
    std::shared_ptr<const ComputedStyle> next = refreshed(*pseudo);
    record.diff.merge(pseudo->diff(*next));
    element.setPseudoElementStyle(key, std::move(next));
  }
  ++perfStats().fontRefreshes;
  if (!record.diff.isEmpty() || record.reattach) recalcChanges_.push_back(record);
}

void StyleEngine::clearSubtreeStyles(dom::Element& element) {
  for (dom::Node* n = dom::ShadowIncludingTraversal::next(element, &element); n;
       n = dom::ShadowIncludingTraversal::next(*n, &element)) {
    n->clearNeedsStyleRecalc();
    n->setChildNeedsStyleRecalc(false);
    if (!n->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*n);
    if (!e.computedStyle()) continue;
    e.setComputedStyle(nullptr);
    e.clearPseudoElementData();
  }
}

std::vector<StyleRecalcChange> StyleEngine::takeRecalcChanges() { return std::move(recalcChanges_); }

// CSSOM §9: styles of elements outside the rendered tree (display:none subtrees, elements outside the flat tree)
// are computed on demand from their ancestors' and not stored.
std::shared_ptr<const ComputedStyle> StyleEngine::ensureComputedStyle(dom::Element& element, const dom::PseudoKey& key) {
  if (!inRecalc_ && needsStyleRecalc()) recalcStyle();
  ScopeActivationSession session(resolver_->scopeActivations());
  std::shared_ptr<const ComputedStyle> style = element.computedStyle();
  if (!style) {
    // The unstyled ancestors (display:none subtrees can be deep): resolved top-down without recursion.
    std::vector<std::pair<dom::Element*, bool>> chain;  // element, outside the flat tree
    for (dom::Element* e = &element; e && !e->computedStyle() && chain.size() < 100000;) {
      dom::Element* parent = dom::FlatTreeTraversal::parentElement(*e);
      bool outside = false;
      if (!parent && e->parentElement() && document_.documentElement() != e) {
        parent = e->parentElement();  // outside the flat tree (an unassigned host child): its DOM parent
        outside = true;
      }
      chain.push_back({e, outside});
      e = parent;
    }
    dom::Element* top = chain.back().first;
    dom::Element* topParent = chain.back().second ? top->parentElement() : dom::FlatTreeTraversal::parentElement(*top);
    std::shared_ptr<const ComputedStyle> parentStyle = topParent ? topParent->computedStyle() : nullptr;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
      StyleRecalcContext ctx;
      ctx.isOutsideFlatTree = it->second;
      parentStyle = resolver_->resolveStyle(*it->first, ctx, parentStyle.get(), parentStyle.get());
    }
    style = parentStyle;
  }
  if (key.isNone()) return style;
  if (const auto& stored = element.pseudoElementStyle(key)) return stored;
  if (isHighlightPseudo(key.id) && (!key.parent || key.parent->isNone())) return highlightStyle(element, key, style);
  if ((key.id == dom::PseudoId::FirstLine || key.id == dom::PseudoId::FirstLetter) && (!key.parent || key.parent->isNone())) {
    std::shared_ptr<const ComputedStyle> firstLine = firstLineStyle(element, style);
    if (key.id == dom::PseudoId::FirstLine && firstLine) return firstLine;
    // CSS Pseudo 4 §2.4: ::first-letter inherits from ::first-line (Chrome 156: when ::first-letter rules match).
    if (key.id == dom::PseudoId::FirstLetter && firstLine) {
      StyleRecalcContext ctx;
      if (auto letter = resolver_->resolvePseudoStyle(element, key, *firstLine, *style, ctx, true)) return letter;
    }
  }
  // CSSOM §9: a pseudo-element without a box (or matching rules) still has the style its rules would give it.
  std::shared_ptr<const ComputedStyle> parentStyle = parentStyleForPseudo(element, key, style);
  StyleRecalcContext ctx;
  return resolver_->resolvePseudoStyle(element, key, *parentStyle, *style, ctx, false);
}

namespace {

bool isBlockContainerDisplay(EDisplay d) {
  return d == EDisplay::Block || d == EDisplay::ListItem || d == EDisplay::FlowRoot || d == EDisplay::InlineBlock ||
         d == EDisplay::TableCell || d == EDisplay::TableCaption;
}

bool isAtomicInlineDisplay(EDisplay d) {
  return d == EDisplay::InlineBlock || d == EDisplay::InlineTable || d == EDisplay::InlineFlex ||
         d == EDisplay::InlineGrid || d == EDisplay::WebkitInlineBox || d == EDisplay::Math;
}

bool isWhitespaceOnly(const dom::Node& n) {
  const String& data = static_cast<const dom::CharacterData&>(n).data();
  for (size_t i = 0; i < data.length(); ++i) {
    char16_t c = data[i];
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return false;
  }
  return true;
}

bool outOfFlowOrFloat(const ComputedStyle& s) { return s.isFloating() || s.hasOutOfFlowPosition(); }

// A block container whose in-flow content is inline-level: its first formatted line is its own (Chrome 156 reports
// an inherited ::first-line only for these).
bool holdsLines(dom::Element& element, const ComputedStyle& style) {
  if (!isBlockContainerDisplay(style.display())) return false;
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(element); c; c = dom::FlatTreeTraversal::nextSibling(*c)) {
    if (!c->isElementNode()) continue;
    const auto& child = static_cast<dom::Element&>(*c);
    const ComputedStyle* s = child.computedStyle().get();
    if (!s || s->isDisplayNone() || s->isDisplayContents() || outOfFlowOrFloat(*s)) continue;
    if (!s->isInlineLevel()) return false;
  }
  return true;
}

}  // namespace

// Blink LayoutBlock::FirstLineStyleParentBlock / EnclosingFirstLineStyleBlock over the DOM: a block-level box that is
// the first in-flow box of a block container continues that container's first formatted line (comments, collapsible
// white space, display: none and out-of-flow siblings generate no box before it; a ::before box does).
std::shared_ptr<const ComputedStyle> StyleEngine::firstLineStyle(dom::Element& element,
                                                                 const std::shared_ptr<const ComputedStyle>& style) {
  StyleRecalcContext ctx;
  const dom::PseudoKey key(dom::PseudoId::FirstLine);
  if (!style || !isBlockContainerDisplay(style->display())) return nullptr;
  if (auto own = resolver_->resolvePseudoStyle(element, key, *style, *style, ctx, true)) return own;
  if (!holdsLines(element, *style)) return nullptr;
  dom::Element* e = &element;
  std::shared_ptr<const ComputedStyle> eStyle = style;
  for (size_t depth = 0; depth < 100000; ++depth) {
    if (outOfFlowOrFloat(*eStyle) || isAtomicInlineDisplay(eStyle->display()) || eStyle->isInlineLevel()) return nullptr;
    dom::Element* parent = dom::FlatTreeTraversal::parentElement(*e);
    if (!parent) return nullptr;
    std::shared_ptr<const ComputedStyle> parentStyle = ensureComputedStyle(*parent);
    if (!parentStyle || !isBlockContainerDisplay(parentStyle->display())) return nullptr;
    if (const auto& before = parent->pseudoElementStyle(dom::PseudoKey(dom::PseudoId::Before));
        before && !outOfFlowOrFloat(*before)) {
      return nullptr;
    }
    for (dom::Node* c = dom::FlatTreeTraversal::firstChild(*parent); c != e; c = dom::FlatTreeTraversal::nextSibling(*c)) {
      if (!c) return nullptr;
      if (c->isTextNode()) {
        if (!isWhitespaceOnly(*c)) return nullptr;
        continue;
      }
      if (!c->isElementNode()) continue;
      std::shared_ptr<const ComputedStyle> s = ensureComputedStyle(static_cast<dom::Element&>(*c));
      if (!s || s->isDisplayNone() || outOfFlowOrFloat(*s)) continue;
      return nullptr;  // a box (display: contents conservatively included) precedes e
    }
    if (auto inherited = resolver_->resolvePseudoStyle(*parent, key, *style, *parentStyle, ctx, true)) return inherited;
    e = parent;
    eStyle = parentStyle;
  }
  return nullptr;
}

// The style layout gives the ::first-letter of a block container (CSS Pseudo 4 section 2.4: it inherits from ::first-line
// when one applies); null when no rule targets it. Most documents have no ::first-letter rule, and only that check runs.
std::shared_ptr<const ComputedStyle> StyleEngine::firstLetterStyle(dom::Element& element) {
  const std::shared_ptr<const ComputedStyle>& style = element.computedStyle();
  if (!style || !isBlockContainerDisplay(style->display())) return nullptr;
  const auto pseudo = css::PseudoElement::FirstLetter;
  const RuleSet* doc = authorRules(document_);
  const RuleSet* scope = authorRules(element.treeScope());
  if ((!doc || !doc->pseudoElementRules(pseudo)) && (!scope || !scope->pseudoElementRules(pseudo)) &&
      !userAgentRules().pseudoElementRules(pseudo))
    return nullptr;
  StyleRecalcContext ctx;
  const dom::PseudoKey key(dom::PseudoId::FirstLetter);
  if (!resolver_->resolvePseudoStyle(element, key, *style, *style, ctx, true)) return nullptr;
  if (std::shared_ptr<const ComputedStyle> firstLine = firstLineStyle(element, style)) {
    if (auto letter = resolver_->resolvePseudoStyle(element, key, *firstLine, *style, ctx, true)) return letter;
  }
  return resolver_->resolvePseudoStyle(element, key, *style, *style, ctx, false);
}

// Nested pseudos (::after::marker) inherit from the outer pseudo-element; the others from the originating element.
std::shared_ptr<const ComputedStyle> StyleEngine::parentStyleForPseudo(
    dom::Element& element, const dom::PseudoKey& key, const std::shared_ptr<const ComputedStyle>& elementStyle) {
  if (key.parent && !key.parent->isNone()) {
    std::shared_ptr<const ComputedStyle> outer = ensureComputedStyle(element, *key.parent);
    return outer ? outer : elementStyle;
  }
  return elementStyle;
}

// CSS Pseudo 4 §3.5 highlight inheritance as Chrome 156 ships it (tests/probes/style-cascade semantics): an element
// whose highlight pseudo has matching author or user rules cascades them over the highlight style of its nearest
// ancestor that has one (else over its own style); an element without such rules uses that ancestor's highlight
// style as it is (non-inherited properties included); with none in the chain, the style (UA rules included)
// inherits from the originating element.
// Resolved top-down in one pass; unstyled (display:none) ancestors are resolved on the way.
std::shared_ptr<const ComputedStyle> StyleEngine::highlightStyle(dom::Element& element, const dom::PseudoKey& key,
                                                                 const std::shared_ptr<const ComputedStyle>& style) {
  std::vector<dom::Element*> chain{&element};
  for (dom::Element* p = dom::FlatTreeTraversal::parentElement(element); p && chain.size() < 100000;
       p = dom::FlatTreeTraversal::parentElement(*p)) {
    chain.push_back(p);
  }
  const dom::PseudoKey own(key.id, key.argument);
  std::shared_ptr<const ComputedStyle> highlight, previous;
  StyleRecalcContext ctx;
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    dom::Element& a = **it;
    std::shared_ptr<const ComputedStyle> aStyle = &a == &element ? style : a.computedStyle();
    if (!aStyle) aStyle = resolver_->resolveStyle(a, ctx, previous.get(), previous.get());
    previous = aStyle;
    // Only author and user rules start a highlight style (Blink HasNonUaHighlightPseudoStyles): the UA sheet's
    // ::spelling-error / ::grammar-error rules match every element.
    if (auto withRules =
            resolver_->resolvePseudoStyle(a, own, highlight ? *highlight : *aStyle, *aStyle, ctx, true, true)) {
      highlight = std::move(withRules);
    }
  }
  if (highlight) return highlight;
  return resolver_->resolvePseudoStyle(element, own, *style, *style, ctx, false);
}

std::shared_ptr<const ComputedStyle> StyleEngine::resolvePseudoStyle(dom::Element& element, const dom::PseudoKey& key,
                                                                     const ComputedStyle& parentStyle) {
  StyleRecalcContext ctx;
  const ComputedStyle* originating = element.computedStyle() ? element.computedStyle().get() : &parentStyle;
  if (isHighlightPseudo(key.id) && element.computedStyle()) {
    std::shared_ptr<const ComputedStyle> highlight = highlightStyle(element, key, element.computedStyle());
    return highlight;
  }
  std::shared_ptr<const ComputedStyle> parent;
  if (key.parent && !key.parent->isNone()) parent = parentStyleForPseudo(element, key, element.computedStyle());
  return resolver_->resolvePseudoStyle(element, key, parent ? *parent : parentStyle, *originating, ctx, true);
}

// CSS Anchor Positioning 1 §5: the style of one @position-try attempt.
std::shared_ptr<const ComputedStyle> StyleEngine::styleForPositionTry(dom::Element& element,
                                                                      const css::CSSPositionTryRule* rule,
                                                                      TryTactics tactics) {
  dom::Element* parent = dom::FlatTreeTraversal::parentElement(element);
  std::shared_ptr<const ComputedStyle> parentStyle = parent ? ensureComputedStyle(*parent) : nullptr;
  if (!rule && tactics == TryTactics{}) {
    return element.computedStyle() ? element.computedStyle() : ensureComputedStyle(element);
  }
  return resolver_->styleForPositionTry(element, rule, tactics, parentStyle.get(), parentStyle.get());
}

const ContainerSize* StyleEngine::containerSize(const dom::Element& e) const {
  auto it = containerSizes_.find(&e);
  return it == containerSizes_.end() ? nullptr : &it->second;
}

// style.md §9: layout reports a size container's size; the container's flat subtree is restyled with it and the
// resulting changes are returned for the layout tree builder (interleaving is layout's).
std::vector<StyleRecalcChange> StyleEngine::recalcStyleForContainer(dom::Element& container, const ContainerSize& size) {
  auto it = containerSizes_.find(&container);
  if (it != containerSizes_.end() && it->second == size) return {};
  containerSizes_[&container] = size;
  std::shared_ptr<const ComputedStyle> style = container.computedStyle();
  if (!style || style->isDisplayNone()) return {};
  std::vector<StyleRecalcChange> saved = std::move(recalcChanges_);
  recalcChanges_.clear();
  const bool wasInRecalc = inRecalc_;
  inRecalc_ = true;
  resolver_->cache().clear();
  ScopeActivationSession session(resolver_->scopeActivations());
  const ComputedStyle* childLayoutParent = style.get();
  for (dom::Node* child = dom::FlatTreeTraversal::firstChild(container); child;
       child = dom::FlatTreeTraversal::nextSibling(*child)) {
    if (child->isElementNode()) {
      recalcElement(static_cast<dom::Element&>(*child), style.get(), childLayoutParent, RecalcFlags{true, true});
    }
  }
  inRecalc_ = wasInRecalc;
  std::vector<StyleRecalcChange> changes = std::move(recalcChanges_);
  recalcChanges_ = std::move(saved);
  return changes;
}

css::StyleSheetList& StyleEngine::styleSheetsFor(dom::TreeScope& scope) {
  ScopedStyle& data = scopedStyle(scope);
  if (sheetsDirty_ || document_.styleSheetsDirty()) data.collection->update(media_);
  return data.collection->styleSheetList();
}

FontFaceSet& StyleEngine::fontFaceSet() {
  if (!fontFaceSet_) fontFaceSet_ = makeRef<FontFaceSet>(document_);
  return *fontFaceSet_;
}

AnimationEngine& StyleEngine::animations() {
  if (!animations_) animations_ = std::make_unique<AnimationEngine>(*this);
  return *animations_;
}

// CSS Style Attributes §3 / CSSOM §6.6.1: the style attribute's declarations live in css::InlineStyle on the
// element (CSSOM writes go there directly); an attribute set by the parser is parsed on first use.
const css::CSSPropertyValueSet* StyleEngine::inlineStyle(const dom::Element& element) {
  const AtomicString& text = element.getAttribute(dom::QualifiedName::attribute("style"));
  css::InlineStyle* inlineStyle = css::InlineStyle::from(element);
  auto& mutableElement = const_cast<dom::Element&>(element);
  if (!inlineStyle) {
    if (text.isNull()) return nullptr;
    inlineStyle = &css::InlineStyle::ensure(mutableElement);
    inlineStyle->attributeChanged(mutableElement, text.string());
  } else if (!inlineStyle->properties().size() && !text.isNull() && !text.isEmpty()) {
    // An InlineStyle created by CSSOM before the attribute was ever parsed is empty: parse the attribute now.
    inlineStyle->attributeChanged(mutableElement, text.string());
  }
  const css::CSSPropertyValueSet& set = inlineStyle->properties();
  return set.size() ? &set : nullptr;
}

namespace {

bool sameDeclarations(const css::CSSPropertyValueSet& a, const css::CSSPropertyValueSet& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const css::CSSPropertyValue& x = a.at(i);
    const css::CSSPropertyValue& y = b.at(i);
    if (x.id != y.id || x.important != y.important || x.implicit != y.implicit || !(x.customName == y.customName))
      return false;
    if (x.value != y.value && (!x.value || !y.value || !x.value->equals(*y.value))) return false;
  }
  return true;
}

}  // namespace

// The element keeps one hints block while its hints stay the same, so its matched declarations (and the matched
// properties cache key) do not change from one restyle to the next.
RefPtr<css::CSSPropertyValueSet> StyleEngine::presentationalHints(const dom::Element& element) {
  RefPtr<css::CSSPropertyValueSet> hints = collectHints(element);
  if (!hints) {
    hintsMemo_.erase(&element);
    return hints;
  }
  RefPtr<css::CSSPropertyValueSet>& memo = hintsMemo_[&element];
  if (memo && sameDeclarations(*memo, *hints)) return memo;
  memo = hints;
  return hints;
}

RefPtr<css::CSSPropertyValueSet> StyleEngine::collectHints(const dom::Element& element) {
  RefPtr<css::CSSPropertyValueSet> hints = collectPresentationalHints(element);
  // HTML §15.3.3 / §3.2.6.2 and Blink's MapLanguageAttributeToLocale: the lang attribute is the element's -webkit-locale, which
  // reaches FontDescription::locale (locl shaping, CJK fallback). An empty value is "auto" (no language).
  // Blink also maps SVG's xml:lang (read before lang) the same way.
  const bool svg = element.namespaceURI() == ns_names::kSVG;   // not isSVGElement(): a build without the SVG module has none
  if (!element.isHTMLElement() && !svg) return hints;
  const AtomicString* langPtr = &element.getAttribute(dom::QualifiedName::attribute("lang"));
  if (svg) {
    const AtomicString& xmlLang = element.getAttributeNS(ns_names::kXML, AtomicString("lang"));
    if (!xmlLang.isNull()) langPtr = &xmlLang;
  }
  const AtomicString& lang = *langPtr;
  if (lang.isNull()) return hints;
  if (!hints) hints = css::CSSPropertyValueSet::create(css::ParserMode::PresentationAttribute);
  css::ParserContext ctx;
  ctx.mode = css::ParserMode::PresentationAttribute;
  std::u16string quoted(1, u'"');
  for (char16_t c : lang.string().view()) {
    if (c == u'"' || c == u'\\') quoted += u'\\';
    quoted += c < 0x20 ? u' ' : c;
  }
  quoted += u'"';
  hints->setFromString(css::PropertyId::WebkitLocale, AtomicString(), lang.isEmpty() ? std::u16string_view(u"auto") : std::u16string_view(quoted), false, ctx);
  return hints;
}

// --- dom::RenderingHost -----------------------------------------------------------------------------------------

void StyleEngine::markSheetsDirtyIfStyleElement(const dom::Node& node) {
  if (isStyleElement(node)) {
    sheetsDirty_ = true;
    return;
  }
  if (!node.isElementNode() && !node.isShadowRoot() && node.nodeType() != dom::NodeType::DocumentFragment) return;
  for (const dom::Node* n = dom::ShadowIncludingTraversal::next(node, &node); n;
       n = dom::ShadowIncludingTraversal::next(*n, &node)) {
    if (isStyleElement(*n) || n->isShadowRoot()) {
      sheetsDirty_ = true;
      return;
    }
  }
}

// Without an invalidation handler: sibling combinators and structural pseudo-classes can reach the parent's other
// children, so the parent's subtree is restyled (a superset of any invalidation set).
void StyleEngine::invalidateForSelectorChange(dom::Element& element) {
  dom::Element* parent = element.parentElement();
  (parent ? *parent : element).setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void StyleEngine::nodeWillBeDestroyed(dom::Node& node) {
  if (node.isElementNode()) {
    containerSizes_.erase(static_cast<const dom::Element*>(&node));
    hintsMemo_.erase(static_cast<const dom::Element*>(&node));
    fontRefresh_.erase(static_cast<const dom::Element*>(&node));
  }
}

void StyleEngine::nodeWillBeRemoved(dom::Node& child) {
  if (gInvalidationHandler) gInvalidationHandler->nodeWillBeRemoved(*this, child);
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
  if (change.type == dom::ChildChange::Type::TextChanged) {
    // Selectors 4 :empty (a text node becoming empty or not), :has(:empty) and dir=auto (HTML section 3.2.6.4) read the
    // text data; nothing else of the tree moved.
    if (gInvalidationHandler) gInvalidationHandler->childrenChanged(*this, parent, change);
    return;
  }
  if (change.changed && change.changed->isElementNode()) {
    static_cast<dom::Element*>(change.changed)->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  }
  if (gInvalidationHandler && gInvalidationHandler->childrenChanged(*this, parent, change)) return;
  // :empty, :first/last-child, :nth-*, + and ~ (Blink CheckForChildrenAdjacentRuleChanges): restyle the siblings.
  if (parent.isElementNode()) static_cast<dom::Element&>(parent).setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void StyleEngine::styleInvalidated(dom::Node&, dom::StyleChangeType) {}

void StyleEngine::attributeChanged(dom::Element& element, const dom::QualifiedName& name) {
  if (name.namespaceURI().isNull()) {
    const AtomicString& local = name.localName();
    if (local == "style") {
      // CSSOM §6.6.1: the declarations were re-parsed by dom's inline style hook (css/om), unless CSSOM itself wrote the
      // attribute.
      element.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
      // `[style] .x`, `[style] + .y` and `:has([style])` select on the attribute's presence, so the selector invalidation
      // sees the change like any other attribute.
      if (gInvalidationHandler) gInvalidationHandler->attributeChanged(*this, element, name);
      return;
    }
    if (isStyleElement(element) && (local == "media" || local == "type" || local == "title")) sheetsDirty_ = true;
  }
  // Presentational hints and attr() read attributes directly.
  if (element.isPresentationAttribute(name) ||
      (element.computedStyle() && element.computedStyle()->dependsOnAttributes())) {
    element.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
  if (gInvalidationHandler && gInvalidationHandler->attributeChanged(*this, element, name)) return;
  invalidateForSelectorChange(element);
}

void StyleEngine::classAttributeChanged(dom::Element& element, const std::vector<AtomicString>& oldClasses,
                                        const std::vector<AtomicString>& newClasses) {
  if (gInvalidationHandler && gInvalidationHandler->classChanged(*this, element, oldClasses, newClasses)) return;
  invalidateForSelectorChange(element);
}

void StyleEngine::idChanged(dom::Element& element, const AtomicString& oldId, const AtomicString& newId) {
  if (gInvalidationHandler && gInvalidationHandler->idChanged(*this, element, oldId, newId)) return;
  invalidateForSelectorChange(element);
}

void StyleEngine::pseudoStateChanged(dom::Element& element, dom::PseudoState state) {
  if (gInvalidationHandler && gInvalidationHandler->pseudoStateChanged(*this, element, state)) return;
  invalidateForSelectorChange(element);
}

void StyleEngine::textChanged(dom::CharacterData& node) {
  if (dom::Node* parent = node.parentNode(); parent && isStyleElement(*parent)) sheetsDirty_ = true;
}

void StyleEngine::styleSheetsChanged(dom::Document&) { sheetsDirty_ = true; }

}  // namespace web::style

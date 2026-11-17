// RuleSet indexing (docs/design/style.md §4): nesting expansion (CSS Nesting 1 §3), cascade layers (CSS Cascade 5
// §6.4), @scope (CSS Cascade 6 §2), @container (CSS Conditional 5 §6), @starting-style (CSS Transitions 2 §2),
// conditional rules (CSS Conditional 3 §2, Media Queries 5) and @import conditions (CSS Cascade 5 §2.1).
// Created by w0-style; owned by style-cascade.
#include "style/rule_set.h"

#include <algorithm>
#include <unordered_set>
#include <optional>

#include "css/conditional/supports.h"
#include "style/invalidation/rule_features.h"
#include "style/selector/selector_filter.h"

namespace web::style {

namespace {

using css::Combinator;
using css::PseudoClass;
using css::PseudoElement;
using css::SelectorMatch;
using css::SimpleSelector;

constexpr int kMaxRuleDepth = 64;      // nesting of group rules, style rules and imports indexed
constexpr uint32_t kMaxLayers = 0xFFF0;  // layer orders are 16 bits (kUnlayered = 0xFFFE)

bool listHasScopeOrNesting(const css::SelectorList& list);

bool simpleHasScopeOrNesting(const SimpleSelector& s) {
  if (s.match == SelectorMatch::Nesting) return true;
  if (s.match == SelectorMatch::PseudoClass && s.pseudoClass == PseudoClass::Scope) return true;
  if (s.argument && listHasScopeOrNesting(*s.argument)) return true;
  if (s.nth && s.nth->of && listHasScopeOrNesting(*s.nth->of)) return true;
  return false;
}

bool listHasScopeOrNesting(const css::SelectorList& list) {
  for (const SimpleSelector& s : list.simples()) {
    if (simpleHasScopeOrNesting(s)) return true;
  }
  return false;
}

// CSS Nesting 1 §3.1: `&` stands for :is(<the parent rule's selector list>) (and contributes its specificity, §5).
SimpleSelector expandSimple(const SimpleSelector& s, const css::SelectorList* parent) {
  SimpleSelector out = s;
  if (s.match == SelectorMatch::Nesting) {
    if (!parent) return out;  // a top-level & is :scope (§3.1), which the checker matches
    out.match = SelectorMatch::PseudoClass;
    out.pseudoClass = PseudoClass::Is;
    out.argument = RefPtr<const css::SelectorList>(parent);
    return out;
  }
  if (s.argument && s.argument->hasNesting()) out.argument = expandNestingSelectors(*s.argument, parent);
  if (s.nth && s.nth->of && s.nth->of->hasNesting()) {
    auto nth = std::make_shared<css::NthData>(*s.nth);
    nth->of = expandNestingSelectors(*s.nth->of, parent);
    out.nth = std::move(nth);
  }
  return out;
}

// Rebuilds a list from per-complex simple sequences (right-to-left, as SelectorList stores them).
RefPtr<const css::SelectorList> buildList(std::vector<std::vector<SimpleSelector>> complexes) {
  std::vector<SimpleSelector> simples;
  std::vector<uint32_t> starts;
  for (auto& c : complexes) {
    if (c.empty()) continue;
    starts.push_back(static_cast<uint32_t>(simples.size()));
    for (size_t i = 0; i < c.size(); ++i) {
      c[i].isLastInComplex = i + 1 == c.size();
      simples.push_back(std::move(c[i]));
    }
  }
  return css::SelectorList::create(std::move(simples), std::move(starts));
}

std::vector<SimpleSelector> copyComplex(const css::ComplexSelectorView& v) {
  return std::vector<SimpleSelector>(v.rightmost, v.rightmost + v.length);
}

// `:where(:scope)`: the scoping root without specificity.
SimpleSelector whereScope() {
  SimpleSelector scope;
  scope.match = SelectorMatch::PseudoClass;
  scope.pseudoClass = PseudoClass::Scope;
  SimpleSelector where;
  where.match = SelectorMatch::PseudoClass;
  where.pseudoClass = PseudoClass::Where;
  where.argument = buildList({{scope}});
  return where;
}

// CSS Cascade 6 §2.5: a selector in a scoped style rule without `&` or :scope matches only descendants of the
// scoping root, as if written `:scope <selector>`; the implicit :scope adds no specificity, also not through `&` in
// rules nested in it (Chrome), so it is `:where(:scope)`.
std::vector<SimpleSelector> withImplicitScope(const css::ComplexSelectorView& v) {
  std::vector<SimpleSelector> c = copyComplex(v);
  if (c.empty()) return c;
  c.back().isLastInComplex = false;
  c.back().relation = Combinator::Descendant;
  c.push_back(whereScope());
  c.back().isLastInComplex = true;
  return c;
}

// `list` with the implicit :scope ancestor on every complex selector that has neither `&` nor :scope; null when
// none needs it.
RefPtr<const css::SelectorList> withImplicitScopes(const css::SelectorList& list) {
  std::vector<std::vector<SimpleSelector>> complexes;
  bool changed = false;
  for (size_t i = 0; i < list.size(); ++i) {
    css::ComplexSelectorView v = list.at(i);
    const bool relative = !selectorContainsScopeOrNesting(v);
    complexes.push_back(relative ? withImplicitScope(v) : copyComplex(v));
    changed |= relative;
  }
  return changed ? buildList(std::move(complexes)) : nullptr;
}

// Below a style rule the css parser makes every selector without `&` relative to that rule (`& <selector>`, CSS
// Nesting 1 §3.1), also inside a nested @scope's body and in its <scope-end>, where Chrome makes it relative to the
// scoping root (CSS Cascade 6 §2.5) instead. An unexpanded `&` matches like :scope, so `& .x` already means
// `:scope .x`; only a selector that has its own :scope must lose the prefix (`& :scope` would never match). Null
// when nothing changes. (A written `& ... :scope`, which never matches in Chrome, is indistinguishable and matches.)
RefPtr<const css::SelectorList> withoutParserNesting(const css::SelectorList& list) {
  std::vector<std::vector<SimpleSelector>> complexes;
  bool changed = false;
  for (size_t i = 0; i < list.size(); ++i) {
    std::vector<SimpleSelector> c = copyComplex(list.at(i));
    bool strip = c.size() >= 2 && c.back().match == SelectorMatch::Nesting &&
                 c[c.size() - 2].relation == Combinator::Descendant;
    bool hasScope = false;
    for (size_t k = 0; strip && k + 1 < c.size(); ++k) hasScope |= simpleHasScopeOrNesting(c[k]);
    if (strip && hasScope) {
      c.pop_back();
      c.back().relation = Combinator::SubSelector;
      changed = true;
    }
    complexes.push_back(std::move(c));
  }
  return changed ? buildList(std::move(complexes)) : nullptr;
}

// Declarations directly in a @scope body apply to the scoping root as `:where(:scope)` (Chrome).
RefPtr<const css::SelectorList> whereScopeList() { return buildList({{whereScope()}}); }

// The pseudo-element styles (dom::PseudoId) that the css parser treats as shadow-crossing: their rules are also
// matched as one compound on the originating element when the pseudo style itself is resolved.
std::optional<PseudoElement> elementBackedPseudo(PseudoElement p) {
  switch (p) {
    case PseudoElement::Placeholder: case PseudoElement::WebkitInputPlaceholder: return PseudoElement::Placeholder;
    case PseudoElement::FileSelectorButton: case PseudoElement::WebkitFileUploadButton:
      return PseudoElement::FileSelectorButton;
    case PseudoElement::DetailsContent: return PseudoElement::DetailsContent;
    default: return std::nullopt;
  }
}

// Subject-compound analysis (Blink RuleSet::FindBestRuleSetAndAdd): the most selective simple selector decides the
// bucket. A shadow-crossing pseudo-element splits the compound (Combinator::ShadowPseudo, css.md §4), so it is the
// whole subject compound.
struct SubjectInfo {
  bool nestedHost = false;  // :host* inside :is()/:where()/:not() of the subject compound (also from `&` under :host)
  bool part = false, slotted = false;  // ::part() / ::slotted() somewhere in the subject compound (`::part(x)::before`)
  const AtomicString* id = nullptr;
  const AtomicString* cls = nullptr;
  const AtomicString* attr = nullptr;
  const AtomicString* tag = nullptr;
  std::optional<PseudoElement> pseudo;
  bool root = false;  // :root in the subject compound: only the document element matches
  bool host = false;
  bool shadowPseudoRelation = false;  // the subject compound is joined to the rest by ShadowPseudo
  uint32_t compoundLength = 0;
};

// Whether the subject compound of a selector of `list` can match the shadow host through :host, :host() or
// :host-context(), looking through :is(), :where(), :not() (CSS Scoping 1 section 3.2.1, as the matcher allows it
// through allowedOnSheetHost). A SelectorList reachable twice (nesting expands `&` to the same parent list in every
// selector) is read once: `seen` holds the lists already examined.
bool listHasHost(const css::SelectorList& list, std::unordered_set<const css::SelectorList*>& seen, int depth) {
  if (depth > 32 || !seen.insert(&list).second) return false;
  for (size_t i = 0; i < list.size(); ++i) {
    css::ComplexSelectorView v = list.at(i);
    for (uint32_t k = 0; k < v.length; ++k) {
      const SimpleSelector& s = v.rightmost[k];
      if (s.match == SelectorMatch::PseudoClass) {
        switch (s.pseudoClass) {
          case PseudoClass::Host: case PseudoClass::HostFunction: case PseudoClass::HostContext: return true;
          case PseudoClass::Is: case PseudoClass::Where: case PseudoClass::WebkitAny: case PseudoClass::Not:
            if (s.argument && listHasHost(*s.argument, seen, depth + 1)) return true;
            break;
          default: break;
        }
      }
      if (s.isLastInComplex || s.relation != Combinator::SubSelector) break;
    }
  }
  return false;
}

// The id, class, attribute or tag a one-compound selector requires, for `:is(.a)` / `:where(.a)` (nesting writes
// `&:hover` under `.a` as `:is(.a):hover`): the argument must match the subject itself.
void keysOfSingleCompound(const css::SelectorList& list, SubjectInfo& info, int depth) {
  if (list.size() != 1 || depth > 8) return;
  css::ComplexSelectorView v = list.at(0);
  for (uint32_t k = 0; k < v.length; ++k) {
    if (!v.rightmost[k].isLastInComplex && v.rightmost[k].relation != Combinator::SubSelector) return;
  }
  for (uint32_t k = 0; k < v.length; ++k) {
    const SimpleSelector& s = v.rightmost[k];
    switch (s.match) {
      case SelectorMatch::Id: if (!info.id) info.id = &s.value; break;
      case SelectorMatch::Class: if (!info.cls) info.cls = &s.value; break;
      case SelectorMatch::Tag:
        if (!info.tag && !s.lowerName.isNull() && !(s.lowerName == "*")) info.tag = &s.lowerName;
        break;
      case SelectorMatch::AttributeExists: case SelectorMatch::AttributeEquals: case SelectorMatch::AttributeIncludes:
      case SelectorMatch::AttributeDashMatch: case SelectorMatch::AttributePrefix: case SelectorMatch::AttributeSuffix:
      case SelectorMatch::AttributeSubstring:
        if (!info.attr && !s.lowerName.isNull()) info.attr = &s.lowerName;
        break;
      case SelectorMatch::PseudoClass:
        if (s.pseudoClass == PseudoClass::Root) info.root = true;
        else if ((s.pseudoClass == PseudoClass::Is || s.pseudoClass == PseudoClass::Where) && s.argument)
          keysOfSingleCompound(*s.argument, info, depth + 1);
        break;
      default: break;
    }
  }
}

// `nestedKeys`: also look inside :is()/:where() with one one-compound argument (not in quirks documents, whose id and
// class selectors compare case-insensitively while bucket keys are exact).
SubjectInfo analyzeSubject(const css::ComplexSelectorView& v, bool nestedKeys = false) {
  SubjectInfo info;
  SubjectInfo nested;
  std::unordered_set<const css::SelectorList*> seen;
  for (uint32_t k = 0; k < v.length; ++k) {
    const SimpleSelector& s = v.rightmost[k];
    switch (s.match) {
      case SelectorMatch::Id: info.id = &s.value; break;
      case SelectorMatch::Class: if (!info.cls) info.cls = &s.value; break;
      case SelectorMatch::Tag:
        if (!s.lowerName.isNull() && !(s.lowerName == "*")) info.tag = &s.lowerName;
        break;
      case SelectorMatch::PseudoElement:
        info.pseudo = s.pseudoElement;
        info.part |= s.pseudoElement == PseudoElement::Part;
        info.slotted |= s.pseudoElement == PseudoElement::Slotted;
        break;
      case SelectorMatch::PseudoClass:
        if (s.pseudoClass == PseudoClass::Root) info.root = true;
        if (nestedKeys && (s.pseudoClass == PseudoClass::Is || s.pseudoClass == PseudoClass::Where) && s.argument)
          keysOfSingleCompound(*s.argument, nested, 0);
        if (s.pseudoClass == PseudoClass::Host || s.pseudoClass == PseudoClass::HostFunction ||
            s.pseudoClass == PseudoClass::HostContext) {
          info.host = true;
        } else if ((s.pseudoClass == PseudoClass::Is || s.pseudoClass == PseudoClass::Where ||
                    s.pseudoClass == PseudoClass::WebkitAny || s.pseudoClass == PseudoClass::Not) &&
                   s.argument && listHasHost(*s.argument, seen, 0)) {
          info.nestedHost = true;
        }
        break;
      case SelectorMatch::AttributeExists: case SelectorMatch::AttributeEquals: case SelectorMatch::AttributeIncludes:
      case SelectorMatch::AttributeDashMatch: case SelectorMatch::AttributePrefix: case SelectorMatch::AttributeSuffix:
      case SelectorMatch::AttributeSubstring:
        if (!info.attr && !s.lowerName.isNull()) info.attr = &s.lowerName;
        break;
      default: break;
    }
    info.compoundLength = k + 1;
    if (s.isLastInComplex) break;
    if (s.relation != Combinator::SubSelector) {
      info.shadowPseudoRelation = s.relation == Combinator::ShadowPseudo;
      break;
    }
  }
  if (!info.id && !info.cls && !info.attr && !info.tag) {
    info.id = nested.id;
    info.cls = nested.cls;
    info.attr = nested.attr;
    info.tag = nested.tag;
  }
  info.root |= nested.root;
  return info;
}

}  // namespace

css::ComplexSelectorView RuleData::selector() const {
  return list ? list->at(selectorIndex) : rule->selectors().at(selectorIndex);
}

RefPtr<const css::SelectorList> expandNestingSelectors(const css::SelectorList& list, const css::SelectorList* parent) {
  std::vector<std::vector<SimpleSelector>> complexes;
  for (size_t i = 0; i < list.size(); ++i) {
    css::ComplexSelectorView v = list.at(i);
    std::vector<SimpleSelector> c;
    c.reserve(v.length);
    for (uint32_t k = 0; k < v.length; ++k) c.push_back(expandSimple(v.rightmost[k], parent));
    complexes.push_back(std::move(c));
  }
  return buildList(std::move(complexes));
}

bool selectorContainsScopeOrNesting(const css::ComplexSelectorView& v) {
  for (uint32_t k = 0; k < v.length; ++k) {
    if (simpleHasScopeOrNesting(v.rightmost[k])) return true;
  }
  return false;
}

// --- CascadeLayerMap (CSS Cascade 5 §6.4) ---------------------------------------------------------------------

uint32_t CascadeLayerMap::declare(uint32_t parent, const AtomicString& segment) {
  if (parent >= layers_.size()) parent = kRoot;
  for (uint32_t child : layers_[parent].children) {
    if (!layers_[child].name.isNull() && layers_[child].name == segment) return child;
  }
  if (layers_.size() >= kMaxLayers) return parent;  // out of 16-bit orders: fold into the parent layer
  const uint32_t id = static_cast<uint32_t>(layers_.size());
  layers_.push_back(Layer{segment, parent, {}, 0});
  layers_[parent].children.push_back(id);
  return id;
}

// §6.4.2 <layer-name>: dot-separated identifiers, each naming a sublayer of the previous one.
uint32_t CascadeLayerMap::declarePath(uint32_t parent, const AtomicString& dottedName) {
  if (dottedName.isNull() || dottedName.isEmpty()) return declareAnonymous(parent);
  uint32_t layer = parent;
  StringView name = dottedName.view();
  size_t start = 0;
  while (start <= name.size()) {
    size_t dot = start;
    // A backslash-escaped '.' is part of the identifier (the builder keeps names in their escaped CSSOM form).
    while (dot < name.size() && !(name[dot] == '.' && (dot == 0 || name[dot - 1] != '\\'))) ++dot;
    layer = declare(layer, AtomicString(name.substr(start, dot - start)));
    if (dot >= name.size()) break;
    start = dot + 1;
  }
  return layer;
}

// §6.4.2: each @layer block without a name is a new, unique anonymous layer.
uint32_t CascadeLayerMap::declareAnonymous(uint32_t parent) {
  if (parent >= layers_.size()) parent = kRoot;
  if (layers_.size() >= kMaxLayers) return parent;
  const uint32_t id = static_cast<uint32_t>(layers_.size());
  layers_.push_back(Layer{AtomicString(), parent, {}, 0});
  layers_[parent].children.push_back(id);
  return id;
}

// §6.4.3 layer ordering: a layer's sublayers precede the layer's own declarations, and layers are ordered by first
// declaration; unlayered declarations come last. Orders start at 1 (0 is reserved for presentational hints).
void CascadeLayerMap::finalize() {
  uint16_t next = 1;
  // Iterative post-order walk (layer trees can be deep).
  std::vector<std::pair<uint32_t, size_t>> stack{{kRoot, 0}};
  while (!stack.empty()) {
    auto& [layer, child] = stack.back();
    if (child < layers_[layer].children.size()) {
      uint32_t c = layers_[layer].children[child++];
      stack.push_back({c, 0});
      continue;
    }
    layers_[layer].order = layer == kRoot ? 0xFFFE : next++;
    stack.pop_back();
  }
}

uint16_t CascadeLayerMap::orderOf(uint32_t layer) const {
  if (layer == kRoot || layer >= layers_.size()) return 0xFFFE;
  return layers_[layer].order;
}

uint16_t CascadeLayerMap::orderFor(const AtomicString& fullLayerName) {
  uint32_t id = declarePath(kRoot, fullLayerName);
  if (!layers_[id].order) finalize();
  return orderOf(id);
}

String CascadeLayerMap::fullName(uint32_t layer) const {
  std::vector<String> parts;
  for (uint32_t l = layer; l != kRoot && l < layers_.size(); l = layers_[l].parent) {
    parts.push_back(layers_[l].name.isNull() ? String("") : layers_[l].name.string());
  }
  StringBuilder b;
  for (size_t i = parts.size(); i-- > 0;) {
    b.append(parts[i]);
    if (i) b.append(u'.');
  }
  return b.releaseString();
}

// --- RuleSet ----------------------------------------------------------------------------------------------------

struct RuleSet::Context {
  const css::MediaEnvironment* env = nullptr;
  CascadeLayerMap* layers = nullptr;
  uint32_t layer = CascadeLayerMap::kRoot;
  uint16_t scope = 0;
  uint16_t container = 0;
  bool startingStyle = false;
  const css::SelectorList* parentSelectors = nullptr;  // expanded selectors of the enclosing style rule
  const css::CSSStyleRule* parentRule = nullptr;
  const dom::Node* ownerNode = nullptr;
  int depth = 0;
  bool belowStyleRule = false;  // some style rule encloses this one (the parser made the selectors nested)
};

RuleSet::RuleSet() : features_(std::make_unique<RuleFeatureSet>()) {}
RuleSet::~RuleSet() = default;

const RuleFeatureSet& RuleSet::features() const { return *features_; }

void RuleSet::addSheet(const css::CSSStyleSheet& sheet, const css::MediaEnvironment& env, CascadeLayerMap& layers,
                       uint16_t treeOrder, SheetInvalidation* record) {
  (void)treeOrder;  // sheets are added in tree order; positions keep increasing across them (Cascade 5 §6.1)
  Context ctx;
  ctx.env = &env;
  ctx.layers = &layers;
  ctx.ownerNode = sheet.ownerNode();
  record_ = record;
  addRules(sheet.rules(), ctx);
  record_ = nullptr;
}

void RuleSet::appendSheet(const css::CSSStyleSheet& sheet, const css::MediaEnvironment& env, CascadeLayerMap& layers,
                          SheetInvalidation* record) {
  appending_ = true;
  addSheet(sheet, env, layers, 0, record);
  appending_ = false;
}

namespace {

bool rulesDeclareLayers(const std::vector<RefPtr<css::CSSRule>>& rules, int depth) {
  using T = css::CSSRule::Type;
  if (depth > kMaxRuleDepth) return false;
  for (const auto& r : rules) {
    if (!r) continue;
    switch (r->type()) {
      case T::LayerBlock: case T::LayerStatement: return true;
      case T::Import: {
        const auto& import = static_cast<const css::CSSImportRule&>(*r);
        if (import.layerName()) return true;
        if (import.styleSheet() && rulesDeclareLayers(import.styleSheet()->rules(), depth + 1)) return true;
        break;
      }
      case T::Media: case T::Supports: case T::Container: case T::Scope: case T::StartingStyle:
        if (rulesDeclareLayers(static_cast<const css::CSSGroupingRule&>(*r).childRules(), depth + 1)) return true;
        break;
      case T::Style:
        if (rulesDeclareLayers(static_cast<const css::CSSStyleRule&>(*r).childRules(), depth + 1)) return true;
        break;
      default: break;
    }
  }
  return false;
}

}  // namespace

bool RuleSet::declaresLayers(const css::CSSStyleSheet& sheet) { return rulesDeclareLayers(sheet.rules(), 0); }

void RuleSet::addRules(const std::vector<RefPtr<css::CSSRule>>& rules, const Context& ctx) {
  if (ctx.depth > kMaxRuleDepth) return;  // css caps block nesting at 256; deeper rules are not indexed
  for (const auto& r : rules) {
    if (r) addRule(*r, ctx);
  }
}

void RuleSet::addRule(const css::CSSRule& r, const Context& ctx) {
  using T = css::CSSRule::Type;
  Context inner = ctx;
  ++inner.depth;
  switch (r.type()) {
    case T::Style:
      addStyleRule(static_cast<const css::CSSStyleRule&>(r), ctx);
      return;
    case T::NestedDeclarations:
      // CSS Nesting 1 §3.3: declarations after nested rules (or inside a nested group rule) apply with the enclosing
      // style rule's selectors and specificity, in their own position; directly in a @scope body, to the scoping
      // root as :where(:scope) (Cascade 6 §2.5).
      if (ctx.parentRule && ctx.parentSelectors) {
        addDeclarations(ctx.parentRule, *ctx.parentSelectors,
                        static_cast<const css::CSSNestedDeclarations&>(r).properties(), ctx, 0, false);
      } else if (ctx.scope) {
        if (!whereScope_) whereScope_ = whereScopeList();
        addDeclarations(nullptr, *whereScope_, static_cast<const css::CSSNestedDeclarations&>(r).properties(), ctx,
                        0, false);
      }
      return;
    case T::Media: {
      // Media Queries 5 §2: evaluated now; the flags say which environment inputs the result read.
      const auto& media = static_cast<const css::CSSMediaRule&>(r);
      css::MediaQueryResultFlags flags;
      bool matches = media.mediaQueries().evaluate(*ctx.env, &flags);
      mediaFlags_.viewport |= flags.viewport;
      mediaFlags_.device |= flags.device;
      mediaFlags_.preferences |= flags.preferences;
      if (matches) addRules(media.childRules(), inner);
      return;
    }
    case T::Supports:
      if (static_cast<const css::CSSSupportsRule&>(r).matches()) {
        addRules(static_cast<const css::CSSGroupingRule&>(r).childRules(), inner);
      }
      return;
    case T::Container: {
      // CSS Conditional 5 §6: the rules apply while the query holds for the nearest eligible container; nested
      // @container rules must all hold, so the whole chain is recorded.
      std::vector<const css::ContainerQuery*> chain;
      if (const auto* outer = containerChain(ctx.container)) chain = *outer;
      chain.push_back(&static_cast<const css::CSSContainerRule&>(r).query());
      containers_.push_back(std::move(chain));
      inner.container = static_cast<uint16_t>(std::min<size_t>(containers_.size(), 0xFFFF));
      addRules(static_cast<const css::CSSGroupingRule&>(r).childRules(), inner);
      return;
    }
    case T::LayerBlock: {
      const auto& layer = static_cast<const css::CSSLayerBlockRule&>(r);
      inner.layer = layer.name().isEmpty() ? ctx.layers->declareAnonymous(ctx.layer)
                                           : ctx.layers->declarePath(ctx.layer, layer.name());
      addRules(layer.childRules(), inner);
      return;
    }
    case T::LayerStatement:
      // Cascade 5 §6.4.2: `@layer a, b;` establishes the order of those layers without assigning styles.
      for (const AtomicString& name : static_cast<const css::CSSLayerStatementRule&>(r).nameList()) {
        ctx.layers->declarePath(ctx.layer, name);
      }
      return;
    case T::Scope: {
      // CSS Cascade 6 §2.5 / CSS Nesting 1 §3.5 as Chrome 156 resolves the prelude (tests/probes/style-cascade/
      // scope.html). Inside a style rule the parser made <scope-start> relative (`& .b`) and `&` is the style
      // rule's list, except when that style rule itself sits in a @scope: Chrome then resolves `&` (written or
      // implicit) to the enclosing scoping root, a deliberate parity deviation from the spec's style rule. Directly
      // inside another @scope, <scope-start> is relative to the enclosing root (an implicit :scope ancestor unless it
      // has `&` or :scope). <scope-end> is relative to the scope's own root the same way, with `&` naming that root.
      const auto& scopeRule = static_cast<const css::CSSScopeRule&>(r);
      auto scope = std::make_unique<StyleScope>();
      // Relative to the scoping root (or, directly in another @scope, to its root): the parser's nesting prefix
      // goes where the selector has its own :scope, then the implicit :scope ancestor is added where neither is.
      auto rootRelative = [&](const css::SelectorList& list) {
        RefPtr<const css::SelectorList> own = ctx.belowStyleRule ? withoutParserNesting(list) : nullptr;
        RefPtr<const css::SelectorList> relative = withImplicitScopes(own ? *own : list);
        return relative ? relative : own ? own : RefPtr<const css::SelectorList>(&list);
      };
      if (const css::SelectorList* start = scopeRule.start()) {
        if (ctx.parentSelectors && !ctx.scope && start->hasNesting()) {
          scope->start = expandNestingSelectors(*start, ctx.parentSelectors);
        } else if (ctx.scope && !ctx.parentSelectors) {
          scope->start = rootRelative(*start);
        } else {
          scope->start = RefPtr<const css::SelectorList>(start);
        }
        // Chrome 156 gives `&` directly in a scope body (= :scope) no specificity: `@scope (.h) { & .k {} }` loses
        // to a later `.h .k` (tests/probes/style-cascade/scope.html).
        scope->nestingSpecificity = 0;
      }
      if (const css::SelectorList* end = scopeRule.end()) scope->end = rootRelative(*end);
      scope->parent = this->scope(ctx.scope);
      scope->ownerNode = ctx.ownerNode;
      scopes_.push_back(std::move(scope));
      inner.scope = static_cast<uint16_t>(std::min<size_t>(scopes_.size(), 0xFFFF));
      // A nested style rule inside @scope is relative to the scope, not to the enclosing style rule (§2.5).
      inner.parentRule = nullptr;
      inner.parentSelectors = nullptr;
      addRules(scopeRule.childRules(), inner);
      return;
    }
    case T::StartingStyle:
      inner.startingStyle = true;
      addRules(static_cast<const css::CSSGroupingRule&>(r).childRules(), inner);
      return;
    case T::Import: {
      // CSS Cascade 5 §2.1: the imported sheet applies when its media and supports() conditions hold, inside its
      // layer (anonymous for a bare `layer`).
      const auto& import = static_cast<const css::CSSImportRule&>(r);
      const css::CSSStyleSheet* imported = import.styleSheet();
      if (!imported) return;
      css::MediaQueryResultFlags flags;
      bool matches = import.mediaQueries().evaluate(*ctx.env, &flags);
      mediaFlags_.viewport |= flags.viewport;
      mediaFlags_.device |= flags.device;
      mediaFlags_.preferences |= flags.preferences;
      if (!matches) return;
      if (!import.supportsText().isNull() && !css::supportsConditionText(import.supportsText().view())) return;
      if (auto layer = import.layerName()) {
        inner.layer = layer->isEmpty() ? ctx.layers->declareAnonymous(ctx.layer) : ctx.layers->declarePath(ctx.layer, *layer);
      }
      addRules(imported->rules(), inner);
      return;
    }
    case T::FontFace:
      fontFaceRules_.push_back(static_cast<const css::CSSFontFaceRule*>(&r));
      return;
    case T::Keyframes:
      if (record_) record_->keyframes.insert(static_cast<const css::CSSKeyframesRule&>(r).name());
      addNamed(keyframes_, static_cast<const css::CSSKeyframesRule&>(r).name(), r, ctx);
      return;
    case T::CounterStyle:
      if (record_) record_->everything = true;
      addNamed(counterStyles_, static_cast<const css::CSSCounterStyleRule&>(r).name(), r, ctx);
      return;
    case T::Property:
      propertyRules_.push_back(static_cast<const css::CSSPropertyRule*>(&r));
      addNamed(properties_, static_cast<const css::CSSPropertyRule&>(r).name(), r, ctx);
      return;
    case T::PositionTry:
      if (record_) record_->everything = true;
      addNamed(positionTries_, static_cast<const css::CSSPositionTryRule&>(r).name(), r, ctx);
      return;
    case T::Function:
      if (record_) record_->everything = true;
      addNamed(functions_, static_cast<const css::CSSFunctionRule&>(r).name(), r, ctx);
      return;
    case T::Page:
      if (record_) record_->everything = true;
      pageRules_.push_back(static_cast<const css::CSSPageRule*>(&r));
      pageLayerIds_.push_back(ctx.layer);
      if (appending_) pageLayers_.push_back(ctx.layers->orderOf(ctx.layer));
      return;
    case T::ViewTransition:
      if (record_) record_->everything = true;
      viewTransitionRules_.push_back(static_cast<const css::CSSViewTransitionRule*>(&r));
      return;
    case T::FontFeatureValues:
      if (record_) record_->everything = true;
      featureValues_.push_back(static_cast<const css::CSSFontFeatureValuesRule*>(&r));
      return;
    case T::FontPaletteValues:
      if (record_) record_->everything = true;
      paletteValues_.push_back(static_cast<const css::CSSFontPaletteValuesRule*>(&r));
      return;
    default:
      return;  // @namespace (applied at parse time), keyframe/margin/function-body rules (read by their owners)
  }
}

void RuleSet::addNamed(std::unordered_map<AtomicString, std::vector<NamedRule>>& map, const AtomicString& name,
                       const css::CSSRule& rule, const Context& ctx) {
  map[name].push_back(NamedRule{&rule, ctx.layer, appending_ ? ctx.layers->orderOf(ctx.layer) : uint16_t(0),
                                nextPosition_++});
}

const css::CSSRule* RuleSet::findNamed(const std::unordered_map<AtomicString, std::vector<NamedRule>>& map,
                                       const AtomicString& name) const {
  auto it = map.find(name);
  if (it == map.end() || it->second.empty()) return nullptr;
  const NamedRule* best = nullptr;
  for (const NamedRule& n : it->second) {
    if (!best || n.order > best->order || (n.order == best->order && n.position > best->position)) best = &n;
  }
  return best->rule;
}

const css::CSSKeyframesRule* RuleSet::keyframesRule(const AtomicString& name) const {
  return static_cast<const css::CSSKeyframesRule*>(findNamed(keyframes_, name));
}
const css::CSSCounterStyleRule* RuleSet::counterStyleRule(const AtomicString& name) const {
  return static_cast<const css::CSSCounterStyleRule*>(findNamed(counterStyles_, name));
}
const css::CSSPositionTryRule* RuleSet::positionTryRule(const AtomicString& name) const {
  return static_cast<const css::CSSPositionTryRule*>(findNamed(positionTries_, name));
}
const css::CSSFunctionRule* RuleSet::functionRule(const AtomicString& name) const {
  return static_cast<const css::CSSFunctionRule*>(findNamed(functions_, name));
}
const css::CSSPropertyRule* RuleSet::propertyRule(const AtomicString& name) const {
  return static_cast<const css::CSSPropertyRule*>(findNamed(properties_, name));
}

// CSS Nesting 1 §3: a style rule contributes its own declarations (before its nested rules, §3.3), then its nested
// rules and nested declarations in order. Nested selectors replace `&` with :is(parent); in a scoped style rule a
// selector without `&` or :scope gets the implicit :scope ancestor (Cascade 6 §2.5).
void RuleSet::addStyleRule(const css::CSSStyleRule& rule, const Context& ctx) {
  ++ruleCount_;
  const css::SelectorList* selectors = &rule.selectors();
  if (ctx.parentSelectors && selectors->hasNesting()) {
    ownedLists_.push_back(expandNestingSelectors(*selectors, ctx.parentSelectors));
    selectors = ownedLists_.back().get();
  }
  const StyleScope* scope = this->scope(ctx.scope);
  const bool scopedTopLevel = scope && !ctx.parentRule;
  if (scopedTopLevel && ctx.belowStyleRule) {
    if (RefPtr<const css::SelectorList> own = withoutParserNesting(*selectors)) {
      ownedLists_.push_back(std::move(own));
      selectors = ownedLists_.back().get();
    }
  }
  if (scopedTopLevel) {
    if (RefPtr<const css::SelectorList> relative = withImplicitScopes(*selectors)) {
      ownedLists_.push_back(std::move(relative));
      // Specificities come from the selectors as written (the implicit :scope adds none).
      const css::SelectorList* original = selectors;
      selectors = ownedLists_.back().get();
      if (rule.properties().size()) {
        Context own = ctx;
        own.parentSelectors = original;
        addDeclarations(&rule, *selectors, rule.properties(), own, scope->nestingSpecificity, true);
      }
      Context child = ctx;
      child.parentSelectors = selectors;
      child.parentRule = &rule;
      child.belowStyleRule = true;
      ++child.depth;
      for (const auto& c : rule.childRules()) {
        if (c) addRule(*c, child);
      }
      return;
    }
  }
  if (rule.properties().size()) addDeclarations(&rule, *selectors, rule.properties(), ctx, scopedTopLevel ? scope->nestingSpecificity : 0, false);
  Context child = ctx;
  child.parentSelectors = selectors;
  child.parentRule = &rule;
  child.belowStyleRule = true;
  ++child.depth;
  for (const auto& c : rule.childRules()) {
    if (c) addRule(*c, child);
  }
}

// One RuleData per complex selector of `list`. `implicitScope`: `ctx.parentSelectors` holds the selectors as
// written, whose specificities are used. `rule` is null for declarations directly in a @scope body.
void RuleSet::addDeclarations(const css::CSSStyleRule* rule, const css::SelectorList& list,
                              const css::CSSPropertyValueSet& properties, const Context& ctx,
                              uint32_t nestingSpecificity, bool implicitScope) {
  const css::SelectorList* specSource = implicitScope && ctx.parentSelectors ? ctx.parentSelectors : &list;
  for (size_t i = 0; i < list.size(); ++i) {
    RuleData data;
    data.rule = rule;
    data.list = rule && &list == &rule->selectors() ? nullptr : &list;
    data.selectorIndex = static_cast<uint32_t>(i);
    data.position = nextPosition_++;
    css::ComplexSelectorView spec = i < specSource->size() ? specSource->at(i) : list.at(i);
    data.specificity = nestingSpecificity ? css::computeSpecificity(spec.rightmost, spec.length, nestingSpecificity)
                                          : spec.specificity;
    // The layer id until finalize() (appendSheet: the order already, the layer map being final).
    data.layerOrder = appending_ ? ctx.layers->orderOf(ctx.layer) : static_cast<uint16_t>(ctx.layer);
    data.scopeIndex = ctx.scope;
    data.containerIndex = ctx.container;
    if (const auto* chain = containerChain(ctx.container)) data.container = chain->back();
    data.startingStyle = ctx.startingStyle;
    data.properties = &properties;
    addRuleData(data);
  }
}

// StyleSheetInvalidation: the key that must be on an element for the rule to match it (the bucket addRuleData picks).
void RuleSet::recordSubject(const css::ComplexSelectorView& view) {
  SubjectInfo s = analyzeSubject(view, nestedKeys_);
  if (s.slotted || s.part || s.host || s.nestedHost || (s.pseudo && css::isShadowCrossingPseudoElement(*s.pseudo))) {
    record_->everything = true;  // hosts, slotted and part elements, UA shadow trees: elements of other trees
  } else if (s.id) {
    record_->ids.insert(*s.id);
  } else if (s.cls) {
    record_->classes.insert(*s.cls);
  } else if (s.attr) {
    record_->attributes.insert(*s.attr);
  } else if (s.tag) {
    record_->tags.insert(*s.tag);
  } else {
    const bool root = s.root;
    // The nearest compound to the left with an id or class scopes the subjects: below its element for descendant and
    // child combinators, below its parent once a sibling combinator was crossed.
    bool siblings = false, scoped = false;
    for (uint32_t k = s.compoundLength; !root && !scoped && k > 0 && k < view.length;) {
      const Combinator relation = view.rightmost[k - 1].relation;
      if (relation == Combinator::NextSibling || relation == Combinator::SubsequentSibling) siblings = true;
      else if (relation != Combinator::Descendant && relation != Combinator::Child) break;
      uint32_t end = k;
      while (end < view.length && !view.rightmost[end].isLastInComplex && view.rightmost[end].relation == Combinator::SubSelector) ++end;
      for (uint32_t i = k; i <= end && i < view.length; ++i) {
        const SimpleSelector& simple = view.rightmost[i];
        if (simple.match == SelectorMatch::Id) {
          (siblings ? record_->parentSubtreeIds : record_->subtreeIds).insert(simple.value);
          scoped = true;
          break;
        }
        if (simple.match == SelectorMatch::Class) {
          (siblings ? record_->parentSubtreeClasses : record_->subtreeClasses).insert(simple.value);
          scoped = true;
          break;
        }
      }
      if (view.rightmost[end].isLastInComplex) break;
      k = end + 1;
    }
    if (scoped) return;
    if (root) record_->root = true;
    else record_->everything = true;
  }
}

void RuleSet::addRuleData(RuleData data) {
  css::ComplexSelectorView view = data.selector();
  features_->addSelector(view);
  if (record_ && !record_->everything) recordSubject(view);
  // The ancestor filter's keys (style.md §6): ids and classes too, unless the document compares them case-insensitively.
  SelectorFilter::collectHashes(view, data.descendantHashes, nestedKeys_);
  SubjectInfo s = analyzeSubject(view, nestedKeys_);
  if (s.slotted) return slotted_.push_back(data);
  if (s.part) return part_.push_back(data);
  if (s.pseudo && css::isShadowCrossingPseudoElement(*s.pseudo)) {
    shadowPseudo_.push_back(data);
    // The element-backed pseudo styles also match as `<originating compound>::pseudo` on the originating element.
    if (auto backed = elementBackedPseudo(*s.pseudo); backed && s.shadowPseudoRelation) {
      std::vector<SimpleSelector> c = copyComplex(view);
      for (uint32_t k = 0; k < s.compoundLength && k < c.size(); ++k) {
        if (c[k].match == SelectorMatch::PseudoElement) c[k].pseudoElement = *backed;
      }
      if (s.compoundLength && s.compoundLength <= c.size()) c[s.compoundLength - 1].relation = Combinator::SubSelector;
      ownedLists_.push_back(buildList({std::move(c)}));
      RuleData flat = data;
      flat.list = ownedLists_.back().get();
      flat.selectorIndex = 0;
      addPseudoRule(*backed, flat);
    }
    // Subject-compound pseudo-elements: a pseudo-element style request for p can only match a rule naming ::p there.
    const uint32_t index = static_cast<uint32_t>(shadowPseudo_.size() - 1);
    uint8_t seen[8];
    size_t seenCount = 0;
    for (uint32_t k = 0; k < s.compoundLength && k < view.length; ++k) {
      const SimpleSelector& simple = view.rightmost[k];
      if (simple.match != SelectorMatch::PseudoElement) continue;
      const uint8_t key = static_cast<uint8_t>(simple.pseudoElement);
      if (std::find(seen, seen + seenCount, key) != seen + seenCount) continue;
      if (seenCount < 8) seen[seenCount++] = key;
      shadowPseudoBy_[key].push_back(index);
    }
    return;
  }
  if (s.host) return host_.push_back(data);
  // `:is(:host, .x)`, `:not(:not(:host))` and `&` under `:host`: the rule can match the host as well as the ordinary
  // elements its other branches select, so it is indexed in the host bucket and in its regular one.
  if (s.nestedHost) host_.push_back(data);
  if (s.pseudo) return addPseudoRule(*s.pseudo, data);
  if (s.id) return id_[*s.id].push_back(data);
  if (s.cls) return class_[*s.cls].push_back(data);
  if (s.attr) return attr_[*s.attr].push_back(data);
  if (s.tag) return tag_[*s.tag].push_back(data);
  if (s.root) return root_.push_back(data);
  universal_.push_back(data);
}

void RuleSet::addPseudoRule(PseudoElement pseudo, const RuleData& data) {
  PseudoBucket& bucket = pseudo_[static_cast<uint8_t>(pseudo)];
  const uint32_t index = static_cast<uint32_t>(bucket.rules.size());
  bucket.rules.push_back(data);
  // The same choice as addRuleData's for element rules (id, class, attribute, tag, universal), except that in quirks
  // documents (not nestedKeys_) ids and classes match ASCII case-insensitively (Selectors 4 §6.6, as the checker
  // compares them), so they are no key: `.Foo::before` must reach <div class=foo>.
  SubjectInfo s = analyzeSubject(data.selector(), nestedKeys_);
  if (s.id && nestedKeys_) return bucket.index.id[*s.id].push_back(index);
  if (s.cls && nestedKeys_) return bucket.index.cls[*s.cls].push_back(index);
  if (s.attr) return bucket.index.attr[*s.attr].push_back(index);
  if (s.tag) return bucket.index.tag[*s.tag].push_back(index);
  if (s.root) return bucket.index.root.push_back(index);
  bucket.index.universal.push_back(index);
}

// Turns the layer ids recorded while indexing into cascade orders (Cascade 5 §6.4.3).
void RuleSet::finalize(CascadeLayerMap& layers) {
  layers.finalize();
  auto patch = [&](std::vector<RuleData>& list) {
    for (RuleData& r : list) r.layerOrder = layers.orderOf(r.layerOrder);
  };
  if (!finalized_) {
    for (auto* map : {&id_, &class_, &attr_, &tag_}) {
      for (auto& [key, list] : *map) patch(list);
    }
    for (auto& [key, bucket] : pseudo_) patch(bucket.rules);
    for (auto* list : {&universal_, &root_, &host_, &slotted_, &part_, &shadowPseudo_}) patch(*list);
    for (auto* map : {&keyframes_, &counterStyles_, &positionTries_, &functions_, &properties_}) {
      for (auto& [name, list] : *map) {
        for (NamedRule& n : list) n.order = layers.orderOf(n.layer);
      }
    }
    pageLayers_.clear();
    for (uint32_t id : pageLayerIds_) pageLayers_.push_back(layers.orderOf(id));
  }
  finalized_ = true;
}

static const std::vector<RuleData>* find(const std::unordered_map<AtomicString, std::vector<RuleData>>& map,
                                         const AtomicString& key) {
  auto it = map.find(key);
  return it == map.end() ? nullptr : &it->second;
}

const std::vector<RuleData>* RuleSet::idRules(const AtomicString& id) const { return find(id_, id); }
const std::vector<RuleData>* RuleSet::classRules(const AtomicString& c) const { return find(class_, c); }
const std::vector<RuleData>* RuleSet::attributeRules(const AtomicString& a) const { return find(attr_, a); }
const std::vector<RuleData>* RuleSet::tagRules(const AtomicString& t) const { return find(tag_, t); }

const std::vector<RuleData>* RuleSet::pseudoElementRules(css::PseudoElement p) const {
  auto it = pseudo_.find(static_cast<uint8_t>(p));
  return it == pseudo_.end() ? nullptr : &it->second.rules;
}

const RuleSet::PseudoIndex* RuleSet::pseudoElementIndex(css::PseudoElement p) const {
  auto it = pseudo_.find(static_cast<uint8_t>(p));
  return it == pseudo_.end() ? nullptr : &it->second.index;
}

const std::vector<uint32_t>* RuleSet::shadowPseudoRulesFor(css::PseudoElement p) const {
  auto it = shadowPseudoBy_.find(static_cast<uint8_t>(p));
  return it == shadowPseudoBy_.end() ? nullptr : &it->second;
}

}  // namespace web::style

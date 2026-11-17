// RuleSet, RuleData, StyleScope and CascadeLayerMap (docs/design/style.md §4): the style rules of one tree scope's
// active sheets (or of the UA sheets) indexed for matching, with nesting expanded (CSS Nesting 1 §3), cascade layers
// ordered (CSS Cascade 5 §6.4), @scope rules recorded (CSS Cascade 6 §2), @container conditions attached, and the
// name-defining at-rules collected (@keyframes, @counter-style, @property, @position-try, @function, ...).
// Created by w0-style; owned by style-cascade.
#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/atomic_string.h"
#include "css/conditional/media_query.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_sheet.h"
#include "css/selectors/selector.h"

namespace web::css {
class ContainerQuery;
class CSSFontFaceRule;
}  // namespace web::css

namespace web::style {

class RuleFeatureSet;

// One @scope rule (CSS Cascade 6 §2.1): its nesting-expanded <scope-start> and <scope-end> lists and the enclosing
// @scope. `start` null is the prelude-less form, whose root is the parent element of the sheet's owner node (or the
// shadow host / document element for sheets without one, §2.1.1).
struct StyleScope {
  RefPtr<const css::SelectorList> start;
  RefPtr<const css::SelectorList> end;
  const StyleScope* parent = nullptr;
  const dom::Node* ownerNode = nullptr;  // the owner of the sheet, for the implicit root
  uint32_t nestingSpecificity = 0;       // `&` directly in the body (:where(:scope) in Chrome 156: 0)
};

struct RuleData {
  const css::CSSStyleRule* rule = nullptr;  // the style rule (nested declarations: the enclosing one; or none)
  uint32_t selectorIndex = 0;               // complex selector index in selectors()
  uint32_t position = 0;                    // source order across the RuleSet
  uint32_t specificity = 0;
  uint16_t layerOrder = 0xFFFE;             // CascadePriority::kUnlayered; declared layers are 1..n (0: hints)
  uint16_t scopeIndex = 0;                  // 1-based index in RuleSet::scope(); 0 = not scoped
  const css::ContainerQuery* container = nullptr;  // innermost @container; containerIndex has the whole chain
  bool startingStyle = false;               // inside @starting-style (before-change style only, CSS Transitions 2)
  uint8_t linkMatchType = 0;
  uint32_t descendantHashes[4] = {0, 0, 0, 0};  // ancestor bloom filter keys (style-selectors-invalidation)
  // style-cascade additions.
  const css::CSSPropertyValueSet* properties = nullptr;  // the declarations this entry applies
  const css::SelectorList* list = nullptr;               // the (expanded) list selectorIndex indexes
  uint16_t containerIndex = 0;                           // 1-based index in RuleSet::containerChain()
  css::ComplexSelectorView selector() const;
};

// Cascade layers of one tree scope (CSS Cascade 5 §6.4): a tree of named and anonymous layers in first-declaration
// order. Orders follow §6.4.3: sublayers before their parent's own declarations, earlier layers first, unlayered
// declarations (the root) last.
class CascadeLayerMap {
 public:
  static constexpr uint32_t kRoot = 0;
  uint32_t declare(uint32_t parent, const AtomicString& segment);   // one name segment below `parent`
  uint32_t declarePath(uint32_t parent, const AtomicString& dottedName);  // "a.b.c" (escaped names kept as written)
  uint32_t declareAnonymous(uint32_t parent);
  void finalize();                                       // assigns the orders
  uint16_t orderOf(uint32_t layer) const;                // kUnlayered for the root
  uint16_t orderFor(const AtomicString& fullLayerName);  // declares a top-level path if needed; orders after finalize()
  size_t size() const { return layers_.size() - 1; }
  String fullName(uint32_t layer) const;

 private:
  struct Layer {
    AtomicString name;  // null for anonymous layers
    uint32_t parent = 0;
    std::vector<uint32_t> children;
    uint16_t order = 0;
  };
  std::vector<Layer> layers_{Layer{}};
};

// What the rules added to a RuleSet can restyle (Blink's StyleSheetInvalidationAnalysis): the elements whose id,
// classes, attribute names or tag key the subject compound of a new selector (the RuleSet buckets: a rule can match
// only an element that has its key), the root element for `:root`, else (universal subjects, shadow-crossing rules,
// name-defining at-rules) everything in the tree scope. Sheets added through RuleSet::addSheet with a recorder.
struct SheetInvalidation {
  bool everything = false;
  bool root = false;
  std::unordered_set<AtomicString> ids, classes, attributes, tags;
  std::unordered_set<AtomicString> keyframes;  // @keyframes names: the elements (and pseudo-elements) animating them
  // Subjects without a key below (or after) a compound with an id or class (`.menu > :first-child`): the subtrees of
  // the elements carrying it, or of their parents when a sibling combinator lies between.
  std::unordered_set<AtomicString> subtreeIds, subtreeClasses, parentSubtreeIds, parentSubtreeClasses;
  bool empty() const {
    return !everything && !root && ids.empty() && classes.empty() && attributes.empty() && tags.empty() &&
           keyframes.empty() && subtreeIds.empty() && subtreeClasses.empty() && parentSubtreeIds.empty() &&
           parentSubtreeClasses.empty();
  }
};

class RuleSet {
 public:
  RuleSet();
  ~RuleSet();
  RuleSet(const RuleSet&) = delete;
  RuleSet& operator=(const RuleSet&) = delete;

  // Adds one active sheet (CSS Cascade 5 §6.1 order of appearance: call in tree order). @media and @import media are
  // evaluated against `env` now; the set remembers which environment inputs they read. `layers` is the tree scope's
  // layer map, shared by all its sheets; call finalize(layers) after the last sheet.
  void addSheet(const css::CSSStyleSheet&, const css::MediaEnvironment&, CascadeLayerMap& layers, uint16_t treeOrder,
                SheetInvalidation* record = nullptr);
  // For a document in no-quirks or limited-quirks mode (before the first sheet): ids and classes compare exactly, so
  // `:is(.a)` / `:where(.a)` are indexed under their argument's key and the ancestor filter keys hold ids and classes.
  void setExactIdsAndClasses(bool exact) { nestedKeys_ = exact; }
  bool exactIdsAndClasses() const { return nestedKeys_; }
  void finalize(CascadeLayerMap& layers);
  // Adds one more sheet after finalize(), in place: only for a sheet that declares no cascade layer
  // (declaresLayers() false), so the layer orders already assigned stay those a rebuild would assign.
  void appendSheet(const css::CSSStyleSheet&, const css::MediaEnvironment&, CascadeLayerMap& layers,
                   SheetInvalidation* record);
  static bool declaresLayers(const css::CSSStyleSheet&);

  // Buckets keyed by the rightmost compound (Blink's RuleSet::FindBestRuleSetAndAdd).
  const std::vector<RuleData>* idRules(const AtomicString&) const;
  const std::vector<RuleData>* classRules(const AtomicString&) const;
  const std::vector<RuleData>* attributeRules(const AtomicString& lowerName) const;
  const std::vector<RuleData>* tagRules(const AtomicString& lowerLocalName) const;
  const std::vector<RuleData>& universalRules() const { return universal_; }
  // Rules whose subject compound has :root (and no better key): only the document element can match them.
  const std::vector<RuleData>& rootRules() const { return root_; }
  // Rules whose subject compound has a pseudo-element, keyed by css::PseudoElement. Shadow-crossing pseudo-elements
  // that are also element-backed pseudo styles (::placeholder, ::file-selector-button, ::details-content) appear here
  // flattened (`input::placeholder` as one compound on the originating element) as well as in shadowPseudoRules().
  const std::vector<RuleData>* pseudoElementRules(css::PseudoElement) const;
  // The same rules indexed like the element buckets by their subject compound's most selective simple selector
  // (`.x::before` under class x): pseudoElementRules(p)[i] for each index. A pseudo-element style looks only at the
  // lists of the originating element's id, classes, attribute names and tag, and the universal one. Without
  // exactIdsAndClasses() (quirks) ids and classes are no key.
  struct PseudoIndex {
    std::unordered_map<AtomicString, std::vector<uint32_t>> id, cls, attr, tag;
    std::vector<uint32_t> root, universal;
  };
  const PseudoIndex* pseudoElementIndex(css::PseudoElement) const;
  // Indices into shadowPseudoRules() of the rules whose subject compound has the pseudo-element `p` itself (only those
  // can match a pseudo-element style request for p, selector_checker.cpp matchPseudoElement).
  const std::vector<uint32_t>* shadowPseudoRulesFor(css::PseudoElement p) const;
  // CSS Scoping 1 §3: :host rules (matched against the shadow host), ::slotted() rules (against slotted light
  // children), ::part() rules (against part elements of inner trees), and UA shadow pseudo-element rules (against
  // elements of UA shadow trees, ::placeholder, ::-webkit-*).
  const std::vector<RuleData>& hostRules() const { return host_; }
  const std::vector<RuleData>& slottedRules() const { return slotted_; }
  const std::vector<RuleData>& partRules() const { return part_; }
  const std::vector<RuleData>& shadowPseudoRules() const { return shadowPseudo_; }

  const StyleScope* scope(uint16_t index) const { return index && index <= scopes_.size() ? scopes_[index - 1].get() : nullptr; }
  const std::vector<const css::ContainerQuery*>* containerChain(uint16_t index) const {
    return index && index <= containers_.size() ? &containers_[index - 1] : nullptr;
  }

  // At-rules (all of them, in order of appearance) and name lookups. For name-defining at-rules the cascade picks
  // the one in the highest-priority layer, the last of those in source order (CSS Cascade 5 §6.4.4, Animations 1
  // §3, Counter Styles 3 §2, Properties and Values 1 §2.1, Anchor Positioning 1 §5, Mixins 1 §2.1).
  const std::vector<const css::CSSFontFaceRule*>& fontFaceRules() const { return fontFaceRules_; }
  const std::vector<const css::CSSPropertyRule*>& propertyRules() const { return propertyRules_; }
  const std::vector<const css::CSSPageRule*>& pageRules() const { return pageRules_; }
  const std::vector<const css::CSSViewTransitionRule*>& viewTransitionRules() const { return viewTransitionRules_; }
  const std::vector<const css::CSSFontFeatureValuesRule*>& fontFeatureValuesRules() const { return featureValues_; }
  const std::vector<const css::CSSFontPaletteValuesRule*>& fontPaletteValuesRules() const { return paletteValues_; }
  const css::CSSKeyframesRule* keyframesRule(const AtomicString& name) const;
  const css::CSSCounterStyleRule* counterStyleRule(const AtomicString& name) const;
  const css::CSSPositionTryRule* positionTryRule(const AtomicString& name) const;
  const css::CSSFunctionRule* functionRule(const AtomicString& name) const;
  const css::CSSPropertyRule* propertyRule(const AtomicString& name) const;
  uint16_t pageRuleLayerOrder(size_t index) const { return index < pageLayers_.size() ? pageLayers_[index] : 0xFFFE; }

  const RuleFeatureSet& features() const;
  size_t ruleCount() const { return ruleCount_; }
  size_t ruleDataCount() const { return nextPosition_; }  // indexed selectors (and named at-rules)
  bool usedViewportDependentMedia() const { return mediaFlags_.viewport || mediaFlags_.device || mediaFlags_.preferences; }
  const css::MediaQueryResultFlags& mediaFlags() const { return mediaFlags_; }

 private:
  struct Context;
  struct NamedRule {
    const css::CSSRule* rule;
    uint32_t layer;     // layer id until finalize()
    uint16_t order;     // layer order after finalize()
    uint32_t position;
  };
  void addRules(const std::vector<RefPtr<css::CSSRule>>&, const Context&);
  void addRule(const css::CSSRule&, const Context&);
  void addStyleRule(const css::CSSStyleRule&, const Context&);
  void addDeclarations(const css::CSSStyleRule*, const css::SelectorList&, const css::CSSPropertyValueSet&,
                       const Context&, uint32_t nestingSpecificity, bool implicitScope);
  void addRuleData(RuleData);
  void addNamed(std::unordered_map<AtomicString, std::vector<NamedRule>>&, const AtomicString&, const css::CSSRule&,
                const Context&);
  const css::CSSRule* findNamed(const std::unordered_map<AtomicString, std::vector<NamedRule>>&,
                                const AtomicString&) const;

  std::unordered_map<AtomicString, std::vector<RuleData>> id_, class_, attr_, tag_;
  struct PseudoBucket {
    std::vector<RuleData> rules;
    PseudoIndex index;
  };
  void addPseudoRule(css::PseudoElement, const RuleData&);
  void recordSubject(const css::ComplexSelectorView&);
  SheetInvalidation* record_ = nullptr;  // while addSheet/appendSheet run with a recorder
  bool appending_ = false;               // appendSheet: layer orders are assigned as rules are added
  bool nestedKeys_ = false;              // setExactIdsAndClasses
  std::unordered_map<uint8_t, PseudoBucket> pseudo_;
  std::unordered_map<uint8_t, std::vector<uint32_t>> shadowPseudoBy_;
  std::vector<RuleData> universal_, root_, host_, slotted_, part_, shadowPseudo_;
  std::vector<std::unique_ptr<StyleScope>> scopes_;
  std::vector<std::vector<const css::ContainerQuery*>> containers_;
  std::vector<RefPtr<const css::SelectorList>> ownedLists_;  // expanded selector lists RuleData points into
  RefPtr<const css::SelectorList> whereScope_;              // :where(:scope), for declarations in a @scope body
  std::vector<const css::CSSFontFaceRule*> fontFaceRules_;
  std::vector<const css::CSSPropertyRule*> propertyRules_;
  std::vector<const css::CSSPageRule*> pageRules_;
  std::vector<uint32_t> pageLayerIds_;
  std::vector<uint16_t> pageLayers_;
  std::vector<const css::CSSViewTransitionRule*> viewTransitionRules_;
  std::vector<const css::CSSFontFeatureValuesRule*> featureValues_;
  std::vector<const css::CSSFontPaletteValuesRule*> paletteValues_;
  std::unordered_map<AtomicString, std::vector<NamedRule>> keyframes_, counterStyles_, positionTries_, functions_,
      properties_;
  std::unique_ptr<RuleFeatureSet> features_;
  css::MediaQueryResultFlags mediaFlags_;
  uint32_t nextPosition_ = 0;
  size_t ruleCount_ = 0;
  bool finalized_ = false;
};

// Selector rewriting used by the RuleSet (exposed for tests): CSS Nesting 1 §3.1 replaces every `&` with
// :is(<parent selectors>); CSS Cascade 6 §2.5 gives a scoped selector that contains neither `&` nor :scope an
// implicit `:scope` ancestor (which adds no specificity).
RefPtr<const css::SelectorList> expandNestingSelectors(const css::SelectorList&, const css::SelectorList* parent);
bool selectorContainsScopeOrNesting(const css::ComplexSelectorView&);

}  // namespace web::style

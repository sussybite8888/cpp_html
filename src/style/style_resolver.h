// StyleResolver, StyleResolverState, ElementRuleCollector and MatchResult (CSS Cascade 5 §6, CSS Scoping 1 §3,
// docs/design/style.md §4, §13). Created by w0-style; owned by style-cascade.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"
#include "dom/element.h"
#include "style/cascade.h"
#include "style/computed_style.h"
#include "style/container/container_query_evaluator.h"
#include "style/font_builder.h"
#include "style/length_resolution.h"
#include "style/selector/selector_checker.h"

namespace web::dom {
class Document;
class ShadowRoot;
class TreeScope;
}  // namespace web::dom
namespace web::css {
class CSSPositionTryRule;
}

namespace web::style {

class RuleSet;
class StyleEngine;
struct RuleData;
struct StyleScope;

// Carried down the recalc walk (style.md §13).
struct StyleRecalcContext {
  const dom::Element* container = nullptr;
  std::optional<ContainerSize> containerSize;  // container queries
  const ComputedStyle* oldStyle = nullptr;
  bool isOutsideFlatTree = false;
  const css::CSSPositionTryRule* tryRule = nullptr;  // anchor fallbacks
  TryTactics tactics{};
};

// One matched declaration block with its cascade priority. `importantPriority` is the priority its !important
// declarations get (same position, importance-inverted fields; style.md §4 encoding table).
struct MatchedDeclarations {
  const css::CSSPropertyValueSet* properties = nullptr;
  CascadePriority priority;
  uint8_t linkMatchType = 0;
  bool isInline = false;
  CascadePriority importantPriority;
  const dom::TreeScope* treeScope = nullptr;  // the declarations' tree scope (custom function lookup); null = UA
};

struct MatchResult {
  std::vector<MatchedDeclarations> declarations;
  bool isCacheable = true;
  std::vector<RefPtr<const css::CSSPropertyValueSet>> keepAlive;  // blocks built for this match (hints)
  // Appends a block; `position` is the block's index, so callers add blocks in (specificity, source order) order
  // within each origin (Cascade 5 §6.1). `treeContextOrder` uses CascadePriority::treeContextOrderForDepth.
  void addMatched(const css::CSSPropertyValueSet&, CascadeOrigin, uint16_t treeContextOrder = 0xFFFF,
                  bool isInline = false, uint16_t layerOrder = CascadePriority::kUnlayered,
                  uint16_t scopeDistance = CascadePriority::kUnscoped, uint8_t linkMatchType = 0,
                  bool isTryStyle = false, bool isTryTacticsStyle = false, const dom::TreeScope* scope = nullptr);
};

// The factory the image property group installs (style/types/image.cpp, props-backgrounds-borders) to create
// StyleImages for <image> values; without one no StyleImage is created.
using StyleImageFactory = RefPtr<StyleImage> (*)(dom::Document&, const css::CSSValue&, const ComputedStyle& forZoom);
void setStyleImageFactory(StyleImageFactory);

// SVG 2 §5.6 use instances: an element of a <use> instance tree (a clone in the use's user-agent shadow root) is
// styled by the author rules of the tree its original lives in, matched against the instance element itself (Blink's
// use-instance resolver scope; tests/probes/svg-layout-paint/use-styling.html). svg installs the lookup of the
// original (SVGElement::correspondingElement); null answers "not an instance".
using CorrespondingElementLookup = const dom::Element* (*)(const dom::Element&);
void setCorrespondingElementLookup(CorrespondingElementLookup);

// Creates StyleImages, fetching through the document's fetcher (CORS per spec). props-backgrounds-borders implements
// fetched and generated images in types/image.h; until then no image is created.
class StyleImageLoader {
 public:
  explicit StyleImageLoader(dom::Document& document) : document_(document) {}
  RefPtr<StyleImage> load(const css::CSSValue&, const ComputedStyle& forZoom);

 private:
  dom::Document& document_;
};

class StyleResolverState {
 public:
  StyleResolverState(StyleEngine&, dom::Element&, const dom::PseudoKey&, const ComputedStyle* parent,
                     const ComputedStyle* layoutParent, const StyleRecalcContext* = nullptr);
  ~StyleResolverState();
  dom::Element& element() const { return element_; }
  dom::Element::PseudoId pseudoId() const { return pseudo_.id; }
  const dom::PseudoKey& pseudoKey() const { return pseudo_; }
  dom::Document& document() const;
  StyleEngine& engine() const { return engine_; }
  const ComputedStyle* parentStyle() const { return parent_; }
  const ComputedStyle* layoutParentStyle() const { return layoutParent_; }  // flat-tree parent box
  const ComputedStyle& rootStyle() const;
  bool isRootElement() const;  // the document element itself (not one of its pseudo-elements)
  ComputedStyleBuilder& style() { return builder_; }
  const ComputedStyleBuilder& style() const { return builder_; }
  const CSSToLengthConversionData& lengthConversion() const { return conversion_; }
  CSSToLengthConversionData& mutableLengthConversion() { return conversion_; }
  FontBuilder& fontBuilder() { return fontBuilder_; }
  const css::ParserContext& parserContext() const { return parserContext_; }  // base URL for url() in custom props
  StyleImageLoader& imageLoader() { return imageLoader_; }
  bool isInsideLink() const { return insideLink_; }
  bool usesContainerUnits() const { return conversion_.usedContainerUnits(); }
  const StyleRecalcContext* recalcContext() const { return recalcContext_; }

  // A converter found the value invalid at computed-value time (CSS Variables 1 §3.1): the generated appliers
  // then apply `unset` instead.
  void markComputedValueInvalid() { computedValueInvalid_ = true; }
  bool takeComputedValueInvalid() {
    bool v = computedValueInvalid_;
    computedValueInvalid_ = false;
    return v;
  }
  // `inherit` on a non-inherited property (generated appliers): not cacheable by parent identity.
  void markExplicitInheritance();
  // After the font-* longhands: builds the font description (FontBuilder) and re-bases the font-relative units
  // on the element's own font (CSS Values 4 §6.1.1; font-size itself resolves em against the parent).
  void applyFont();
  // After line-height: the lh unit (CSS Values 4 §6.1.1).
  void updateLineHeightUnits();
  // After zoom (CSS Viewport 1 §3): the effective zoom multiplies every absolute length.
  void applyZoom();
  // Raises the internal hasViewportUnits/hasRemUnits/hasContainerUnits bits from the conversion data.
  void recordUnitFlags();

 private:
  void setupFontSizes(const ComputedStyle& base, bool root);

  StyleEngine& engine_;
  dom::Element& element_;
  dom::PseudoKey pseudo_;
  const ComputedStyle* parent_;
  const ComputedStyle* layoutParent_;
  const StyleRecalcContext* recalcContext_;
  ComputedStyleBuilder builder_;
  CSSToLengthConversionData conversion_;
  FontBuilder fontBuilder_;
  css::ParserContext parserContext_;
  StyleImageLoader imageLoader_;
  bool insideLink_ = false;
  bool computedValueInvalid_ = false;
};

// The scoping roots of each @scope (CSS Cascade 6 §2.1) per element, computed once per (StyleScope, sheet scope,
// element) as Blink's StyleScopeFrame does: an element's activations are its parent's minus the roots it is a scoping
// limit of (and those found only relative to an enclosing root it is outside of), plus itself when it matches
// <scope-start> relative to a root of the enclosing @scope. A nested @scope applies only inside its enclosing scope
// and does not look above the enclosing scope's farthest root. Lists share
// their tail with the parent's, so nested scopes cost O(nesting) per element. Results are kept for the ancestor
// chain of the element last asked about (a path, as the recalc walk's frames; empty results are not stored) and only
// inside a session, during which the DOM and the rule sets do not change: StyleEngine opens one per recalc pass and
// per on-demand resolution, and every ElementRuleCollector one for its lifetime.
// Deliberate deviation: Chrome 156 sometimes reuses an ancestor's cached activations that were computed with the
// ancestor's own enclosing-scope roots instead of the element's, so its result for a nested scope whose enclosing
// root left its scope above the element depends on unrelated rules (adding `:scope > * {}` to the enclosing @scope
// can change it). This implements Blink's uncached CalculateActivations, which is deterministic.
class ScopeActivationCache {
 public:
  struct Activation {
    const dom::Element* root;
    uint32_t rootDepth;      // an element at depth d is d - rootDepth generations from the root (proximity)
    const Activation* next;  // the next farther root
  };
  struct Entry {
    const Activation* head = nullptr;  // nearest root first
    const dom::Element* farthest = nullptr;
    uint32_t depth = 0;
    ElementStyleFlags flags;           // recorded while matching <scope-start> and <scope-end>
    std::vector<Activation> own;       // the nodes this entry added; the rest belong to ancestors' entries
  };
  static constexpr uint32_t kMaxDistance = 1024;  // farther roots are not considered (bounds hostile trees)

  const Entry& activations(const StyleScope&, const dom::Element&, const dom::TreeScope* sheetScope);
  void beginSession() { ++sessions_; }
  void endSession();
  void clear();
  size_t storedEntries() const { return entries_.size(); }

 private:
  struct Key {
    const StyleScope* scope;
    const dom::TreeScope* sheetScope;
    const dom::Element* element;  // null for the scope's Progress
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key&) const;
  };
  struct Level {
    const dom::Element* element;
    uint64_t id;            // increases with the depth along the path
    std::vector<Key> keys;  // entries stored for this element, erased when it leaves the path
  };
  struct Progress {
    uint32_t levels = 0;  // path levels [0, levels) are computed while the deepest one is the level `id`
    uint64_t id = 0;
  };
  uint32_t align(const dom::Element&);
  uint32_t computedLevels(const Progress&) const;
  const Entry& at(const StyleScope&, uint32_t level, const dom::TreeScope*);
  const Entry& stored(const StyleScope&, uint32_t level, const dom::TreeScope*) const;
  void compute(const StyleScope&, uint32_t level, const dom::TreeScope*);

  std::vector<Level> path_;  // path_[d] is the ancestor at depth d of the element last asked about
  std::unordered_map<const dom::Element*, uint32_t> levels_;
  std::unordered_map<Key, Entry, KeyHash> entries_;
  std::unordered_map<Key, Progress, KeyHash> progress_;
  SelectorCaches caches_;
  uint64_t nextId_ = 1;
  int sessions_ = 0;
};

// Collects the rules of a RuleSet that match an element (or one of its pseudo-elements) and hands them to a
// MatchResult in (specificity, source order) order (CSS Cascade 5 §6.1). The collect* calls name the cascade
// context of CSS Scoping 1 §3.3 the rules come from.
class ElementRuleCollector {
 public:
  ElementRuleCollector(const dom::Element&, const dom::PseudoKey&, StyleEngine* = nullptr);
  ~ElementRuleCollector();
  ElementRuleCollector(const ElementRuleCollector&) = delete;
  ElementRuleCollector& operator=(const ElementRuleCollector&) = delete;
  // The element's own tree scope (or the UA / user sheets).
  void collectMatchingRules(const RuleSet&, CascadeOrigin, uint16_t treeContextOrder = 0xFFFF,
                            const dom::TreeScope* sheetScope = nullptr);
  // :host rules of the element's own shadow root (the element is the host).
  void collectHostRules(const RuleSet&, const dom::ShadowRoot&, uint16_t treeContextOrder);
  // ::slotted() rules of the shadow tree the element is slotted into.
  void collectSlottedRules(const RuleSet&, const dom::TreeScope& slotScope, uint16_t treeContextOrder);
  // ::part() rules of an outer tree scope (the element is a part of a shadow tree inside it).
  void collectPartRules(const RuleSet&, const dom::TreeScope& outerScope, uint16_t treeContextOrder);
  // UA shadow pseudo-element rules (::placeholder, ::-webkit-*) of the host's tree scope.
  void collectShadowPseudoRules(const RuleSet&, const dom::TreeScope& hostScope, uint16_t treeContextOrder,
                                CascadeOrigin);
  void setIncludeStartingStyle(bool v) { includeStartingStyle_ = v; }
  bool hasMatches() const { return !matched_.empty(); }
  void sortAndTransferMatchedRules(MatchResult&);
  const ElementStyleFlags& flags() const { return flags_; }

 private:
  struct Matched {
    const RuleData* rule;
    CascadeOrigin origin;
    uint16_t treeContextOrder;
    uint16_t scopeDistance;
    const dom::TreeScope* scope;
  };
  void considerList(const std::vector<RuleData>*, const RuleSet&, CascadeOrigin, uint16_t treeContextOrder,
                    const dom::TreeScope* sheetScope);
  void considerIndices(const std::vector<uint32_t>*, const std::vector<RuleData>&, const RuleSet&, CascadeOrigin,
                       uint16_t treeContextOrder, const dom::TreeScope* sheetScope);
  void considerRule(const RuleData&, const RuleSet&, CascadeOrigin, uint16_t treeContextOrder,
                    const dom::TreeScope* sheetScope);
  bool matchRule(const RuleData&, const RuleSet&, MatchContext&, uint16_t& scopeDistance);
  bool containerConditionsHold(const RuleData&, const RuleSet&);
  MatchContext baseContext(const dom::TreeScope* sheetScope);

  const dom::Element& element_;
  dom::PseudoKey pseudo_;
  StyleEngine* engine_;
  std::vector<Matched> matched_;
  SelectorCaches caches_;
  ElementStyleFlags flags_;
  ScopeActivationCache* scopeCache_ = nullptr;           // the resolver's (a session is open while this lives)
  std::unique_ptr<ScopeActivationCache> ownScopeCache_;  // without an engine
  bool includeStartingStyle_ = false;
};

class MatchedPropertiesCache;

class StyleResolver {
 public:
  explicit StyleResolver(StyleEngine&);
  ~StyleResolver();
  std::shared_ptr<const ComputedStyle> resolveStyle(dom::Element&, const StyleRecalcContext&,
                                                    const ComputedStyle* parent, const ComputedStyle* layoutParent);
  // Null when no rule targets the pseudo-element (requireRules; with ignoreUserAgentRules only author and user rules
  // count, as Blink's HasNonUaHighlightPseudoStyles), else the style computed from its rules (if any).
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, dom::Element::PseudoId,
                                                          const AtomicString& argument,
                                                          const ComputedStyle& elementStyle,
                                                          const StyleRecalcContext&);
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, const dom::PseudoKey&,
                                                          const ComputedStyle& parentStyle,
                                                          const ComputedStyle& originatingStyle,
                                                          const StyleRecalcContext&, bool requireRules,
                                                          bool ignoreUserAgentRules = false);
  // ::before / ::after during the recalc walk (requireRules): also null when none of the matched declaration blocks
  // declares `content` (or `all`) and nothing animates the pseudo-element, since `content` then computes to `normal`,
  // which generates no box for them (CSS Content 3 §2), so the style would be dropped. `hadStyle`: the pseudo-element
  // has a style now, which always resolves (its animations and the change need the new style).
  std::shared_ptr<const ComputedStyle> resolveGeneratedContentStyle(dom::Element&, const dom::PseudoKey&,
                                                                    const ComputedStyle& elementStyle,
                                                                    const StyleRecalcContext&, bool hadStyle);
  std::shared_ptr<const ComputedStyle> styleForPage(int pageIndex, const AtomicString& pageName);
  std::shared_ptr<const ComputedStyle> styleForKeyframe(dom::Element&, const ComputedStyle& base,
                                                        const css::CSSPropertyValueSet& keyframe);
  // CSS Anchor Positioning 1 §5: the element's cascade plus one @position-try rule's declarations (above author
  // normal declarations) and the flip/swap tactics.
  std::shared_ptr<const ComputedStyle> styleForPositionTry(dom::Element&, const css::CSSPositionTryRule*,
                                                           TryTactics, const ComputedStyle* parent,
                                                           const ComputedStyle* layoutParent);
  // CSS Cascade 5 §6.2 origins in increasing priority with the CSS Scoping 1 §3.3 contexts.
  void matchAllRules(dom::Element&, const dom::PseudoKey&, MatchResult&, bool& anyRuleMatched,
                     ElementStyleFlags* flags = nullptr, bool includeStartingStyle = false);
  MatchedPropertiesCache& cache() { return *cache_; }
  ScopeActivationCache& scopeActivations() { return scopeActivations_; }

 private:
  std::shared_ptr<const ComputedStyle> cascadeAndBuild(StyleResolverState&, const MatchResult&,
                                                       const ElementStyleFlags*, bool cacheable);
  StyleEngine& engine_;
  std::unique_ptr<MatchedPropertiesCache> cache_;
  ScopeActivationCache scopeActivations_;
};

// Post-cascade fixups (style_adjuster.cpp; CSS Display 3 §2.7 blockification, CSS 2.1 §9.7, CSS Overflow 3 §3,
// HTML §15 rendering rules).
void adjustComputedStyle(StyleResolverState&);

}  // namespace web::style

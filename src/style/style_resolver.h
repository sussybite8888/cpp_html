// StyleResolver, StyleResolverState, ElementRuleCollector and MatchResult (CSS Cascade 5 §6, docs/design/style.md
// §4, §13). Created by w0-style; later owned by style-cascade.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"
#include "dom/element.h"
#include "style/cascade.h"
#include "style/computed_style.h"
#include "style/container/container_query_evaluator.h"
#include "style/font_builder.h"
#include "style/length_resolution.h"

namespace web::dom {
class Document;
}
namespace web::css {
class CSSPositionTryRule;
}

namespace web::style {

class RuleSet;
class StyleEngine;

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
};

struct MatchResult {
  std::vector<MatchedDeclarations> declarations;
  bool isCacheable = true;
  // Appends a block; `position` is the block's index, so callers add blocks in (specificity, source order) order
  // within each origin (Cascade 5 §6.1). `treeContextOrder` uses CascadePriority::treeContextOrderForDepth.
  void addMatched(const css::CSSPropertyValueSet&, CascadeOrigin, uint16_t treeContextOrder = 0xFFFF,
                  bool isInline = false, uint16_t layerOrder = CascadePriority::kUnlayered,
                  uint16_t scopeDistance = CascadePriority::kUnscoped, uint8_t linkMatchType = 0,
                  bool isTryStyle = false, bool isTryTacticsStyle = false);
};

// Creates StyleImages, fetching through the document's fetcher (CORS per spec). Wave-0 stub: no images
// (props-backgrounds-borders implements fetched and generated images in types/image.h).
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
                     const ComputedStyle* layoutParent);
  ~StyleResolverState();
  dom::Element& element() const { return element_; }
  dom::Element::PseudoId pseudoId() const { return pseudo_.id; }
  const dom::PseudoKey& pseudoKey() const { return pseudo_; }
  dom::Document& document() const;
  StyleEngine& engine() const { return engine_; }
  const ComputedStyle* parentStyle() const { return parent_; }
  const ComputedStyle* layoutParentStyle() const { return layoutParent_; }  // flat-tree parent box
  const ComputedStyle& rootStyle() const;
  ComputedStyleBuilder& style() { return builder_; }
  const CSSToLengthConversionData& lengthConversion() const { return conversion_; }
  FontBuilder& fontBuilder() { return fontBuilder_; }
  const css::ParserContext& parserContext() const { return parserContext_; }  // base URL for url() in custom props
  StyleImageLoader& imageLoader() { return imageLoader_; }
  bool isInsideLink() const { return insideLink_; }
  bool usesContainerUnits() const { return conversion_.usedContainerUnits(); }

  // A converter found the value invalid at computed-value time (CSS Variables 1 §3.1): the generated appliers
  // then apply `unset` instead.
  void markComputedValueInvalid() { computedValueInvalid_ = true; }
  bool takeComputedValueInvalid() {
    bool v = computedValueInvalid_;
    computedValueInvalid_ = false;
    return v;
  }
  // After the font-* longhands: builds the font description (FontBuilder) and re-bases the font-relative units
  // on the element's own font (CSS Values 4 §6.1.1; font-size itself resolves em against the parent).
  void applyFont();
  // After line-height: the lh unit (CSS Values 4 §6.1.1).
  void updateLineHeightUnits();
  // Raises the internal hasViewportUnits/hasRemUnits/hasContainerUnits bits from the conversion data.
  void recordUnitFlags();

 private:
  StyleEngine& engine_;
  dom::Element& element_;
  dom::PseudoKey pseudo_;
  const ComputedStyle* parent_;
  const ComputedStyle* layoutParent_;
  ComputedStyleBuilder builder_;
  CSSToLengthConversionData conversion_;
  FontBuilder fontBuilder_;
  css::ParserContext parserContext_;
  StyleImageLoader imageLoader_;
  bool insideLink_ = false;
  bool computedValueInvalid_ = false;
};

// Collects the rules of one RuleSet that match an element (or one of its pseudo-elements) and hands them to a
// MatchResult in (specificity, source order) order (CSS Cascade 5 §6.1).
class ElementRuleCollector {
 public:
  ElementRuleCollector(const dom::Element&, const dom::PseudoKey&);
  void collectMatchingRules(const RuleSet&, CascadeOrigin, uint16_t treeContextOrder = 0xFFFF);
  bool hasMatches() const { return !matched_.empty(); }
  void sortAndTransferMatchedRules(MatchResult&);

 private:
  struct Matched {
    const struct RuleData* rule;
    CascadeOrigin origin;
    uint16_t treeContextOrder;
  };
  const dom::Element& element_;
  dom::PseudoKey pseudo_;
  std::vector<Matched> matched_;
};

class StyleResolver {
 public:
  explicit StyleResolver(StyleEngine&);
  std::shared_ptr<const ComputedStyle> resolveStyle(dom::Element&, const StyleRecalcContext&,
                                                    const ComputedStyle* parent, const ComputedStyle* layoutParent);
  // Null when no rule targets the pseudo-element.
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, dom::Element::PseudoId,
                                                          const AtomicString& argument,
                                                          const ComputedStyle& elementStyle,
                                                          const StyleRecalcContext&);
  std::shared_ptr<const ComputedStyle> styleForPage(int pageIndex, const AtomicString& pageName);
  std::shared_ptr<const ComputedStyle> styleForKeyframe(dom::Element&, const ComputedStyle& base,
                                                        const css::CSSPropertyValueSet& keyframe);

 private:
  void matchAllRules(dom::Element&, const dom::PseudoKey&, MatchResult&, bool& anyRuleMatched);
  std::shared_ptr<const ComputedStyle> cascadeAndBuild(StyleResolverState&, const MatchResult&);
  StyleEngine& engine_;
};

// Post-cascade fixups (style_adjuster.cpp; CSS Display 3 §2.7 blockification, CSS 2.1 §9.7, CSS Overflow 3 §3).
void adjustComputedStyle(StyleResolverState&);

}  // namespace web::style

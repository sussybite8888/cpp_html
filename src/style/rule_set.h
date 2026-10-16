// RuleSet, RuleData and CascadeLayerMap (docs/design/style.md §4). Created by w0-style; later owned by
// style-cascade. Wave 0 indexes top-level style rules (and those inside matching @media/@supports and @layer blocks,
// treated as unlayered) by the rightmost compound; nesting, layers, @scope, @container and @starting-style are the
// style-cascade package's.
#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "css/conditional/media_query.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_sheet.h"
#include "css/selectors/selector.h"

namespace web::css {
class ContainerQuery;
class CSSFontFaceRule;
}

namespace web::style {

class RuleFeatureSet;

struct RuleData {
  const css::CSSStyleRule* rule = nullptr;
  uint32_t selectorIndex = 0;  // complex selector index in rule->selectors()
  uint32_t position = 0;       // source order across the RuleSet
  uint32_t specificity = 0;
  uint16_t layerOrder = 0xFFFE;  // CascadePriority::kUnlayered
  uint16_t scopeIndex = 0;
  const css::ContainerQuery* container = nullptr;
  bool startingStyle = false;
  uint8_t linkMatchType = 0;
  uint32_t descendantHashes[4] = {0, 0, 0, 0};  // ancestor bloom filter keys
  css::ComplexSelectorView selector() const;
};

// @layer order per tree scope (CSS Cascade 5 §6.4): declared layers get 0..n-1 in first-declaration order.
class CascadeLayerMap {
 public:
  uint16_t orderFor(const AtomicString& fullLayerName);  // assigns the next order on first sight
  size_t size() const { return order_.size(); }

 private:
  std::unordered_map<AtomicString, uint16_t> order_;
};

class RuleSet {
 public:
  RuleSet();
  ~RuleSet();
  void addSheet(const css::CSSStyleSheet&, const css::MediaEnvironment&, CascadeLayerMap&, uint16_t treeOrder);
  // Buckets keyed by the rightmost compound (Blink's RuleSet::FindBestRuleSetAndAdd).
  const std::vector<RuleData>* idRules(const AtomicString&) const;
  const std::vector<RuleData>* classRules(const AtomicString&) const;
  const std::vector<RuleData>* tagRules(const AtomicString& lowerLocalName) const;
  const std::vector<RuleData>& universalRules() const { return universal_; }
  // Rules whose subject compound has a pseudo-element, keyed by css::PseudoElement.
  const std::vector<RuleData>* pseudoElementRules(css::PseudoElement) const;
  const std::vector<const css::CSSFontFaceRule*>& fontFaceRules() const { return fontFaceRules_; }
  const RuleFeatureSet& features() const;
  size_t ruleCount() const { return ruleCount_; }
  bool usedViewportDependentMedia() const { return mediaDependent_; }

 private:
  void addRules(const std::vector<RefPtr<css::CSSRule>>&, const css::MediaEnvironment&, CascadeLayerMap&, int depth);
  void addStyleRule(const css::CSSStyleRule&);
  std::unordered_map<AtomicString, std::vector<RuleData>> id_, class_, tag_;
  std::unordered_map<uint8_t, std::vector<RuleData>> pseudo_;
  std::vector<RuleData> universal_;
  std::vector<const css::CSSFontFaceRule*> fontFaceRules_;
  std::unique_ptr<RuleFeatureSet> features_;
  uint32_t nextPosition_ = 0;
  size_t ruleCount_ = 0;
  bool mediaDependent_ = false;
};

}  // namespace web::style

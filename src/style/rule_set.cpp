// RuleSet indexing (docs/design/style.md §4). Created by w0-style; later owned by style-cascade.
#include "style/rule_set.h"

#include <optional>

#include "style/invalidation/rule_features.h"

namespace web::style {

css::ComplexSelectorView RuleData::selector() const { return rule->selectors().at(selectorIndex); }

uint16_t CascadeLayerMap::orderFor(const AtomicString& fullLayerName) {
  auto [it, inserted] = order_.try_emplace(fullLayerName, static_cast<uint16_t>(order_.size()));
  return it->second;
}

RuleSet::RuleSet() : features_(std::make_unique<RuleFeatureSet>()) {}
RuleSet::~RuleSet() = default;

const RuleFeatureSet& RuleSet::features() const { return *features_; }

void RuleSet::addSheet(const css::CSSStyleSheet& sheet, const css::MediaEnvironment& env, CascadeLayerMap& layers,
                       uint16_t treeOrder) {
  (void)treeOrder;  // sheets are added in tree order; positions keep increasing across them
  addRules(sheet.rules(), env, layers, 0);
}

// CSS Conditional 3 §2: rules inside @media / @supports apply only while the condition is true; @media results are
// evaluated at build time and the set is rebuilt when the environment changes (usedViewportDependentMedia).
void RuleSet::addRules(const std::vector<RefPtr<css::CSSRule>>& rules, const css::MediaEnvironment& env,
                       CascadeLayerMap& layers, int depth) {
  if (depth > 32) return;  // css caps block nesting at 256; deeper conditional nesting is not worth indexing
  for (const auto& r : rules) {
    if (!r) continue;
    switch (r->type()) {
      case css::CSSRule::Type::Style:
        addStyleRule(static_cast<const css::CSSStyleRule&>(*r));
        break;
      case css::CSSRule::Type::Media: {
        const auto& media = static_cast<const css::CSSMediaRule&>(*r);
        mediaDependent_ = true;
        auto queries = css::MediaQuerySet::parse(media.conditionText().view());
        if (queries && queries->evaluate(env)) addRules(media.childRules(), env, layers, depth + 1);
        break;
      }
      case css::CSSRule::Type::Supports: {
        const auto& supports = static_cast<const css::CSSSupportsRule&>(*r);
        if (supports.matches()) addRules(supports.childRules(), env, layers, depth + 1);
        break;
      }
      case css::CSSRule::Type::LayerBlock:
        // CSS Cascade 5 §6.4: wave 0 keeps layered rules unlayered; style-cascade assigns RuleData::layerOrder.
        addRules(static_cast<const css::CSSGroupingRule&>(*r).childRules(), env, layers, depth + 1);
        break;
      case css::CSSRule::Type::Import:
        if (const css::CSSStyleSheet* imported = static_cast<const css::CSSImportRule&>(*r).styleSheet()) {
          addRules(imported->rules(), env, layers, depth + 1);
        }
        break;
      case css::CSSRule::Type::FontFace:
        fontFaceRules_.push_back(static_cast<const css::CSSFontFaceRule*>(r.get()));
        break;
      default:
        break;  // @container, @scope, @starting-style, @keyframes, ...: later packages
    }
  }
}

// Blink RuleSet::FindBestRuleSetAndAdd: a rule goes into the bucket of the most selective simple selector of its
// subject compound (id, then class, then tag, else universal); pseudo-element rules get their own lists.
void RuleSet::addStyleRule(const css::CSSStyleRule& rule) {
  const css::SelectorList& list = rule.selectors();
  ++ruleCount_;
  for (size_t i = 0; i < list.size(); ++i) {
    css::ComplexSelectorView view = list.at(i);
    RuleData data;
    data.rule = &rule;
    data.selectorIndex = static_cast<uint32_t>(i);
    data.position = nextPosition_++;
    data.specificity = view.specificity;
    const AtomicString* id = nullptr;
    const AtomicString* cls = nullptr;
    const AtomicString* tag = nullptr;
    std::optional<css::PseudoElement> pseudo;
    for (uint32_t k = 0; k < view.length; ++k) {
      const css::SimpleSelector& s = view.rightmost[k];
      switch (s.match) {
        case css::SelectorMatch::Id: id = &s.value; break;
        case css::SelectorMatch::Class: if (!cls) cls = &s.value; break;
        case css::SelectorMatch::Tag: if (!s.lowerName.isNull() && !(s.lowerName == "*")) tag = &s.lowerName; break;
        case css::SelectorMatch::PseudoElement: pseudo = s.pseudoElement; break;
        default: break;
      }
      if (s.relation != css::Combinator::SubSelector || s.isLastInComplex) break;  // end of the subject compound
    }
    if (pseudo) pseudo_[static_cast<uint8_t>(*pseudo)].push_back(data);
    else if (id) id_[*id].push_back(data);
    else if (cls) class_[*cls].push_back(data);
    else if (tag) tag_[*tag].push_back(data);
    else universal_.push_back(data);
  }
}

static const std::vector<RuleData>* find(const std::unordered_map<AtomicString, std::vector<RuleData>>& map,
                                         const AtomicString& key) {
  auto it = map.find(key);
  return it == map.end() ? nullptr : &it->second;
}

const std::vector<RuleData>* RuleSet::idRules(const AtomicString& id) const { return find(id_, id); }
const std::vector<RuleData>* RuleSet::classRules(const AtomicString& c) const { return find(class_, c); }
const std::vector<RuleData>* RuleSet::tagRules(const AtomicString& t) const { return find(tag_, t); }

const std::vector<RuleData>* RuleSet::pseudoElementRules(css::PseudoElement p) const {
  auto it = pseudo_.find(static_cast<uint8_t>(p));
  return it == pseudo_.end() ? nullptr : &it->second;
}

}  // namespace web::style

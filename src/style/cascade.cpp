// The cascade (CSS Cascade 5 §6-§7, CSS Logical 1 §4, docs/design/style.md §4). Created by w0-style; later owned
// by style-cascade, which adds var()/attr()/if()/env()/@function substitution, registered properties and
// pending-substitution shorthands.
#include "style/cascade.h"

#include <algorithm>
#include <climits>
#include <string>

#include "css/properties/property_registry.h"
#include "style/builder/style_builder.h"
#include "style/style_resolver.h"

namespace web::style {

// --- CascadePriority (encoding table of style.md §4) ---------------------------------------------------------

namespace {

constexpr int kOriginShift = 51, kContextShift = 35, kInlineShift = 34, kTryShift = 33, kTacticsShift = 32,
              kLayerShift = 16;

// Cascade 5 §6.2: normal UA < User < Author < Animation < important Author < User < UA < Transition.
uint64_t originImportance(CascadeOrigin origin, bool important) {
  switch (origin) {
    case CascadeOrigin::UserAgent: return important ? 7 : 1;
    case CascadeOrigin::User: return important ? 6 : 2;
    case CascadeOrigin::PresentationalHint:
    case CascadeOrigin::Author: return important ? 5 : 3;
    case CascadeOrigin::Animation: return 4;   // animations ignore !important (CSS Animations 1 §3)
    case CascadeOrigin::Transition: return 8;  // transitions always win
  }
  return 3;
}

// For revert (Cascade 5 §7.3.3): rolling back from an origin ignores it and every origin above it.
int originRank(CascadeOrigin o) {
  switch (o) {
    case CascadeOrigin::UserAgent: return 0;
    case CascadeOrigin::User: return 1;
    case CascadeOrigin::PresentationalHint:
    case CascadeOrigin::Author: return 2;
    case CascadeOrigin::Animation: return 3;
    case CascadeOrigin::Transition: return 4;
  }
  return 2;
}

}  // namespace

CascadePriority CascadePriority::make(CascadeOrigin origin, bool important, uint16_t treeContextOrder,
                                      bool isInlineStyle, bool isTryStyle, bool isTryTacticsStyle,
                                      uint16_t layerOrder, uint16_t scopeDistance, uint32_t position) {
  // Cascade 5 §6.1 Context and §6.4 Layers: the order reverses for important declarations.
  const uint16_t context = important ? static_cast<uint16_t>(~treeContextOrder) : treeContextOrder;
  const uint16_t layer = important ? static_cast<uint16_t>(~layerOrder) : layerOrder;
  const uint16_t proximity = static_cast<uint16_t>(0xFFFF - scopeDistance);  // Cascade 6 §2.4: nearer wins
  CascadePriority p;
  p.high = originImportance(origin, important) << kOriginShift | uint64_t(context) << kContextShift |
           uint64_t(isInlineStyle) << kInlineShift | uint64_t(isTryStyle) << kTryShift |
           uint64_t(isTryTacticsStyle) << kTacticsShift | uint64_t(layer) << kLayerShift | proximity;
  p.position = position;
  return p;
}

CascadeOrigin CascadePriority::origin() const {
  switch (high >> kOriginShift) {
    case 1: case 7: return CascadeOrigin::UserAgent;
    case 2: case 6: return CascadeOrigin::User;
    case 4: return CascadeOrigin::Animation;
    case 8: return CascadeOrigin::Transition;
    default: return CascadeOrigin::Author;
  }
}

bool CascadePriority::isImportant() const {
  uint64_t v = high >> kOriginShift;
  return v >= 5 && v <= 7;
}
uint16_t CascadePriority::layerOrder() const { return static_cast<uint16_t>(high >> kLayerShift); }
uint16_t CascadePriority::treeContextOrder() const { return static_cast<uint16_t>(high >> kContextShift); }
bool CascadePriority::isInlineStyle() const { return (high >> kInlineShift) & 1; }

// --- MatchResult ----------------------------------------------------------------------------------------------

void MatchResult::addMatched(const css::CSSPropertyValueSet& properties, CascadeOrigin origin,
                             uint16_t treeContextOrder, bool isInline, uint16_t layerOrder, uint16_t scopeDistance,
                             uint8_t linkMatchType, bool isTryStyle, bool isTryTacticsStyle) {
  const uint32_t position = static_cast<uint32_t>(declarations.size());
  MatchedDeclarations m;
  m.properties = &properties;
  m.priority = CascadePriority::make(origin, false, treeContextOrder, isInline, isTryStyle, isTryTacticsStyle,
                                     layerOrder, scopeDistance, position);
  m.importantPriority = CascadePriority::make(origin, true, treeContextOrder, isInline, isTryStyle,
                                              isTryTacticsStyle, layerOrder, scopeDistance, position);
  m.linkMatchType = linkMatchType;
  m.isInline = isInline;
  declarations.push_back(m);
}

// --- StyleCascade -------------------------------------------------------------------------------------------

namespace {

// CSS Logical 1 §4 (and Writing Modes 4 §6): the physical side or dimension a flow-relative one maps to.
const char* physicalSide(bool block, bool start, const WritingDirectionMode& wm) {
  using gfx::WritingMode;
  const bool ltr = wm.isLtr();
  if (block) {
    switch (wm.writingMode) {
      case WritingMode::HorizontalTb: return start ? "top" : "bottom";
      case WritingMode::VerticalRl: case WritingMode::SidewaysRl: return start ? "right" : "left";
      case WritingMode::VerticalLr: case WritingMode::SidewaysLr: return start ? "left" : "right";
    }
  }
  if (wm.writingMode == WritingMode::HorizontalTb) return start == ltr ? "left" : "right";
  if (wm.writingMode == WritingMode::SidewaysLr) return start == ltr ? "bottom" : "top";
  return start == ltr ? "top" : "bottom";
}

bool replaceOnce(std::string& s, std::string_view from, std::string_view to) {
  size_t i = s.find(from);
  if (i == std::string::npos) return false;
  s.replace(i, from.size(), to);
  return true;
}

css::PropertyId toPhysical(css::PropertyId id, const WritingDirectionMode& wm) {
  std::string name(css::propertyName(id));
  const bool horizontal = wm.isHorizontal();
  bool mapped = false;
  // border-<block>-<inline>-radius (CSS Backgrounds 4 §6.2 logical corners).
  for (const char* b : {"start", "end"}) {
    for (const char* i : {"start", "end"}) {
      std::string corner = std::string("border-") + b + "-" + i + "-radius";
      if (name == corner) {
        const char* bs = physicalSide(true, b[0] == 's', wm);
        const char* is = physicalSide(false, i[0] == 's', wm);
        // Physical corner names put the vertical side first.
        bool blockVertical = horizontal;
        name = std::string("border-") + (blockVertical ? bs : is) + "-" + (blockVertical ? is : bs) + "-radius";
        mapped = true;
      }
    }
  }
  if (!mapped) {
    const struct { const char* from; bool block, start; } kSides[] = {
        {"block-start", true, true}, {"block-end", true, false}, {"inline-start", false, true},
        {"inline-end", false, false}};
    for (const auto& side : kSides) {
      if (replaceOnce(name, side.from, physicalSide(side.block, side.start, wm))) {
        mapped = true;
        break;
      }
    }
    if (mapped && name.starts_with("inset-")) name = name.substr(6);  // inset-block-start -> top
  }
  if (!mapped) {
    if (name == "overflow-block") name = horizontal ? "overflow-y" : "overflow-x", mapped = true;
    else if (name == "overflow-inline") name = horizontal ? "overflow-x" : "overflow-y", mapped = true;
    else if (replaceOnce(name, "inline-size", horizontal ? "width" : "height")) mapped = true;
    else if (replaceOnce(name, "block-size", horizontal ? "height" : "width")) mapped = true;
  }
  if (!mapped) return id;
  css::PropertyId physical = css::propertyIdFromName(std::string_view(name));
  return physical == css::PropertyId::Invalid ? id : physical;
}

bool isFontProperty(css::PropertyId id) { return css::propertyName(id).starts_with("font-"); }

bool lessThan(const css::PropertyId& a, const css::PropertyId& b) {
  return static_cast<uint16_t>(a) < static_cast<uint16_t>(b);
}

}  // namespace

StyleCascade::StyleCascade(StyleResolverState& state) : state_(state) {}
StyleCascade::~StyleCascade() = default;

void StyleCascade::addMatchResult(const MatchResult& result) {
  for (const MatchedDeclarations& m : result.declarations) {
    if (!m.properties) continue;
    for (size_t i = 0; i < m.properties->size(); ++i) {
      const css::CSSPropertyValue& d = m.properties->at(i);
      if (!d.value || d.id == css::PropertyId::Invalid) continue;
      candidates_.push_back({d.id, d.customName, d.value.get(), d.important ? m.importantPriority : m.priority,
                             static_cast<uint32_t>(candidates_.size())});
    }
  }
}

void StyleCascade::addInterpolations(const ActiveInterpolations& list, CascadeOrigin origin) {
  for (const ActiveInterpolation& a : list) {
    if (!a.sample) continue;
    RefPtr<const css::CSSValue> v = a.sample(state_);
    if (!v) continue;
    CascadePriority p = CascadePriority::make(origin, false, 0xFFFF, false, false, false, CascadePriority::kUnlayered,
                                              CascadePriority::kUnscoped, UINT32_MAX);
    candidates_.push_back({a.id, a.customName, v.get(), p, static_cast<uint32_t>(candidates_.size())});
    sampled_.push_back(std::move(v));
  }
}

// Cascade 5 §6: the winner of one property is the candidate with the highest priority (later declaration on ties);
// revert / revert-layer (§7.3.3, §7.3.4) continue with the candidates of lower origins / other layers.
void StyleCascade::applyGroup(std::vector<Candidate>::iterator first, std::vector<Candidate>::iterator last) {
  if (first == last) return;
  const Candidate& any = *first;
  int maxRank = INT_MAX;
  std::vector<uint64_t> skippedLayers;
  const css::CSSValue* winner = nullptr;
  for (auto it = last; it != first && !winner;) {
    --it;
    if (originRank(it->priority.origin()) >= maxRank) continue;
    const uint64_t layerKey = it->priority.high >> kLayerShift;
    if (std::find(skippedLayers.begin(), skippedLayers.end(), layerKey) != skippedLayers.end()) continue;
    if (it->value->kind() == css::CSSValue::Kind::CSSWide) {
      css::CSSWideKeyword kw = it->value->to<css::CSSWideKeywordValue>().keyword();
      if (kw == css::CSSWideKeyword::Revert) {
        maxRank = originRank(it->priority.origin());
        continue;
      }
      if (kw == css::CSSWideKeyword::RevertLayer) {
        skippedLayers.push_back(layerKey);
        continue;
      }
    }
    winner = it->value;
  }
  const css::CSSValue& value = winner ? *winner : css::CSSWideKeywordValue::get(css::CSSWideKeyword::Unset);
  if (any.id == css::PropertyId::Variable) {
    builder::applyCustomProperty(any.customName, state_, value);
  } else {
    builder::applyProperty(any.id, state_, value);
  }
}

// Order of style.md §4: custom properties, high-priority longhands, font-*, line-height, then the rest with
// flow-relative properties mapped to physical ones by the now-known writing mode and direction.
void StyleCascade::apply() {
  auto byPropertyThenPriority = [](const Candidate& a, const Candidate& b) {
    if (a.id != b.id) return lessThan(a.id, b.id);
    if (a.id == css::PropertyId::Variable && !(a.customName == b.customName)) return a.customName < b.customName;
    if (a.priority < b.priority) return true;
    if (b.priority < a.priority) return false;
    return a.sequence < b.sequence;
  };
  std::sort(candidates_.begin(), candidates_.end(), byPropertyThenPriority);
  auto groupEnd = [&](std::vector<Candidate>::iterator it) {
    auto end = it;
    while (end != candidates_.end() && end->id == it->id &&
           (it->id != css::PropertyId::Variable || end->customName == it->customName)) {
      ++end;
    }
    return end;
  };
  auto applyMatching = [&](auto predicate) {
    for (auto it = candidates_.begin(); it != candidates_.end();) {
      auto end = groupEnd(it);
      if (predicate(it->id)) applyGroup(it, end);
      it = end;
    }
  };
  applyMatching([](css::PropertyId id) { return id == css::PropertyId::Variable; });
  static const css::PropertyId kHighPriority[] = {
      css::PropertyId::ColorScheme, css::PropertyId::WritingMode, css::PropertyId::Direction,
      css::PropertyId::TextOrientation, css::PropertyId::WebkitLocale, css::PropertyId::Zoom,
      css::PropertyId::Appearance};
  auto isHigh = [](css::PropertyId id) {
    return std::find(std::begin(kHighPriority), std::end(kHighPriority), id) != std::end(kHighPriority);
  };
  for (css::PropertyId high : kHighPriority) applyMatching([high](css::PropertyId id) { return id == high; });
  applyMatching([](css::PropertyId id) { return id != css::PropertyId::Variable && isFontProperty(id); });
  state_.applyFont();
  applyMatching([](css::PropertyId id) { return id == css::PropertyId::LineHeight; });
  state_.updateLineHeightUnits();

  // CSS Logical 1 §4: map, then re-sort so a logical and its physical counterpart compete in one group.
  const WritingDirectionMode wm = state_.style().style().writingDirection();
  auto isDone = [&](css::PropertyId id) {
    return id == css::PropertyId::Variable || isHigh(id) || isFontProperty(id) || id == css::PropertyId::LineHeight;
  };
  std::erase_if(candidates_, [&](const Candidate& c) { return isDone(c.id); });
  for (Candidate& c : candidates_) c.id = toPhysical(c.id, wm);
  std::sort(candidates_.begin(), candidates_.end(), byPropertyThenPriority);
  applyMatching([&](css::PropertyId id) { return !isDone(id); });
  candidates_.clear();
}

}  // namespace web::style

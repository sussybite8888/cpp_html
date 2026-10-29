// Box alignment keyword mapping (CSS Box Alignment 3 §4-§6).
#include "style/types/flex.h"

namespace web::style {

using css::Keyword;

std::vector<Keyword> alignmentKeywords(const css::CSSValue& v) {
  std::vector<Keyword> out;
  auto one = [&](const css::CSSValue& x) {
    if (x.kind() != css::CSSValue::Kind::Keyword) return false;
    out.push_back(x.to<css::CSSKeywordValue>().keyword());
    return true;
  };
  if (v.kind() == css::CSSValue::Kind::List) {
    for (const auto& item : v.to<css::CSSValueList>().items())
      if (!item || !one(*item)) return {};
    return out;
  }
  return one(v) ? out : std::vector<Keyword>{};
}

namespace {

std::optional<ItemPosition> itemPosition(Keyword k) {
  switch (k) {
    case Keyword::Auto: return ItemPosition::Auto;
    case Keyword::Normal: return ItemPosition::Normal;
    case Keyword::Stretch: return ItemPosition::Stretch;
    case Keyword::Baseline: return ItemPosition::Baseline;
    case Keyword::Center: return ItemPosition::Center;
    case Keyword::Start: return ItemPosition::Start;
    case Keyword::End: return ItemPosition::End;
    case Keyword::SelfStart: return ItemPosition::SelfStart;
    case Keyword::SelfEnd: return ItemPosition::SelfEnd;
    case Keyword::FlexStart: return ItemPosition::FlexStart;
    case Keyword::FlexEnd: return ItemPosition::FlexEnd;
    case Keyword::Left: return ItemPosition::Left;
    case Keyword::Right: return ItemPosition::Right;
    case Keyword::AnchorCenter: return ItemPosition::AnchorCenter;
    default: return std::nullopt;
  }
}

std::optional<ContentPosition> contentPosition(Keyword k) {
  switch (k) {
    case Keyword::Normal: return ContentPosition::Normal;
    case Keyword::Baseline: return ContentPosition::Baseline;
    case Keyword::Center: return ContentPosition::Center;
    case Keyword::Start: return ContentPosition::Start;
    case Keyword::End: return ContentPosition::End;
    case Keyword::FlexStart: return ContentPosition::FlexStart;
    case Keyword::FlexEnd: return ContentPosition::FlexEnd;
    case Keyword::Left: return ContentPosition::Left;
    case Keyword::Right: return ContentPosition::Right;
    default: return std::nullopt;
  }
}

std::optional<ContentDistribution> distribution(Keyword k) {
  switch (k) {
    case Keyword::SpaceBetween: return ContentDistribution::SpaceBetween;
    case Keyword::SpaceAround: return ContentDistribution::SpaceAround;
    case Keyword::SpaceEvenly: return ContentDistribution::SpaceEvenly;
    case Keyword::Stretch: return ContentDistribution::Stretch;
    default: return std::nullopt;
  }
}

Keyword keywordOfItem(ItemPosition p) {
  switch (p) {
    case ItemPosition::Legacy: case ItemPosition::Normal: return Keyword::Normal;
    case ItemPosition::Auto: return Keyword::Auto;
    case ItemPosition::Stretch: return Keyword::Stretch;
    case ItemPosition::Baseline: case ItemPosition::LastBaseline: return Keyword::Baseline;
    case ItemPosition::Center: return Keyword::Center;
    case ItemPosition::Start: return Keyword::Start;
    case ItemPosition::End: return Keyword::End;
    case ItemPosition::SelfStart: return Keyword::SelfStart;
    case ItemPosition::SelfEnd: return Keyword::SelfEnd;
    case ItemPosition::FlexStart: return Keyword::FlexStart;
    case ItemPosition::FlexEnd: return Keyword::FlexEnd;
    case ItemPosition::Left: return Keyword::Left;
    case ItemPosition::Right: return Keyword::Right;
    case ItemPosition::AnchorCenter: return Keyword::AnchorCenter;
  }
  return Keyword::Normal;
}

Keyword keywordOfContent(ContentPosition p) {
  switch (p) {
    case ContentPosition::Normal: return Keyword::Normal;
    case ContentPosition::Baseline: case ContentPosition::LastBaseline: return Keyword::Baseline;
    case ContentPosition::Center: return Keyword::Center;
    case ContentPosition::Start: return Keyword::Start;
    case ContentPosition::End: return Keyword::End;
    case ContentPosition::FlexStart: return Keyword::FlexStart;
    case ContentPosition::FlexEnd: return Keyword::FlexEnd;
    case ContentPosition::Left: return Keyword::Left;
    case ContentPosition::Right: return Keyword::Right;
  }
  return Keyword::Normal;
}

}  // namespace

// Align 3 §6.1: [ normal | stretch | <baseline-position> | [ <overflow-position>? <self-position> ] ] plus
// `auto`, `anchor-center` and the justify-items forms `legacy` and `legacy && [ left | right | center ]`.
std::optional<SelfAlignment> selfAlignmentFromKeywords(const std::vector<Keyword>& k) {
  SelfAlignment a;
  size_t i = 0;
  if (k.empty() || k.size() > 3) return std::nullopt;
  if (k[0] == Keyword::Last) {   // `last baseline`
    if (k.size() != 2 || k[1] != Keyword::Baseline) return std::nullopt;
    a.position = ItemPosition::LastBaseline;
    return a;
  }
  if (k[0] == Keyword::Legacy || (k.size() == 2 && k[1] == Keyword::Legacy)) {
    if (k.size() == 1) { a.position = ItemPosition::Legacy; return a; }
    if (k.size() != 2) return std::nullopt;
    Keyword arg = k[0] == Keyword::Legacy ? k[1] : k[0];
    if (arg != Keyword::Left && arg != Keyword::Right && arg != Keyword::Center) return std::nullopt;
    a.position = *itemPosition(arg);
    a.legacy = true;
    return a;
  }
  if (k[0] == Keyword::Safe || k[0] == Keyword::Unsafe) {
    a.overflow = k[0] == Keyword::Safe ? OverflowAlignment::Safe : OverflowAlignment::Unsafe;
    i = 1;
  }
  if (k.size() != i + 1) return std::nullopt;
  auto p = itemPosition(k[i]);
  if (!p) return std::nullopt;
  // The overflow modifier only applies to <self-position>.
  if (i == 1 && (*p == ItemPosition::Auto || *p == ItemPosition::Normal || *p == ItemPosition::Stretch ||
                 *p == ItemPosition::Baseline || *p == ItemPosition::AnchorCenter)) {
    if (*p != ItemPosition::AnchorCenter) return std::nullopt;
  }
  a.position = *p;
  return a;
}

// Align 3 §5: normal | <baseline-position> | <content-distribution> | <overflow-position>? <content-position>.
std::optional<ContentAlignment> contentAlignmentFromKeywords(const std::vector<Keyword>& k) {
  ContentAlignment a;
  size_t i = 0;
  if (k.empty() || k.size() > 2) return std::nullopt;
  if (k[0] == Keyword::Last) {
    if (k.size() != 2 || k[1] != Keyword::Baseline) return std::nullopt;
    a.position = ContentPosition::LastBaseline;
    return a;
  }
  if (k[0] == Keyword::Safe || k[0] == Keyword::Unsafe) {
    a.overflow = k[0] == Keyword::Safe ? OverflowAlignment::Safe : OverflowAlignment::Unsafe;
    i = 1;
  }
  if (k.size() != i + 1) return std::nullopt;
  if (auto d = distribution(k[i])) {
    if (i == 1) return std::nullopt;
    a.distribution = *d;
    return a;
  }
  auto p = contentPosition(k[i]);
  if (!p || (i == 1 && (*p == ContentPosition::Normal || *p == ContentPosition::Baseline))) return std::nullopt;
  a.position = *p;
  return a;
}

std::vector<Keyword> selfAlignmentKeywords(const SelfAlignment& a) {
  std::vector<Keyword> out;
  if (a.legacy) {
    out.push_back(Keyword::Legacy);
    out.push_back(keywordOfItem(a.position));
    return out;
  }
  if (a.position == ItemPosition::LastBaseline) return {Keyword::Last, Keyword::Baseline};
  if (a.overflow != OverflowAlignment::Default) out.push_back(a.overflow == OverflowAlignment::Safe ? Keyword::Safe : Keyword::Unsafe);
  out.push_back(keywordOfItem(a.position));
  return out;
}

std::vector<Keyword> contentAlignmentKeywords(const ContentAlignment& a) {
  std::vector<Keyword> out;
  if (a.position == ContentPosition::LastBaseline) return {Keyword::Last, Keyword::Baseline};
  if (a.overflow != OverflowAlignment::Default) out.push_back(a.overflow == OverflowAlignment::Safe ? Keyword::Safe : Keyword::Unsafe);
  switch (a.distribution) {
    case ContentDistribution::SpaceBetween: out.push_back(Keyword::SpaceBetween); return out;
    case ContentDistribution::SpaceAround: out.push_back(Keyword::SpaceAround); return out;
    case ContentDistribution::SpaceEvenly: out.push_back(Keyword::SpaceEvenly); return out;
    case ContentDistribution::Stretch: out.push_back(Keyword::Stretch); return out;
    case ContentDistribution::Default: break;
  }
  out.push_back(keywordOfContent(a.position));
  return out;
}

}  // namespace web::style

// Computed flexbox / box-alignment values (CSS Flexbox 1, CSS Box Alignment 3 §4-§8) and the legacy -webkit-box
// helpers. Owned by props-layout; consumed by layout-flex, layout-grid and the block algorithms.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "css/values/css_value.h"
#include "style/style_types.h"

namespace web::style {

// <self-position> and the other values of align-self / justify-self / align-items / justify-items (Align 3 §6.1).
enum class ItemPosition : uint8_t {
  Legacy,       // `legacy` alone: the initial justify-items; computes like `normal` for serialization
  Auto, Normal, Stretch, Baseline, LastBaseline, Center, Start, End, SelfStart, SelfEnd, FlexStart, FlexEnd, Left,
  Right, AnchorCenter
};
// <overflow-position> (Align 3 §4.4).
enum class OverflowAlignment : uint8_t { Default, Unsafe, Safe };

struct SelfAlignment {
  ItemPosition position = ItemPosition::Auto;
  OverflowAlignment overflow = OverflowAlignment::Default;
  bool legacy = false;   // `legacy left|right|center` (justify-items): the position is the legacy keyword's argument
  static SelfAlignment of(ItemPosition p) { return {p, OverflowAlignment::Default, false}; }
  bool isAuto() const { return position == ItemPosition::Auto; }
  bool isNormalLike() const { return position == ItemPosition::Normal || position == ItemPosition::Legacy; }
  bool isBaseline() const { return position == ItemPosition::Baseline || position == ItemPosition::LastBaseline; }
  bool operator==(const SelfAlignment&) const = default;
};

// <content-position> / <content-distribution> of align-content / justify-content (Align 3 §5.1-§5.2).
enum class ContentPosition : uint8_t { Normal, Baseline, LastBaseline, Center, Start, End, FlexStart, FlexEnd, Left, Right };
enum class ContentDistribution : uint8_t { Default, SpaceBetween, SpaceAround, SpaceEvenly, Stretch };

struct ContentAlignment {
  ContentPosition position = ContentPosition::Normal;
  ContentDistribution distribution = ContentDistribution::Default;
  OverflowAlignment overflow = OverflowAlignment::Default;
  bool isNormal() const {
    return position == ContentPosition::Normal && distribution == ContentDistribution::Default;
  }
  bool operator==(const ContentAlignment&) const = default;
};

// The keywords of a specified alignment value (a keyword or a space list of keywords) in source order; empty when
// the value holds anything else.
std::vector<css::Keyword> alignmentKeywords(const css::CSSValue&);
// Parse the keyword list of a normalized align-self / align-items / justify-* value (nullopt: not a valid value).
std::optional<SelfAlignment> selfAlignmentFromKeywords(const std::vector<css::Keyword>&);
std::optional<ContentAlignment> contentAlignmentFromKeywords(const std::vector<css::Keyword>&);
// The keywords Chrome serializes for a computed value (getComputedStyle form).
std::vector<css::Keyword> selfAlignmentKeywords(const SelfAlignment&);
std::vector<css::Keyword> contentAlignmentKeywords(const ContentAlignment&);

// Used flex-start / main axis helpers for layout-flex (Flexbox 1 §5.1).
enum class FlexDirectionKind : uint8_t { Row, RowReverse, Column, ColumnReverse };

}  // namespace web::style

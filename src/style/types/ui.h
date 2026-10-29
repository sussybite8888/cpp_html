// UI computed values (CSS Basic UI 4, CSS Color Adjust 1, View Transitions 1, Compat). Owned by
// props-effects-animation.
#pragma once

#include <optional>
#include <vector>

#include "style/style_types.h"

namespace web::style {

// caret-color / accent-color: auto | <color> (Basic UI 4 §5.1, §5.4).
struct AutoColor {
  bool isAuto = true;
  StyleColor color;
  bool operator==(const AutoColor&) const = default;
};

// cursor: [ <url> [<x> <y>]? , ]* <keyword> (Basic UI 4 §6.1).
struct CursorImage {
  RefPtr<const css::CSSValue> image;      // the computed url() / image-set() value (absolute URLs)
  std::optional<std::pair<float, float>> hotspot;
  bool operator==(const CursorImage& o) const { return css::valuesEqual(image.get(), o.image.get()) && hotspot == o.hotspot; }
};
struct CursorList {
  std::vector<CursorImage> images;
  css::Keyword keyword = css::Keyword::Auto;
  bool operator==(const CursorList&) const = default;
};

// color-scheme: normal | [ light | dark | <custom-ident> ]+ && only? (Color Adjust 1 §2).
struct ColorSchemeList {
  std::vector<AtomicString> schemes;     // empty = normal; in specified order, `only` excluded
  bool only = false;
  bool allowsLight() const;
  bool allowsDark() const;
  bool operator==(const ColorSchemeList&) const = default;
};

struct ViewTransitionName {   // view-transition-name: none | <custom-ident> | match-element
  enum class Kind : uint8_t { None, MatchElement, Ident } kind = Kind::None;
  AtomicString name;
  bool operator==(const ViewTransitionName&) const = default;
};

// dynamic-range-limit (Color HDR 1): a mix of standard / constrained / no-limit, as fractions summing to 1.
struct DynamicRangeLimit {
  float standard = 0, constrained = 0, noLimit = 1;
  bool operator==(const DynamicRangeLimit&) const = default;
};

// -webkit-box-reflect: none | <direction> <offset>? <mask>? (Chrome compat).
struct BoxReflection {
  bool none = true;
  enum class Direction : uint8_t { Above, Below, Left, Right } direction = Direction::Below;
  Length offset = Length::fixed(0);
  RefPtr<const css::CSSValue> mask;      // computed <'border-image'>-style mask (image slice outset...) or null
  bool operator==(const BoxReflection& o) const {
    return none == o.none && direction == o.direction && offset == o.offset && css::valuesEqual(mask.get(), o.mask.get());
  }
};

// overlay: none | auto (Popover / Position 4): the element is promoted to the top layer.
// touch-action bits (Pointer Events 2 §10.1 / Compat Standard): the allowed panning / zooming.
enum TouchActionBits : uint8_t {
  kTouchPanLeft = 1, kTouchPanRight = 2, kTouchPanUp = 4, kTouchPanDown = 8, kTouchPinchZoom = 16,
  kTouchPanX = kTouchPanLeft | kTouchPanRight, kTouchPanY = kTouchPanUp | kTouchPanDown,
  kTouchManipulation = kTouchPanX | kTouchPanY | kTouchPinchZoom, kTouchAuto = kTouchManipulation | 32, kTouchNone = 0
};

// will-change (CSS Will Change 1 §2): the properties that may change and the derived stacking-context bits.
struct WillChange {
  std::vector<AtomicString> properties;  // in specified order (property names or custom idents)
  bool contents = false, scrollPosition = false;
  bool createsStackingContext = false;   // §2.1: a listed property that would create one if non-initial
  bool createsContainingBlock = false;   // transform, perspective, filter...: containing block for fixed/absolute
  bool operator==(const WillChange&) const = default;
};

}  // namespace web::style

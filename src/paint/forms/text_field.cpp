// Text fields (HTML §15.5.1 "The input element as a text entry control", §15.5.9 textarea; Chrome's NativeThemeBase
// PaintTextField): the 1px #767676 frame with Chrome's corner cut and the field background replace the UA's 2px inset border
// while the author has styled neither. Date and time fields draw the same frame plus the picker icon.
#include <algorithm>
#include <cmath>

#include "dom/element.h"
#include "html/elements/forms/html_input_element.h"
#include "paint/forms/theme.h"

namespace web::paint::forms {

namespace {

// CSS UI 4 §6.1 resize on a textarea: Chrome's two diagonal strokes in the bottom-right corner, one pixel wide.
void paintResizeHandle(const Control& c, const gfx::Rect& r) {
  const gfx::Color color = gfx::Color::fromRGBA8(102, 102, 102);
  DisplayListBuilder& b = c.builder();
  auto dot = [&](float x, float y) { b.fillRect(gfx::Rect(x, y, 1, 1), gfx::Paint::solid(color)); };
  for (int i = 0; i < 7; ++i) dot(r.right() - 10 + i, r.bottom() - 4 - i);
  for (int i = 0; i < 3; ++i) dot(r.right() - 6 + i, r.bottom() - 4 - i);
}

// The picker indicator of date and time fields: Chrome's calendar_icon.svg and time_icon.svg (html.css), which are CSS
// background images; drawn from the host box, 5px (calendar) or 11px (clock) from its right edge. Hidden when the field
// is disabled or read-only.
void paintPickerIcon(const Control& c, const html::HTMLInputElement& input, const gfx::Rect& r) {
  using T = html::forms::InputType;
  DisplayListBuilder& b = c.builder();
  const gfx::Color half = gfx::Color::fromRGBA8(0, 0, 0, 128), full = gfx::Color::black();
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  auto mirror = [&](float x, float w) { return rtl ? r.x + (r.right() - x - w - r.x) + 0.f : x; };
  if (input.inputType() == T::Time) {
    const float cx = rtl ? r.x + 10.8f : r.right() - 10.8f, cy = r.y + r.height / 2 - 0.2f;
    gfx::StrokeStyle ring;
    ring.width = 1.5f;
    gfx::Path circle;
    circle.addEllipse(gfx::Rect(cx - 5.2f, cy - 5.2f, 10.4f, 10.4f));
    b.strokePath(std::move(circle), ring, gfx::Paint::solid(gfx::Color::fromRGBA8(32, 32, 32)));
    gfx::Path hands;
    hands.moveTo({cx - 0.5f, cy - 2.8f});
    hands.lineTo({cx - 0.5f, cy});
    hands.lineTo({cx + 2.2f, cy + 1.2f});
    gfx::StrokeStyle hand;
    hand.width = 1.2f;
    hand.join = gfx::LineJoin::Round;
    b.strokePath(std::move(hands), hand, gfx::Paint::solid(gfx::Color::fromRGBA8(32, 32, 32)));
    return;
  }
  const float x0 = mirror(r.right() - 16, 11), y0 = r.y + 4;
  gfx::Path wall;
  wall.addRect(gfx::Rect(x0, y0 + 1, 11, 11));
  gfx::Path hole;
  hole.addRect(gfx::Rect(x0 + 2, y0 + 4, 7, 6));
  wall.addPath(hole);
  b.fillPath(std::move(wall), gfx::FillRule::EvenOdd, gfx::Paint::solid(half));
  b.fillRect(gfx::Rect(x0 + 1, y0 + 1, 9, 3), gfx::Paint::solid(full));
  b.fillRect(gfx::Rect(x0 + 2, y0, 1, 1), gfx::Paint::solid(half));
  b.fillRect(gfx::Rect(x0 + 8, y0, 1, 1), gfx::Paint::solid(half));
}

// html.css: the search field's cancel button (-webkit-search-cancel-button) and a number field's spin buttons
// (-webkit-inner-spin-button) are opacity 0 until the field is hovered or focused; drawn from the host box (Chrome 156 pixels).
void paintSearchCancel(const Control& c, const gfx::Rect& r) {
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  const float cx = rtl ? r.x + 11.5f : r.right() - 11.5f, cy = r.y + r.height / 2;
  gfx::Path x;
  x.moveTo({cx - 3.8f, cy - 3.8f});
  x.lineTo({cx + 3.8f, cy + 3.8f});
  x.moveTo({cx + 3.8f, cy - 3.8f});
  x.lineTo({cx - 3.8f, cy + 3.8f});
  gfx::StrokeStyle stroke;
  stroke.width = 1.7f;
  c.builder().strokePath(std::move(x), stroke, gfx::Paint::solid(gfx::Color::fromRGBA8(51, 86, 147)));
}

void paintSpinButtons(const Control& c, const gfx::Rect& r) {
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  DisplayListBuilder& b = c.builder();
  const float x0 = rtl ? r.x + 2 : r.right() - 19, cx = rtl ? r.x + 11.5f : r.right() - 11.5f;
  b.fillRect(gfx::Rect(x0, r.y + 3, 17, r.height - 7), gfx::Paint::solid(gfx::Color::fromRGBA8(241, 241, 241)));
  const gfx::Color ink = gfx::Color::fromRGBA8(80, 80, 80);
  gfx::Path up;
  up.moveTo({cx - 3.5f, r.y + 9.f});
  up.lineTo({cx + 3.5f, r.y + 9.f});
  up.lineTo({cx, r.y + 5.f});
  up.close();
  gfx::Path down;
  down.moveTo({cx - 3.5f, r.y + 11.f});
  down.lineTo({cx + 3.5f, r.y + 11.f});
  down.lineTo({cx, r.y + 15.f});
  down.close();
  b.fillPath(std::move(up), gfx::FillRule::NonZero, gfx::Paint::solid(ink));
  b.fillPath(std::move(down), gfx::FillRule::NonZero, gfx::Paint::solid(ink));
}

bool isDateLike(html::forms::InputType t) {
  using T = html::forms::InputType;
  return t == T::Date || t == T::Month || t == T::Week || t == T::DatetimeLocal || t == T::Time;
}

}  // namespace

bool paintTextField(const Control& c) {
  using namespace theme;
  const style::ComputedStyle& s = c.style;
  const bool isTextarea = c.element && c.element->localName() == "textarea";
  const gfx::Color expectedBorder = c.disabled ? kDisabledBorder : kBorder;
  const gfx::Color expectedFill = c.disabled ? kDisabledCssFill : kField;
  bool styled = !hasUaBackground(s, expectedFill) || hasBorderRadius(s);
  if (isTextarea) {
    const gfx::Color current = s.color().resolve(gfx::Color::black());
    auto thin = [&](float w, style::EBorderStyle st, const style::StyleColor& col) {
      const gfx::Color k = col.resolve(current);
      return w == 1 && st == style::EBorderStyle::Solid && std::abs(k.r - expectedBorder.r) < 0.012f && std::abs(k.a - expectedBorder.a) < 0.012f;
    };
    styled = styled || !thin(s.borderTopWidth(), s.borderTopStyle(), s.borderTopColor()) ||
             !thin(s.borderRightWidth(), s.borderRightStyle(), s.borderRightColor()) ||
             !thin(s.borderBottomWidth(), s.borderBottomStyle(), s.borderBottomColor()) ||
             !thin(s.borderLeftWidth(), s.borderLeftStyle(), s.borderLeftColor());
  } else {
    styled = styled || !hasUaBorder(s, expectedBorder, false);
  }
  if (styled) return false;   // BoxPainter draws the author's box
  gfx::Color border = expectedBorder;
  if (!c.disabled) border = c.focused ? kAccent : c.hovered ? kHoverBorder : kBorder;
  if (c.focused && !c.disabled) border = kBorder;   // the focus ring is the outline's, the frame keeps its color
  paintCrispField(c, c.rect, border, c.disabled ? kDisabledFill : kField);
  if (const auto* input = dynamic_cast<const html::HTMLInputElement*>(c.element))
    if (isDateLike(input->inputType()) && !c.disabled && input->isMutable()) paintPickerIcon(c, *input, c.rect);
  if (const auto* input = dynamic_cast<const html::HTMLInputElement*>(c.element))
    if ((c.hovered || c.focused) && !c.disabled && input->isMutable()) {
      if (input->inputType() == html::forms::InputType::Search && !input->value().isEmpty()) paintSearchCancel(c, c.rect);
      else if (input->inputType() == html::forms::InputType::Number) paintSpinButtons(c, c.rect);
    }
  if (isTextarea && s.resize() != style::EResize::None) paintResizeHandle(c, c.rect);
  return true;
}

}  // namespace web::paint::forms

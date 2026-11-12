// Checkboxes and radio buttons (HTML §15.5.3-§15.5.4 rendering of checkbox and radio; Chrome's NativeThemeBase::PaintCheckbox
// and PaintRadio). Author backgrounds and borders do not switch the theme off for these (Blink's LayoutTheme: they are never
// "styled"); width and height scale the mark. Shapes are fitted to Chrome 156 at 13px and 30px.
#include <algorithm>
#include <cmath>

#include "dom/element.h"
#include "html/elements/forms/html_input_element.h"
#include "paint/forms/theme.h"

namespace web::paint::forms {

namespace {

gfx::Path circle(gfx::Point center, float radius) {
  gfx::Path p;
  p.addEllipse(gfx::Rect(center.x - radius, center.y - radius, 2 * radius, 2 * radius));
  return p;
}

gfx::RoundedRect rounded(const gfx::Rect& r, float radius) {
  gfx::RoundedRect rr;
  rr.rect = r;
  rr.topLeft = rr.topRight = rr.bottomRight = rr.bottomLeft = gfx::Size(radius, radius);
  return rr;
}

const gfx::Color kDisabledMark = gfx::Color::fromRGBA8(255, 255, 255, 153);

}  // namespace

bool paintCheckbox(const Control& c, bool radio) {
  using namespace theme;
  const auto* input = dynamic_cast<const html::HTMLInputElement*>(c.element);
  const bool checked = input && input->checked();
  const bool indeterminate = !radio && input && input->indeterminate();
  const bool filled = checked || indeterminate;
  paintOuterShadow(c);
  DisplayListBuilder& b = c.builder();
  // The mark is drawn in the largest square inside the box, centered.
  const float size = std::min(c.rect.width, c.rect.height);
  if (size <= 0) return true;
  const gfx::Rect box(c.rect.x + (c.rect.width - size) / 2, c.rect.y + (c.rect.height - size) / 2, size, size);
  const float k = size / 13.f;
  const gfx::Color back = c.disabled ? kDisabledFill : kField;
  const gfx::Color border = borderColorOf(c);
  const gfx::Color accent = accentOf(c);
  if (!radio) {
    const float r = 2;   // the corner radius does not scale with the box
    b.fillRoundedRect(rounded(box, r), gfx::Paint::solid(back));
    if (filled) {
      b.fillRoundedRect(rounded(box, r), gfx::Paint::solid(accent));
      const gfx::Color mark = c.disabled ? kDisabledMark : onAccentOf(accent);
      if (indeterminate) {
        // A dash: 8.2 x 2 in the 13px box, centered.
        b.fillRoundedRect(rounded(gfx::Rect(box.x + (13 - 8.2f) / 2 * k, box.y + 5.5f * k, 8.2f * k, 2 * k), 1 * k), gfx::Paint::solid(mark));
      } else {
        gfx::Path check;
        check.moveTo({box.x + 3.27f * k, box.y + 7.23f * k});
        check.lineTo({box.x + 5.17f * k, box.y + 9.17f * k});
        check.lineTo({box.x + 9.77f * k, box.y + 3.42f * k});
        gfx::StrokeStyle stroke;
        stroke.width = 2.1f * k;
        stroke.cap = gfx::LineCap::Round;
        stroke.join = gfx::LineJoin::Round;
        b.strokePath(std::move(check), stroke, gfx::Paint::solid(mark));
      }
    } else {
      gfx::Path ring = rounded(box, r).toPath();
      gfx::RoundedRect inner = rounded(gfx::Rect(box.x + 1, box.y + 1, std::max(0.f, box.width - 2), std::max(0.f, box.height - 2)), r - 1);
      ring.addPath(inner.toPath());
      b.fillPath(std::move(ring), gfx::FillRule::EvenOdd, gfx::Paint::solid(border));
    }
    return true;
  }
  // Radio: the ring is a little thinner and inside the box than the nominal 1px (fitted to Chrome 156).
  const gfx::Point center(box.x + size / 2, box.y + size / 2);
  const float outer = size / 2 - 0.15f, inner = outer - 0.85f;
  b.fillPath(circle(center, outer), gfx::FillRule::NonZero, gfx::Paint::solid(back));
  gfx::Path ring = circle(center, outer);
  ring.addPath(circle(center, inner));
  b.fillPath(std::move(ring), gfx::FillRule::EvenOdd, gfx::Paint::solid(checked ? accent : border));
  if (checked) b.fillPath(circle(center, 4.f * k), gfx::FillRule::NonZero, gfx::Paint::solid(accent));
  return true;
}

}  // namespace web::paint::forms

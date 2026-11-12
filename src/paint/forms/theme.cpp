#include "paint/forms/theme.h"

#include <algorithm>
#include <cmath>

#include "dom/element.h"
#include "paint/box/shadow_painter.h"

namespace web::paint::forms {

gfx::Color accentOf(const Control& c) {
  if (c.disabled) return theme::kDisabledAccent;
  const style::AutoColor& accent = c.style.accentColor();
  if (!accent.isAuto) {
    const gfx::Color color = accent.color.resolve(c.currentColor());
    if (c.active) return gfx::Color(color.r * 0.75f, color.g * 0.75f, color.b * 0.75f, color.a);
    if (c.hovered) return gfx::Color(color.r * 0.87f, color.g * 0.87f, color.b * 0.87f, color.a);
    return color;
  }
  return c.active ? theme::kPressedAccent : c.hovered ? theme::kHoverAccent : theme::kAccent;
}

// Relative luminance of sRGB (WCAG 2.x); a light accent takes a dark mark.
gfx::Color onAccentOf(gfx::Color accent) {
  auto lin = [](float v) { return v <= 0.03928f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
  const float luminance = 0.2126f * lin(accent.r) + 0.7152f * lin(accent.g) + 0.0722f * lin(accent.b);
  return luminance > 0.5f ? gfx::Color::black() : gfx::Color::white();
}

gfx::Color borderColorOf(const Control& c) {
  if (c.disabled) return theme::kDisabledBorder;
  if (c.active) return theme::kPressedBorder;
  if (c.hovered) return theme::kHoverBorder;
  return theme::kBorder;
}

void paintCrispField(const Control& c, const gfx::Rect& r, gfx::Color border, gfx::Color fill) {
  if (r.width < 2 || r.height < 2) return;
  DisplayListBuilder& b = c.builder();
  if (!fill.isTransparent()) {
    gfx::Path path;
    path.addRect(gfx::Rect(r.x + 1, r.y, r.width - 2, r.height));
    path.addRect(gfx::Rect(r.x, r.y + 1, r.width, r.height - 2));
    // The two rects overlap; the union is filled once by the non-zero rule so translucent fills do not double up.
    b.fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(fill));
  }
  if (border.isTransparent()) return;
  gfx::Path frame;
  frame.addRect(gfx::Rect(r.x + 1, r.y, r.width - 2, 1));
  frame.addRect(gfx::Rect(r.x + 1, r.bottom() - 1, r.width - 2, 1));
  frame.addRect(gfx::Rect(r.x, r.y + 1, 1, r.height - 2));
  frame.addRect(gfx::Rect(r.right() - 1, r.y + 1, 1, r.height - 2));
  b.fillPath(std::move(frame), gfx::FillRule::NonZero, gfx::Paint::solid(border));
}

void paintRoundedBox(const Control& c, const gfx::Rect& r, float radius, gfx::Color border, gfx::Color fill) {
  if (r.width <= 0 || r.height <= 0) return;
  DisplayListBuilder& b = c.builder();
  gfx::RoundedRect outer;
  outer.rect = r;
  outer.topLeft = outer.topRight = outer.bottomRight = outer.bottomLeft = gfx::Size(radius, radius);
  if (!fill.isTransparent() || !border.isTransparent()) {
    // The border ring is the outer shape minus the inner one, so a translucent border (disabled controls) blends once with
    // what is below and the fill shows inside the ring only.
    gfx::RoundedRect inner;
    inner.rect = gfx::Rect(r.x + 1, r.y + 1, std::max(0.f, r.width - 2), std::max(0.f, r.height - 2));
    const float ri = std::max(0.f, radius - 1);
    inner.topLeft = inner.topRight = inner.bottomRight = inner.bottomLeft = gfx::Size(ri, ri);
    if (!fill.isTransparent()) b.fillRoundedRect(inner, gfx::Paint::solid(fill));
    if (!border.isTransparent()) {
      gfx::Path ring = outer.toPath();
      ring.addPath(inner.toPath());
      b.fillPath(std::move(ring), gfx::FillRule::EvenOdd, gfx::Paint::solid(border));
    }
  }
}

void paintOuterShadow(const Control& c) {
  box::paintOuterShadows(c.ctx, c.style, c.geometry, c.currentColor());
}

namespace {
// Colors computed from CSS differ from the theme's byte values by rounding (rgba(.., 0.3) is 77/255 + 0.0039).
bool closeTo(gfx::Color a, gfx::Color b) {
  return std::abs(a.r - b.r) < 0.012f && std::abs(a.g - b.g) < 0.012f && std::abs(a.b - b.b) < 0.012f && std::abs(a.a - b.a) < 0.012f;
}
}  // namespace

bool hasUaBorder(const style::ComputedStyle& s, gfx::Color expected, bool allowOutset, std::optional<gfx::Color> alternative) {
  const gfx::Color current = s.color().resolve(gfx::Color::black());
  auto side = [&](float width, style::EBorderStyle style, const style::StyleColor& color) {
    if (width != 2) return false;
    if (style != style::EBorderStyle::Inset && !(allowOutset && style == style::EBorderStyle::Outset)) return false;
    const gfx::Color resolved = color.resolve(current);
    return closeTo(resolved, expected) || (alternative && closeTo(resolved, *alternative));
  };
  return side(s.borderTopWidth(), s.borderTopStyle(), s.borderTopColor()) &&
         side(s.borderRightWidth(), s.borderRightStyle(), s.borderRightColor()) &&
         side(s.borderBottomWidth(), s.borderBottomStyle(), s.borderBottomColor()) &&
         side(s.borderLeftWidth(), s.borderLeftStyle(), s.borderLeftColor());
}

bool hasBorderRadius(const style::ComputedStyle& s) {
  for (const style::LengthSize* r : {&s.borderTopLeftRadius(), &s.borderTopRightRadius(), &s.borderBottomRightRadius(), &s.borderBottomLeftRadius()})
    if (!r->width.isZero() || !r->height.isZero()) return true;
  return false;
}

bool hasUaBackground(const style::ComputedStyle& s, gfx::Color expected) {
  if (!s.backgroundImage().items.empty())
    for (const RefPtr<style::StyleImage>& image : s.backgroundImage().items)
      if (image) return false;
  return closeTo(s.backgroundColor().resolve(s.color().resolve(gfx::Color::black())), expected);
}

}  // namespace web::paint::forms

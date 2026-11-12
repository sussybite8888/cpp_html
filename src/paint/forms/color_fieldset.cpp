// <input type=color> (HTML §15.5.5 "The input element as a color well") and <fieldset> (HTML §15.5.14).
#include <algorithm>

#include "dom/element.h"
#include "html/elements/forms/html_input_element.h"
#include "layout/forms/fieldset_layout.h"
#include "paint/box/background_painter.h"
#include "paint/box/border_image.h"
#include "paint/box/border_painter.h"
#include "paint/box/shadow_painter.h"
#include "paint/forms/theme.h"
#include "paint/painters.h"

namespace web::paint::forms {

namespace {

css::Keyword keywordOf(style::EBorderStyle s) {
  switch (s) {
    case style::EBorderStyle::None: return css::Keyword::None;
    case style::EBorderStyle::Hidden: return css::Keyword::Hidden;
    case style::EBorderStyle::Dotted: return css::Keyword::Dotted;
    case style::EBorderStyle::Dashed: return css::Keyword::Dashed;
    case style::EBorderStyle::Solid: return css::Keyword::Solid;
    case style::EBorderStyle::Double: return css::Keyword::Double;
    case style::EBorderStyle::Groove: return css::Keyword::Groove;
    case style::EBorderStyle::Ridge: return css::Keyword::Ridge;
    case style::EBorderStyle::Inset: return css::Keyword::Inset;
    case style::EBorderStyle::Outset: return css::Keyword::Outset;
  }
  return css::Keyword::None;
}

// A color well's value is a valid simple color ("#rrggbb", HTML §4.10.5.1.15); anything else shows black.
gfx::Color wellColor(const dom::Element* element) {
  const auto* input = dynamic_cast<const html::HTMLInputElement*>(element);
  const std::string value = input ? input->value().toUtf8() : std::string();
  if (value.size() != 7 || value[0] != '#') return gfx::Color::black();
  int rgb[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 2; ++j) {
      const char ch = value[1 + 2 * i + j];
      int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
      if (digit < 0) return gfx::Color::black();
      rgb[i] = rgb[i] * 16 + digit;
    }
  }
  return gfx::Color::fromRGBA8(rgb[0], rgb[1], rgb[2]);
}

}  // namespace

// html.css: the well is a 50x27 button (1px border, 1px 2px padding) around a swatch wrapper with 4px 2px of padding whose
// swatch has a 1px #777777 border; the theme paints the button, the swatch is the shadow tree's box. The swatch is drawn
// here too, from the content box, so the well also paints while the shadow boxes are not laid out.
bool paintColorWell(const Control& c) {
  using namespace theme;
  const style::ComputedStyle& s = c.style;
  const gfx::Color expectedBorder = c.disabled ? kDisabledBorder : kBorder;
  const bool styled = !hasUaBackground(s, c.disabled ? kDisabledCssFill : kButtonFill) ||
                      s.borderTopWidth() != 1 || s.borderTopStyle() != style::EBorderStyle::Solid;
  (void)expectedBorder;
  if (styled) BoxPainter::paint(c.fragment, c.offset, PaintPhase::BlockBackground, c.ctx);
  else if (c.disabled) paintRoundedBox(c, c.rect, 3, kDisabledButtonBorder, gfx::Color::fromRGBA8(238, 238, 238));
  else paintRoundedBox(c, c.rect, 3, c.hovered ? kHoverBorder : kBorder, c.hovered ? kHoverButtonFill : kButtonFill);
  const layout::PhysicalRect content = c.fragment.contentBoxRect();
  const gfx::Rect swatch(c.offset.left.toFloat() + content.x().toFloat() + 2, c.offset.top.toFloat() + content.y().toFloat() + 4,
                         content.width().toFloat() - 4, content.height().toFloat() - 8);
  if (swatch.width <= 2 || swatch.height <= 2) return true;
  const gfx::Rect snapped = gfx::Rect::fromEdges(std::round(swatch.x), std::round(swatch.y), std::round(swatch.right()), std::round(swatch.bottom()));
  c.builder().fillRect(snapped, gfx::Paint::solid(gfx::Color::fromRGBA8(119, 119, 119)));
  c.builder().fillRect(gfx::Rect(snapped.x + 1, snapped.y + 1, snapped.width - 2, snapped.height - 2), gfx::Paint::solid(wellColor(c.element)));
  return true;
}

// HTML §15.5.14: the block-start border of a fieldset is interrupted where the rendered legend sits (Blink's
// FieldsetPainter::PaintBoxDecorationBackground: the legend's border box is clipped out of the border, not of the background).
bool paintFieldset(const Control& c) {
  const auto* data = dynamic_cast<const layout::FieldsetFragmentData*>(c.fragment.extensionData());
  if (!data || !data->hasLegend) return false;
  const style::ComputedStyle& s = c.style;
  if (s.visibility() != style::EVisibility::Visible) return true;
  // The decorations start where the block-start border does, half way down the legend (FieldsetFragmentData).
  box::BoxGeometry g = c.geometry;
  const float drop = std::round(c.offset.top.toFloat() + data->borderBlockStartOffset.toFloat()) - g.borderBox.y;
  if (drop > 0 && drop < g.borderBox.height) {
    g.borderBox.y += drop;
    g.borderBox.height -= drop;
    g.outer = box::borderRoundedRect(s, g.borderBox, g.sides);
    g.paddingBox = g.outer.inset(g.border);
    g.contentBox = g.paddingBox.inset(g.padding);
    g.positioningBox = g.borderBox;
  }
  const gfx::Color current = s.color().resolve(gfx::Color::black());
  box::paintOuterShadows(c.ctx, s, g, current);
  box::paintBackground(c.ctx, c.fragment, c.offset, g, s, current, box::BackgroundOptions{});
  box::paintInsetShadows(c.ctx, s, g, current);
  DisplayListBuilder& b = c.builder();
  const layout::PhysicalRect legend = data->legendBorderBox;
  const gfx::Rect gap(std::round(c.offset.left.toFloat() + legend.x().toFloat()), std::round(c.offset.top.toFloat() + legend.y().toFloat()),
                      std::round(legend.width().toFloat()), std::round(legend.height().toFloat()));
  b.save();
  gfx::RoundedRect cut;
  cut.rect = gap;
  if (!gap.isEmpty()) b.clipOutRoundedRect(cut);
  if (!g.border.isZero() && !box::paintBorderImage(c.ctx, s, g)) {
    box::BorderRing ring;
    ring.outer = g.outer;
    ring.inner = g.paddingBox;
    ring.edges[0] = BorderEdge{s.borderTopColor().resolve(current), keywordOf(s.borderTopStyle()), g.border.top};
    ring.edges[1] = BorderEdge{s.borderRightColor().resolve(current), keywordOf(s.borderRightStyle()), g.border.right};
    ring.edges[2] = BorderEdge{s.borderBottomColor().resolve(current), keywordOf(s.borderBottomStyle()), g.border.bottom};
    ring.edges[3] = BorderEdge{s.borderLeftColor().resolve(current), keywordOf(s.borderLeftStyle()), g.border.left};
    box::paintBorderRing(b, ring);
  }
  b.restore();
  return true;
}

}  // namespace web::paint::forms

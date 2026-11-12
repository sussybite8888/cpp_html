#include "paint/replaced/image_fallback.h"

#include <algorithm>

#include "layout/replaced/replaced_sizing.h"
#include "paint/forms/control_text.h"
#include "paint/replaced/broken_image_icon.h"

namespace web::paint::replaced {

namespace {

// Blink's image fallback container border: `1px solid silver` with 1px of padding, drawn when the broken image keeps the
// dimensions the author gave it (the replaced rendering).
const gfx::Color kSilver = gfx::Color::fromRGBA8(192, 192, 192);
constexpr float kBorder = 1, kPadding = 1;

}  // namespace

bool paintsImageFallback(const layout::LayoutReplaced& box) { return layout::imageFallbackModeOf(box) != layout::ImageFallbackMode::None; }

void paintImageFallback(const layout::LayoutReplaced& box, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset,
                        const box::BoxGeometry& g, PaintContext& ctx) {
  const layout::ImageFallbackMode mode = layout::imageFallbackModeOf(box);
  if (mode == layout::ImageFallbackMode::None) return;
  const style::ComputedStyle& s = f.style();
  DisplayListBuilder& b = ctx.builder();
  const gfx::Rect area = g.contentBox.rect;
  const String alt = layout::imageAltText(box);
  const bool decorative = !alt.isNull() && alt.isEmpty();   // HTML §15.4.1: alt="" marks a decorative image

  float inset = 0;
  const float icon = static_cast<float>(kBrokenImageIconSize);
  if (mode == layout::ImageFallbackMode::Replaced) {
    if (decorative) return;
    // A box that is only the icon draws no frame; a sized one gets the silver frame around its content.
    if (area.width > icon || area.height > icon) {
      b.fillRect(gfx::Rect(area.x, area.y, area.width, kBorder), gfx::Paint::solid(kSilver));
      b.fillRect(gfx::Rect(area.x, area.bottom() - kBorder, area.width, kBorder), gfx::Paint::solid(kSilver));
      b.fillRect(gfx::Rect(area.x, area.y + kBorder, kBorder, area.height - 2 * kBorder), gfx::Paint::solid(kSilver));
      b.fillRect(gfx::Rect(area.right() - kBorder, area.y + kBorder, kBorder, area.height - 2 * kBorder), gfx::Paint::solid(kSilver));
      inset = kBorder + kPadding;
    }
  }
  float textX = area.x + inset;
  const float iconSpace = icon + 2 * inset;
  if (area.width >= iconSpace && area.height >= iconSpace) {
    DrawImageItem item;
    item.image = brokenImageIcon();
    item.dest = gfx::Rect(area.x + inset, area.y + inset, icon, icon);
    item.sampling = gfx::ImageSampling::Nearest;
    b.drawImage(std::move(item));
    textX += icon;
  }
  if (mode == layout::ImageFallbackMode::AltText && !alt.isEmpty()) {
    b.save();
    b.clipRect(area);
    const gfx::Color color = s.color().resolve(gfx::Color::black());
    forms::drawText(ctx, s, alt.view(), textX, forms::baselineOfLine(s, area.y + inset), color);
    b.restore();
  }
}

}  // namespace web::paint::replaced

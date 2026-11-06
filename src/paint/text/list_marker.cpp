// Symbol list markers drawn as shapes (CSS Lists 3 §3, Blink ListMarkerPainter::PaintSymbol).
#include <cmath>

#include "layout/layout_object.h"
#include "paint/text/text_internal.h"

namespace web::paint::text {

namespace {

enum class Symbol { None, Disc, Circle, Square, DisclosureOpen, DisclosureClosed };

Symbol symbolOf(const style::ComputedStyle& s) {
  const style::ListStyleType& t = s.listStyleType();
  if (t.kind != style::ListStyleType::Kind::CounterStyle) return Symbol::None;
  if (t.name == "disc") return Symbol::Disc;
  if (t.name == "circle") return Symbol::Circle;
  if (t.name == "square") return Symbol::Square;
  if (t.name == "disclosure-open") return Symbol::DisclosureOpen;
  if (t.name == "disclosure-closed") return Symbol::DisclosureClosed;
  return Symbol::None;
}

// The disclosure triangle of `<details>` (list-style-type: disclosure-open | disclosure-closed). Chrome 156 draws an
// equilateral triangle with a base of 2 * bullet + 1 px (7, 11 and 21 px at 11, 16 and 32 px; `bullet` is the disc's
// size) and an altitude of 0.866 of it, flush with the marker's start edge and centered one pixel above the disc
// (measured on a `<details>` page at 11, 16 and 32 px, tests/probes/paint-text/disclosure.html: closed 6x7, 9x11,
// 18x21 px, open 7x6, 11x9, 21x18 px). Open points down, closed to the end side (left in right-to-left text).
gfx::Path disclosureTriangle(bool open, bool rtl, const gfx::Rect& bullet, float markerWidth, float markerLeft) {
  const float base = 2 * bullet.width + 1;
  const float altitude = std::floor(base * 0.866f + 0.3f);
  const float centerY = bullet.y + bullet.height / 2 - 1;
  const float top = std::round(centerY - (open ? altitude : base) / 2);
  const float extentX = open ? base : altitude;
  const float left = rtl ? markerLeft + markerWidth - extentX : markerLeft;
  gfx::Path p;
  if (open) {
    p.moveTo({left, top});
    p.lineTo({left + base, top});
    p.lineTo({left + base / 2, top + altitude});
  } else if (rtl) {
    p.moveTo({left + altitude, top});
    p.lineTo({left, top + base / 2});
    p.lineTo({left + altitude, top + base});
  } else {
    p.moveTo({left, top});
    p.lineTo({left + altitude, top + base / 2});
    p.lineTo({left, top + base});
  }
  p.close();
  return p;
}

}  // namespace

bool paintSymbolMarker(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const style::ComputedStyle& s = f.style();
  // The marker's text is a child of the ::marker box, which `content` or an image can make something else than a symbol.
  const layout::LayoutObject* parent = f.layoutText().parent();
  const bool inMarkerBox = parent && parent->pseudoKey().id == dom::PseudoId::Marker && parent->style().contentData().isNormal() &&
                           !parent->style().listStyleImage();
  const bool isMarker = f.textType() == layout::PhysicalTextFragment::TextType::Symbol ||
                        f.layoutText().pseudoKey().id == dom::PseudoId::Marker || inMarkerBox;
  if (!isMarker) return false;
  const Symbol symbol = symbolOf(s);
  if (symbol == Symbol::None) return false;
  gfx::Color color = s.color().resolve(gfx::Color::black());
  if (color.isTransparent()) return true;
  // Blink ListMarker::RelativeSymbolMarkerRect: integer arithmetic on the font's rounded ascent, at the device size where
  // Chrome lays out (disclosure.dpr2.ref.png, markers.dpr2.ref.png).
  const float dsf = deviceScale(ctx.view());
  const fonts::Font& primary = s.fontList().primaryFont();
  RefPtr<fonts::Font> deviceFont =
      dsf == 1 ? RefPtr<fonts::Font>() : fonts::FontCache::instance().font(primary.dataRef(), primary.size() * dsf, primary.synthesis(), primary.metricsOverride());
  const int ascent = static_cast<int>(std::lround((deviceFont ? *deviceFont : primary).metrics().ascent));
  const int bullet = (ascent * 2 / 3 + 1) / 2;
  const float width = f.size().width.toFloat() * dsf;
  const bool rtl = s.direction() == gfx::TextDirection::Rtl;
  const float left = offset.left.toFloat() * dsf, top = offset.top.toFloat() * dsf;
  float x = rtl ? width - static_cast<float>(bullet) - 1 : 1;
  float y = static_cast<float>(3 * (ascent - ascent * 2 / 3) / 2);
  gfx::Rect rect(left + x, top + y, static_cast<float>(bullet), static_cast<float>(bullet));   // device px
  if (rect.isEmpty()) return true;
  const gfx::AffineTransform toCss = gfx::AffineTransform::scaling(1 / dsf, 1 / dsf);
  if (symbol == Symbol::DisclosureOpen || symbol == Symbol::DisclosureClosed) {
    ctx.builder().fillPath(disclosureTriangle(symbol == Symbol::DisclosureOpen, rtl, rect, width, left).transformed(toCss),
                           gfx::FillRule::NonZero, gfx::Paint::solid(color));
    return true;
  }
  const gfx::Rect cssRect(rect.x / dsf, rect.y / dsf, rect.width / dsf, rect.height / dsf);
  switch (symbol) {
    case Symbol::Disc: {
      gfx::Path p;
      p.addEllipse(cssRect);
      ctx.builder().fillPath(std::move(p), gfx::FillRule::NonZero, gfx::Paint::solid(color));
      break;
    }
    case Symbol::Circle: {
      gfx::Path p;
      p.addEllipse(cssRect);
      gfx::StrokeStyle stroke;
      stroke.width = 1 / dsf;
      ctx.builder().strokePath(std::move(p), stroke, gfx::Paint::solid(color));
      break;
    }
    case Symbol::Square:
      ctx.builder().fillRect(cssRect, gfx::Paint::solid(color));
      break;
    case Symbol::DisclosureOpen:
    case Symbol::DisclosureClosed:
    case Symbol::None: break;
  }
  return true;
}

}  // namespace web::paint::text

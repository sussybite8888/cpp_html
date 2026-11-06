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

}  // namespace

bool paintSymbolMarker(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const style::ComputedStyle& s = f.style();
  const bool isMarker = f.textType() == layout::PhysicalTextFragment::TextType::Symbol ||
                        f.layoutText().pseudoKey().id == dom::PseudoId::Marker;
  if (!isMarker) return false;
  const Symbol symbol = symbolOf(s);
  if (symbol == Symbol::None) return false;
  gfx::Color color = s.color().resolve(gfx::Color::black());
  if (color.isTransparent()) return true;
  // Blink ListMarker::RelativeSymbolMarkerRect: integer arithmetic on the font's rounded ascent.
  const int ascent = static_cast<int>(std::lround(s.fontList().primaryFont().metrics().ascent));
  const int bullet = (ascent * 2 / 3 + 1) / 2;
  const float width = f.size().width.toFloat();
  const bool rtl = s.direction() == gfx::TextDirection::Rtl;
  float x = rtl ? width - static_cast<float>(bullet) - 1 : 1;
  float y = static_cast<float>(3 * (ascent - ascent * 2 / 3) / 2);
  gfx::Rect rect(offset.left.toFloat() + x, offset.top.toFloat() + y, static_cast<float>(bullet), static_cast<float>(bullet));
  if (rect.isEmpty()) return true;
  switch (symbol) {
    case Symbol::Disc: {
      gfx::Path p;
      p.addEllipse(rect);
      ctx.builder().fillPath(std::move(p), gfx::FillRule::NonZero, gfx::Paint::solid(color));
      break;
    }
    case Symbol::Circle: {
      gfx::Path p;
      p.addEllipse(rect);
      gfx::StrokeStyle stroke;
      stroke.width = 1;
      ctx.builder().strokePath(std::move(p), stroke, gfx::Paint::solid(color));
      break;
    }
    case Symbol::Square:
      ctx.builder().fillRect(rect, gfx::Paint::solid(color));
      break;
    case Symbol::DisclosureOpen:
    case Symbol::DisclosureClosed: {
      gfx::Path p;
      if (symbol == Symbol::DisclosureOpen) {
        p.moveTo({rect.x, rect.y});
        p.lineTo({rect.right(), rect.y});
        p.lineTo({rect.x + rect.width / 2, rect.bottom()});
      } else if (rtl) {
        p.moveTo({rect.right(), rect.y});
        p.lineTo({rect.x, rect.y + rect.height / 2});
        p.lineTo({rect.right(), rect.bottom()});
      } else {
        p.moveTo({rect.x, rect.y});
        p.lineTo({rect.right(), rect.y + rect.height / 2});
        p.lineTo({rect.x, rect.bottom()});
      }
      p.close();
      ctx.builder().fillPath(std::move(p), gfx::FillRule::NonZero, gfx::Paint::solid(color));
      break;
    }
    case Symbol::None: break;
  }
  return true;
}

}  // namespace web::paint::text

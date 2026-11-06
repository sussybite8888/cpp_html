// text-decoration painting (CSS Text Decoration 3 §2-§3, 4 §2.6) for one text fragment (paint-text internal).
#pragma once

#include <optional>

#include "gfx/color.h"
#include "layout/fragment/physical_fragment.h"
#include "paint/paint_context.h"
#include "paint/text/glyph_run.h"

namespace web::paint::text {

// Which lines a pass draws: CSS Text Decoration 3 §2.2 underline and overline go below the text, line-through above.
enum class DecorationPass : uint8_t { UnderAndOver, LineThrough };

// How a pass is drawn: normally in each decoration's own color, or as a text-shadow layer (one color, an offset and
// a blur sigma; a blurred shadow records a DrawPathShadow instead of fills).
struct DecorationPaint {
  std::optional<gfx::Color> color;
  gfx::Point offset;
  float blurSigma = 0;
};

// Draws the propagated decorations of the fragment's style (ComputedStyle::appliedTextDecorations, outermost first)
// that belong to `pass`, over [run.x, run.x + width). Geometry follows Blink's TextDecorationInfo (the thickness is
// snapped like Skia's non-AA decoration rects, underline offset, skip-ink).
void paintDecorations(const layout::PhysicalTextFragment&, const GlyphRun&, float width, DecorationPass, const DecorationPaint&,
                      PaintContext&);

// True when the fragment's style has any decoration that draws (not `blink`, which Chrome ignores).
bool hasVisibleDecoration(const layout::PhysicalTextFragment&);

}  // namespace web::paint::text

// Feature painters (docs/design/paint.md §4). Declared in wave 0; each body belongs to the package owning its
// directory: box/ (paint-box-decorations), text/ (paint-text), replaced/ and forms/ (paint-replaced-forms),
// scroll/ (paint-core). The paint offset is the fragment's border-box origin in the current transform space.
//
// What the phase driver (stacking/layer_painter.cpp) calls and when:
//   BoxPainter          BlockBackground, Outline (descendants), SelfOutline (layers and atomics), Mask (unused: masks are effects)
//   FormControlPainter  BlockBackground, every box with appearance != none; true replaces the CSS decorations
//   ReplacedPainter     Foreground, replaced boxes (a child frame with a PaintOptions::childFrameList entry is drawn instead)
//   InlineBoxPainter    Foreground and Outline, each piece of a span-like box in its line
//   TextPainter         Foreground
//   ScrollPainter       Overlay, scroll containers and the viewport, when not headless
#pragma once

#include "layout/geometry/physical.h"
#include "paint/paint_context.h"

namespace web::layout {
class PhysicalBoxFragment;
class PhysicalTextFragment;
}  // namespace web::layout

namespace web::paint {

struct BoxPainter        { static void paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct TextPainter       { static void paint(const layout::PhysicalTextFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct InlineBoxPainter  { static void paint(const layout::PhysicalBoxFragment& /* InlineBox */, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct ReplacedPainter   { static void paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct FormControlPainter{ static bool paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&);
                           /* false: appearance none, CSS painting applies */ };
struct ScrollPainter     { static void paintOverlay(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintContext&); };

}  // namespace web::paint

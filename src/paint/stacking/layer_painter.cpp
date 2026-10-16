// CSS 2.1 Appendix E (Elaborate description of Stacking Contexts) over the PaintLayer tree, as Blink's
// PaintLayerPainter + BoxFragmentPainter: stacking order comes from the layer tree, geometry from fragments, and
// every box paints under the property-tree state recorded for it by PaintPropertyTreeBuilder.
#include "paint/stacking/layer_painter.h"

#include <algorithm>

#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/effects/effects.h"
#include "paint/foreign_paint.h"
#include "paint/paint_layer.h"
#include "paint/painters.h"
#include "paint/property_trees.h"

namespace web::paint {

namespace {

using layout::PhysicalBoxFragment;
using layout::PhysicalOffset;

bool ownsSelfPaintingLayer(const layout::LayoutObject* o, const PaintContext& ctx) {
  if (!o) return false;
  const PaintLayer* l = ctx.layers().layerOwnedBy(*o);
  return l && l->isSelfPaintingLayer();
}

bool isFloat(const PhysicalBoxFragment& f) {
  return f.boxType() == PhysicalBoxFragment::BoxType::Floating || (f.layoutObject() && f.layoutObject()->isFloating());
}

bool isAtomicInline(const PhysicalBoxFragment& f) { return f.boxType() == PhysicalBoxFragment::BoxType::AtomicInline; }

const BoxPaintProperties* propertiesOf(const PhysicalBoxFragment& f, const PaintContext& ctx) {
  return f.layoutObject() && !f.isInlineBox() ? ctx.trees().propertiesFor(*f.layoutObject()) : nullptr;
}

void paintChildren(const PhysicalBoxFragment&, PhysicalOffset, PaintPhase, PaintContext&);

// The box's own painting for one phase (no descendants).
void paintSelf(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (const BoxPaintProperties* p = propertiesOf(f, ctx)) ctx.setState(p->local);
  ctx.setPhase(phase);
  switch (phase) {
    case PaintPhase::BlockBackground:
      BoxPainter::paint(f, offset, phase, ctx);
      break;
    case PaintPhase::Foreground:
      if (!o) break;
      if (ForeignPainter* foreign = foreignPainterFor(*o)) foreign->paint(*o, offset, phase, ctx);
      else if (o->isReplaced() && !FormControlPainter::paint(f, offset, phase, ctx)) ReplacedPainter::paint(f, offset, phase, ctx);
      break;
    case PaintPhase::Outline:
    case PaintPhase::SelfOutline:
    case PaintPhase::Mask:
      BoxPainter::paint(f, offset, phase, ctx);
      break;
    case PaintPhase::Overlay:
      if (!ctx.options().headless) ScrollPainter::paintOverlay(f, offset, ctx);
      break;
    case PaintPhase::Float:
      break;
  }
}

// A float or atomic inline paints as a pseudo stacking context: all of its phases at once (Appendix E steps 5, 7).
void paintAtomically(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintContext& ctx) {
  for (PaintPhase phase : {PaintPhase::BlockBackground, PaintPhase::Float, PaintPhase::Foreground, PaintPhase::Outline}) {
    if (phase != PaintPhase::Float) paintSelf(f, offset, phase == PaintPhase::Outline ? PaintPhase::SelfOutline : phase, ctx);
    paintChildren(f, offset, phase, ctx);
  }
}

void paintBox(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (ownsSelfPaintingLayer(f.layoutObject(), ctx)) return;   // painted through the z-order lists
  if (isFloat(f) || isAtomicInline(f)) {
    if ((phase == PaintPhase::Float && isFloat(f)) || (phase == PaintPhase::Foreground && isAtomicInline(f)))
      paintAtomically(f, offset, ctx);
    return;
  }
  if (f.isInlineBox()) {   // span-like box per line: decorations with the inline content (Appendix E step 7)
    if (phase == PaintPhase::Foreground) {
      ctx.setPhase(phase);
      InlineBoxPainter::paint(f, offset, phase, ctx);
    }
    paintChildren(f, offset, phase, ctx);
    return;
  }
  if (phase != PaintPhase::Float) paintSelf(f, offset, phase, ctx);
  paintChildren(f, offset, phase, ctx);
}

void paintLineBox(const layout::PhysicalLineBoxFragment& line, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  PropertyTreeState state = ctx.state();
  for (const layout::PhysicalFragmentLink& link : line.children()) {
    const layout::PhysicalFragment& child = *link.fragment;
    PhysicalOffset childOffset = offset + link.offset;
    if (child.isText()) {
      if (phase == PaintPhase::Foreground) {
        ctx.setPhase(phase);
        TextPainter::paint(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, phase, ctx);
      }
    } else if (child.isBox()) {
      paintBox(static_cast<const PhysicalBoxFragment&>(child), childOffset, phase, ctx);
      ctx.setState(state);
    }
  }
}

void paintChildren(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (f.children().empty()) return;
  if (const BoxPaintProperties* p = propertiesOf(f, ctx)) ctx.setState(p->contents);
  PropertyTreeState state = ctx.state();
  for (const layout::PhysicalFragmentLink& link : f.children()) {
    const layout::PhysicalFragment& child = *link.fragment;
    PhysicalOffset childOffset = offset + link.offset;
    if (child.isBox()) {
      paintBox(static_cast<const PhysicalBoxFragment&>(child), childOffset, phase, ctx);
    } else if (child.isLineBox()) {
      // Line boxes carry inline content only: block backgrounds of inline-level boxes paint with it.
      if (phase == PaintPhase::Foreground || phase == PaintPhase::Outline)
        paintLineBox(static_cast<const layout::PhysicalLineBoxFragment&>(child), childOffset, phase, ctx);
    } else if (child.isText() && phase == PaintPhase::Foreground) {
      ctx.setPhase(phase);
      TextPainter::paint(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, phase, ctx);
    }
    ctx.setState(state);
  }
}

bool isTopLayer(const PaintLayer& l, const PaintContext& ctx) {
  const auto& top = ctx.view().topLayerBoxes();
  return std::find(top.begin(), top.end(), &l.layoutObject()) != top.end();
}

void paintList(const std::vector<PaintLayer*>& list, PaintContext& ctx, bool skipTopLayer) {
  for (const PaintLayer* l : list)
    if (!skipTopLayer || !isTopLayer(*l, ctx)) paintLayer(*l, ctx);
}

}  // namespace

void paintFragmentPhase(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  paintBox(f, offset, phase, ctx);
}

void paintLayer(const PaintLayer& layer, PaintContext& ctx) {
  const layout::LayoutObject& object = layer.layoutObject();
  const PhysicalBoxFragment* fragment =
      object.isBox() ? static_cast<const layout::LayoutBox&>(object).firstFragment() : nullptr;
  const BoxPaintProperties* props = ctx.trees().propertiesFor(object);
  PhysicalOffset offset = props ? props->paintOffset : PhysicalOffset{};
  bool isRoot = object.isView();
  if (props && props->ownEffect) ctx.builder().beginLayer(layerParamsFor(ctx.trees().effect(props->ownEffect)));
  bool sc = layer.isStackingContext();
  // (a) the layer box's own background and borders (the LayoutView's is the canvas background, painted earlier).
  if (fragment && !isRoot) paintSelf(*fragment, offset, PaintPhase::BlockBackground, ctx);
  // (b) negative z-order stacking contexts.
  if (sc) paintList(layer.negativeZOrderList(), ctx, isRoot);
  if (fragment) {
    // (c) in-flow block-level descendants, (d) floats, (e) inline content.
    paintChildren(*fragment, offset, PaintPhase::BlockBackground, ctx);
    paintChildren(*fragment, offset, PaintPhase::Float, ctx);
    if (!isRoot) paintSelf(*fragment, offset, PaintPhase::Foreground, ctx);
    paintChildren(*fragment, offset, PaintPhase::Foreground, ctx);
  }
  // (f) z-index auto/0 stacked layers in tree order, (g) positive z-order.
  if (sc) {
    paintList(layer.normalFlowAndZeroList(), ctx, isRoot);
    paintList(layer.positiveZOrderList(), ctx, isRoot);
  }
  if (fragment) {
    // (h) outlines: descendants' in this stacking context after content, then the box's own; (i) mask, overlay.
    paintChildren(*fragment, offset, PaintPhase::Outline, ctx);
    if (!isRoot) {
      paintSelf(*fragment, offset, PaintPhase::SelfOutline, ctx);
      paintSelf(*fragment, offset, PaintPhase::Mask, ctx);
      if (layer.isScrollContainer()) paintSelf(*fragment, offset, PaintPhase::Overlay, ctx);
    }
  }
  // (j) the top layer, in top-layer order, above everything else (CSS Position 4 §3).
  if (isRoot)
    for (const layout::LayoutBox* box : ctx.view().topLayerBoxes())
      if (const PaintLayer* top = ctx.layers().layerOwnedBy(*box)) paintLayer(*top, ctx);
  if (props && props->ownEffect) ctx.builder().endLayer();
}

}  // namespace web::paint

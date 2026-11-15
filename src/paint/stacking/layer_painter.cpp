// CSS 2.1 Appendix E (Elaborate description of Stacking Contexts) over the PaintLayer tree, as Blink's
// PaintLayerPainter + BoxFragmentPainter: stacking order comes from the layer tree, geometry from fragments, and
// every box paints under the property-tree state recorded for it by PaintPropertyTreeBuilder.
//
// Deliberate deviation from Appendix E step 10, with Chrome as the reference: outlines do not come after the stacked
// children. Blink paints descendant outlines (kDescendantOutlinesOnly), then the layer's own outline (kSelfOutlineOnly),
// and only then the z-index 0 / auto and positive z-order layers, so a positioned child covers an ancestor's outline.
#include "paint/stacking/layer_painter.h"

#include "paint/compositing.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>
#include <vector>

#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/box/background_painter.h"
#include "paint/box/box_geometry.h"
#include "paint/effects/effects.h"
#include "paint/foreign_paint.h"
#include "paint/paint_layer.h"
#include "paint/painters.h"
#include "paint/property_trees.h"
#include "style/computed_style.h"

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

// CSS 2.1 Appendix E step 7 (inline-block, inline-table, replaced inlines), CSS Flexbox 1 §4.3 and CSS Grid 2 ("paint exactly as
// inline blocks"): one pseudo stacking context, all phases at once. Blink: IsPaintedAtomically.
bool isPaintedAtomically(const PhysicalBoxFragment& f) {
  if (f.boxType() == PhysicalBoxFragment::BoxType::AtomicInline) return true;
  const layout::LayoutObject* o = f.layoutObject();
  if (!o || !o->isBox() || o->isOutOfFlowPositioned()) return false;
  const layout::LayoutBox* parent = o->parentBox();
  if (!parent || parent != o->parent()) return false;
  const layout::FormattingContextKind kind = parent->formattingContextKind();
  return kind == layout::FormattingContextKind::Flex || kind == layout::FormattingContextKind::Grid;
}

const BoxPaintProperties* propertiesOf(const PhysicalBoxFragment& f, const PaintContext& ctx) {
  return f.layoutObject() && !f.isInlineBox() ? ctx.trees().propertiesFor(*f.layoutObject()) : nullptr;
}

// An object's fragments belong to the self-painting inline around it, if any, and paint with that layer.
bool belongsToInlineLayer(const layout::LayoutObject* o, const PaintContext& ctx) {
  return o && selfPaintingInlineFor(*o, ctx.layers());
}

void paintChildren(const PhysicalBoxFragment&, PhysicalOffset, PaintPhase, PaintContext&);

// A box past a -webkit-line-clamp point, in a collapsed table column or row, an empty-cells: hide cell, or hidden by
// position-visibility paints nothing, nor does anything inside it. The flag is read from the box's first fragment: a post-layout
// update (sticky, anchor positioning) replaces the box's fragment while the parent's link keeps the older one.
bool isHiddenForPaint(const layout::LayoutObject* o, const PhysicalBoxFragment* fallback) {
  if (o && o->isBox() && !o->isView())
    if (const PhysicalBoxFragment* first = static_cast<const layout::LayoutBox*>(o)->firstFragment()) return first->isHiddenForPaint();
  return fallback && fallback->isHiddenForPaint();
}

bool isChildFrameOwner(const layout::LayoutObject& o) {
  if (!o.isReplaced()) return false;
  auto kind = static_cast<const layout::LayoutReplaced&>(o).replacedKind();
  return kind == layout::LayoutReplaced::ReplacedKind::IFrame || kind == layout::LayoutReplaced::ReplacedKind::Frame;
}

// paint.md §3.3 step 5: the child frame's own display list at the owner's content box.
bool paintChildFrame(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject& o = *f.layoutObject();
  if (!ctx.options().childFrameList || !isChildFrameOwner(o)) return false;
  RefPtr<const DisplayList> list = ctx.options().childFrameList(o);
  if (!list) return false;
  layout::PhysicalRect content = f.contentBoxRect();
  DrawChildFrameItem item;
  item.list = std::move(list);
  item.clip = gfx::Rect(offset.left.toFloat() + content.x().toFloat(), offset.top.toFloat() + content.y().toFloat(),
                        content.width().toFloat(), content.height().toFloat());
  item.offset = gfx::Point(item.clip.x, item.clip.y);
  ctx.builder().drawChildFrame(std::move(item));
  return true;
}

// The box's own painting for one phase (no descendants).
void paintSelf(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (const BoxPaintProperties* p = propertiesOf(f, ctx)) ctx.setState(p->local);
  ctx.setPhase(phase);
  switch (phase) {
    case PaintPhase::BlockBackground:
      if (o == ctx.earlyPaintedBox()) break;
      // A native control replaces the CSS decorations (appearance: none falls back to them).
      if (o && o->style().appearance() != style::EAppearance::None && FormControlPainter::paint(f, offset, phase, ctx)) break;
      BoxPainter::paint(f, offset, phase, ctx);
      break;
    case PaintPhase::Foreground:
      if (!o) break;
      if (ForeignPainter* foreign = foreignPainterFor(*o)) foreign->paint(*o, offset, phase, ctx);
      else if (o->isReplaced() && !paintChildFrame(f, offset, ctx)) ReplacedPainter::paint(f, offset, phase, ctx);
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
  if (boxIsScrollContainer(*f.layoutObject())) paintSelf(f, offset, PaintPhase::Overlay, ctx);
}

void paintBox(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (isHiddenForPaint(o, &f)) return;
  if (ownsSelfPaintingLayer(o, ctx)) return;   // painted through the z-order lists
  if (isFloat(f)) {
    if (phase == PaintPhase::Float) paintAtomically(f, offset, ctx);
    return;
  }
  if (isPaintedAtomically(f)) {
    if (phase == PaintPhase::Foreground) paintAtomically(f, offset, ctx);
    return;
  }
  if (f.isInlineBox()) {   // span-like box per line: decorations with the inline content (Appendix E step 7)
    if (phase == PaintPhase::Foreground || phase == PaintPhase::Outline) {
      ctx.setPhase(phase);
      InlineBoxPainter::paint(f, offset, phase, ctx);
    }
    return;
  }
  if (phase != PaintPhase::Float) paintSelf(f, offset, phase, ctx);
  paintChildren(f, offset, phase, ctx);
  if (phase == PaintPhase::Outline && o && boxIsScrollContainer(*o)) paintSelf(f, offset, PaintPhase::Overlay, ctx);
}

// The children of a line box are flat: text, inline boxes (each before what it holds) and atomic inlines. They paint in the
// Foreground and Outline phases: floats are children of the block, not of the line.
bool phaseHasLineContent(PaintPhase phase) { return phase == PaintPhase::Foreground || phase == PaintPhase::Outline; }

void paintLineChild(const layout::PhysicalFragmentLink& link, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  const layout::PhysicalFragment& child = *link.fragment;
  PhysicalOffset childOffset = offset + link.offset;
  if (child.isText()) {
    if (phase == PaintPhase::Foreground) {
      ctx.setPhase(phase);
      TextPainter::paint(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, phase, ctx);
    }
  } else if (child.isBox()) {
    PropertyTreeState state = ctx.state();
    const auto& box = static_cast<const PhysicalBoxFragment&>(child);
    // Whatever sits in a line next to the text is an atomic inline, however layout typed its fragment.
    if (!box.isInlineBox() && !isFloat(box) && !ownsSelfPaintingLayer(box.layoutObject(), ctx)) {
      if (phase == PaintPhase::Foreground) paintAtomically(box, childOffset, ctx);
    } else {
      paintBox(box, childOffset, phase, ctx);
    }
    ctx.setState(state);
  }
}

// A line's own content: what belongs to a self-painting inline is left to its layer.
void paintLineBox(const layout::PhysicalLineBoxFragment& line, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (!phaseHasLineContent(phase)) return;
  const bool layered = ctx.layers().hasInlineLayers();
  for (const layout::PhysicalFragmentLink& link : line.children()) {
    const layout::LayoutObject* object = link.fragment->layoutObject();
    if (layered && object && selfPaintingInlineFor(*object, ctx.layers())) continue;
    paintLineChild(link, offset, phase, ctx);
  }
}

// The children of `line` each self-painting inline owns: its own pieces and what it holds. Built once per line, so that a line
// of many layered inlines costs each layer its own children and not the whole line.
const std::vector<uint32_t>& inlineLayerChildren(const layout::PhysicalLineBoxFragment& line, const layout::LayoutObject& owner, PaintContext& ctx) {
  auto [entry, isNew] = ctx.inlineLayerChildrenByLine().try_emplace(&line);
  if (isNew) {
    const auto& children = line.children();
    for (uint32_t i = 0; i < children.size(); ++i) {
      const layout::LayoutObject* object = children[i].fragment->layoutObject();
      if (!object) continue;
      const layout::LayoutObject* key = object->isInline() && ownsSelfPaintingLayer(object, ctx) ? object : selfPaintingInlineFor(*object, ctx.layers());
      if (key) entry->second[key].push_back(i);
    }
  }
  static const std::vector<uint32_t> kNone;
  auto found = entry->second.find(&owner);
  return found == entry->second.end() ? kNone : found->second;
}

// The content of one self-painting inline in `line`. Its own piece carries its decorations, before what it holds.
void paintInlineLayerLine(const layout::PhysicalLineBoxFragment& line, const layout::LayoutObject& object, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  for (uint32_t index : inlineLayerChildren(line, object, ctx)) {
    const layout::PhysicalFragmentLink& link = line.children()[index];
    if (link.fragment->layoutObject() == &object) {
      ctx.setPhase(phase);
      InlineBoxPainter::paint(static_cast<const PhysicalBoxFragment&>(*link.fragment), offset + link.offset, phase, ctx);
    } else {
      paintLineChild(link, offset, phase, ctx);
    }
  }
}

void paintChildren(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (f.children().empty()) return;
  const layout::LayoutObject* object = f.layoutObject();
  // CSS Contain 2 §4.1: content-visibility: hidden skips the contents.
  if (object && object->isBox() && !object->isView() && object->style().contentVisibility() == style::EContentVisibility::Hidden) return;
  if (const BoxPaintProperties* p = propertiesOf(f, ctx)) ctx.setState(p->contents);
  PropertyTreeState state = ctx.state();
  for (const layout::PhysicalFragmentLink& link : f.children()) {
    const layout::PhysicalFragment& child = *link.fragment;
    PhysicalOffset childOffset = offset + link.offset;
    if (child.isBox()) {
      if (ctx.layers().hasInlineLayers() && belongsToInlineLayer(child.layoutObject(), ctx)) continue;
      paintBox(static_cast<const PhysicalBoxFragment&>(child), childOffset, phase, ctx);
    } else if (child.isLineBox()) {
      paintLineBox(static_cast<const layout::PhysicalLineBoxFragment&>(child), childOffset, phase, ctx);
    } else if (child.isText() && phase == PaintPhase::Foreground) {
      ctx.setPhase(phase);
      TextPainter::paint(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, phase, ctx);
    }
    ctx.setState(state);
  }
}

// CSS Transforms 2 "3D rendering contexts": a plane of a context, which a parent's walk leaves to the context's depth sort.
bool isContextPlane(const PaintLayer& l, const PaintContext& ctx) {
  const BoxPaintProperties* p = ctx.trees().propertiesFor(l.layoutObject());
  return p && p->renderingContext != 0 && p->plane;
}

void paintList(const std::vector<PaintLayer*>& list, PaintContext& ctx) {
  for (const PaintLayer* l : list)
    if (!isContextPlane(*l, ctx)) paintLayer(*l, ctx);
}

// The boxes of a layered inline that are not in its line boxes: floats and blocks inside it (Blink's block-in-inline).
void collectInlineBoxChildren(const layout::LayoutObject& parent, const PaintContext& ctx, std::vector<const layout::LayoutBox*>& out) {
  for (const layout::LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) {
    if (c->isInline()) {
      if (!ownsSelfPaintingLayer(c, ctx)) collectInlineBoxChildren(*c, ctx, out);
    } else if (c->isBox() && !ownsSelfPaintingLayer(c, ctx) && !c->isInlineLevel()) {
      out.push_back(static_cast<const layout::LayoutBox*>(c));
    }
  }
}

// The line boxes a layered inline has pieces in, each once and in order.
std::vector<layout::InlineFragmentRef> linesOfInline(const layout::LayoutInline& object) {
  std::vector<layout::InlineFragmentRef> lines;
  std::set<std::tuple<const layout::LayoutBox*, uint32_t, uint32_t>> seen;
  for (const layout::InlineFragmentRef& ref : object.fragmentRefs())
    if (ref.containingBox && seen.insert({ref.containingBox, ref.fragmentIndex, ref.lineIndex}).second) lines.push_back(ref);
  return lines;
}

// One phase of a layered inline: its pieces in the line boxes of the block around it, and what it holds out of line.
void paintInlinePhase(const layout::LayoutInline& object, const std::vector<layout::InlineFragmentRef>& lines,
                      const std::vector<const layout::LayoutBox*>& boxes, PaintPhase phase, const BoxPaintProperties& props, PaintContext& ctx) {
  ctx.setState(props.local);
  if (phaseHasLineContent(phase)) {
    for (const layout::InlineFragmentRef& ref : lines) {
      const PhysicalBoxFragment* fragment = ref.containingBox->fragment(ref.fragmentIndex);
      const BoxPaintProperties* containing = ctx.trees().propertiesFor(*ref.containingBox);
      if (!fragment || !containing || ref.lineIndex >= fragment->children().size()) continue;
      const layout::PhysicalFragmentLink& link = fragment->children()[ref.lineIndex];
      if (!link.fragment->isLineBox()) continue;
      PropertyTreeState state = props.local;
      state.transform = containing->contents.transform;
      state.clip = containing->contents.clip;
      ctx.setState(state);
      paintInlineLayerLine(static_cast<const layout::PhysicalLineBoxFragment&>(*link.fragment), object, containing->paintOffset + link.offset, phase, ctx);
    }
  }
  for (const layout::LayoutBox* box : boxes) {
    const PhysicalBoxFragment* fragment = box->firstFragment();
    const BoxPaintProperties* p = ctx.trees().propertiesFor(*box);
    if (fragment && p) paintBox(*fragment, p->paintOffset, phase, ctx);
  }
}

void paintInlineLayerContents(const PaintLayer& layer, const BoxPaintProperties& props, PaintContext& ctx) {
  const auto& object = static_cast<const layout::LayoutInline&>(layer.layoutObject());
  std::vector<const layout::LayoutBox*> boxes;
  collectInlineBoxChildren(object, ctx, boxes);
  const std::vector<layout::InlineFragmentRef> lines = linesOfInline(object);
  if (layer.isStackingContext()) paintList(layer.negativeZOrderList(), ctx);
  for (PaintPhase phase : {PaintPhase::BlockBackground, PaintPhase::Float, PaintPhase::Foreground, PaintPhase::Outline})
    paintInlinePhase(object, lines, boxes, phase, props, ctx);
  if (layer.isStackingContext()) {
    paintList(layer.normalFlowAndZeroList(), ctx);
    paintList(layer.positiveZOrderList(), ctx);
  }
}

// CSS Backgrounds 3 §2.11.2: the root element's background, or else <body>'s, belongs to the canvas, which is under the
// negative z-order lists; so the box carrying the images paints its decorations ahead of them. Deviation: <body>'s own border
// and box-shadow come with it, also ahead of negative z-order boxes that overlap them (BoxPainter paints them as one).
void paintCanvasBackgroundImages(PaintContext& ctx) {
  const layout::LayoutObject* source = ctx.canvasBackgroundSource();
  if (!source || !source->isBox()) return;
  const BoxPaintProperties* p = ctx.trees().propertiesFor(*source);
  if (!p || p->ownEffect) return;   // with an effect it is a stacking context: its own order is the right one
  const auto& sourceBox = static_cast<const layout::LayoutBox&>(*source);
  const PhysicalBoxFragment* fragment = sourceBox.firstFragment();
  if (!fragment) return;
  // An empty <body> paints no decorations of its own, but what it propagated still covers the canvas.
  const layout::LayoutObject* root = sourceBox.parent();
  if (fragment->size().width <= layout::LayoutUnit() || fragment->size().height <= layout::LayoutUnit()) {
    if (!root || !root->isDocumentElement() || !root->isBox()) return;   // the root element itself: nothing to place against
    const auto& rootBox = static_cast<const layout::LayoutBox&>(*root);
    ctx.setState(p->local);
    ctx.setPhase(PaintPhase::BlockBackground);
    const style::ComputedStyle& s = source->style();
    box::BackgroundOptions options;
    options.paintColor = false;
    gfx::Rect rootRect = box::snappedRect(p->paintOffset - (layout::fragmentOffsetInRoot(sourceBox, 0) - layout::fragmentOffsetInRoot(rootBox, 0)), rootBox.size());
    options.positioningArea = rootRect;
    options.paintingArea = box::canvasAreaInLocalSpace(ctx).unionRect(rootRect);
    box::paintBackground(ctx, *fragment, p->paintOffset, box::computeBoxGeometry(*fragment, p->paintOffset, s), s, s.color().resolve(gfx::Color::black()), options);
  } else {
    paintSelf(*fragment, p->paintOffset, PaintPhase::BlockBackground, ctx);
  }
  ctx.setEarlyPaintedBox(source);
}

void paintBoxLayerContents(const PaintLayer& layer, const BoxPaintProperties& props, PaintContext& ctx) {
  const auto& box = static_cast<const layout::LayoutBox&>(layer.layoutObject());
  const bool isRoot = box.isView();
  const bool sc = layer.isStackingContext();
  const size_t fragments = std::max<size_t>(1, box.layoutResults().size());
  auto offsetOf = [&](size_t i) {
    if (i == 0) return props.paintOffset;   // a box split across fragmentainers paints each piece at its own place
    return props.paintOffset + (layout::fragmentOffsetInRoot(box, i) - layout::fragmentOffsetInRoot(box, 0));
  };
  // (a) the layer box's own background and borders (the LayoutView's is the canvas background, painted earlier).
  if (isRoot) paintCanvasBackgroundImages(ctx);
  else
    for (size_t i = 0; i < fragments; ++i)
      if (const PhysicalBoxFragment* f = box.fragment(i)) paintSelf(*f, offsetOf(i), PaintPhase::BlockBackground, ctx);
  // (b) negative z-order stacking contexts.
  if (sc) paintList(layer.negativeZOrderList(), ctx);
  // (c) in-flow block-level descendants, (d) floats, (e) inline content, (h) outlines of the descendants, then of the box.
  for (size_t i = 0; i < fragments; ++i) {
    const PhysicalBoxFragment* f = box.fragment(i);
    if (!f) continue;
    PhysicalOffset offset = offsetOf(i);
    paintChildren(*f, offset, PaintPhase::BlockBackground, ctx);
    paintChildren(*f, offset, PaintPhase::Float, ctx);
    if (!isRoot) paintSelf(*f, offset, PaintPhase::Foreground, ctx);
    paintChildren(*f, offset, PaintPhase::Foreground, ctx);
    paintChildren(*f, offset, PaintPhase::Outline, ctx);
    if (!isRoot) paintSelf(*f, offset, PaintPhase::SelfOutline, ctx);
  }
  // (f) z-index auto/0 stacked layers in tree order, (g) positive z-order.
  if (sc) {
    paintList(layer.normalFlowAndZeroList(), ctx);
    paintList(layer.positiveZOrderList(), ctx);
  }
  // (i) overlay: scrollbars above the content they scroll. Masks are part of the effect layer.
  if (layer.isScrollContainer())
    if (const PhysicalBoxFragment* f = box.firstFragment()) paintSelf(*f, offsetOf(0), PaintPhase::Overlay, ctx);
  if (isRoot) {
    // (j) the top layer, in top-layer order, above everything else (CSS Position 4): each ::backdrop, then its element.
    for (const PaintLayer* top : ctx.layers().topLayerList()) paintLayer(*top, ctx);
    if (const PhysicalBoxFragment* f = box.firstFragment()) {
      // The viewport's scrollbar is a layer of its own for the compositor, which moves the thumb (compositor.md §3).
      ctx.builder().setSegmentOverride(SegmentKey{SegmentKind::Scrollbar, 0, 0}.encode());
      paintSelf(*f, PhysicalOffset{}, PaintPhase::Overlay, ctx);
      ctx.builder().setSegmentOverride(std::nullopt);
    }
  }
}

void paintLayerContents(const PaintLayer& layer, const BoxPaintProperties& props, PaintContext& ctx) {
  if (layer.isInline()) paintInlineLayerContents(layer, props, ctx);
  else paintBoxLayerContents(layer, props, ctx);
}

// CSS Transforms 2 backface-visibility, Blink's gfx::Transform::IsBackFaceVisible: the forward normal transformed by the inverse
// transpose points away from the viewer.
bool facesAway(const gfx::Transform& m) {
  std::optional<gfx::Transform> inverse = m.inverse();
  return inverse && inverse->at(2, 2) < -1e-6;
}

// The layer's effect group and plane around its contents (paint.md §3.3 step 3). One raster layer does it all: gfx composites
// filter -> clip-path -> mask -> backdrop -> transform -> blend and opacity, the order the specs apply them in.
void paintLayerInGroup(const PaintLayer& layer, const BoxPaintProperties& props, PaintContext& ctx, bool plane) {
  if (isHiddenForPaint(&layer.layoutObject(), nullptr)) return;
  DisplayListBuilder& builder = ctx.builder();
  const PropertyTrees& trees = ctx.trees();
  const uint32_t enclosing = builder.plane();
  gfx::Transform toEnclosing = trees.transformToAncestor(props.local.transform, enclosing);
  if (props.backfaceHidden && facesAway(toEnclosing)) return;
  const EffectNode* node = props.ownEffect ? &trees.effect(props.ownEffect) : nullptr;
  const bool scaleOnly = toEnclosing.isAffine() && toEnclosing.at(0, 1) == 0 && toEnclosing.at(1, 0) == 0;
  // A filter that moves pixels and a reflection work in the box's own space: under a rotation or skew they get a plane.
  if (node && (node->movesPixels || node->hasReflection) && !scaleOnly) plane = true;
  ctx.setState(props.local);
  if (props.ownEffect == 0 && !plane) {
    paintLayerContents(layer, props, ctx);
    return;
  }
  LayerParams params = node ? layerParamsFor(*node) : LayerParams{};
  LayerPlacement placement;
  const uint32_t target = plane ? props.local.transform : enclosing;
  if (plane) {
    placement.plane = target;
    placement.applyOutputClip = true;
    placement.noCull = true;
    params.transform3d = toEnclosing;
  }
  gfx::AffineTransform toTarget = trees.transformToAncestor(props.local.transform, target).toAffine();
  if (node) {
    if (node->clipPath) {
      params.clipPath = node->clipPath->transformed(toTarget);
      params.clipRule = node->clipRule;
    }
    if (node->movesPixels) {
      placement.applyOutputClip = true;
      placement.noCull = true;
      if (!plane) scaleFilterChain(params.filters, static_cast<float>(toEnclosing.at(0, 0)), static_cast<float>(toEnclosing.at(1, 1)));
    }
    if (node->hasMask) params.maskLayers = recordMaskLayers(layer.layoutObject(), props.paintOffset, props.local.transform, target, ctx);
    if (node->hasReflection) {
      params.reflection = reflectionFor(layer.layoutObject(), props.paintOffset, props.local.transform, target, ctx);
      placement.noCull = true;
    }
    // Filter Effects 2 §3: the backdrop is filtered inside the border edge, under the element's content and with its opacity.
    // Its bounds are the box, not the content's ink, so it gets a layer of its own.
    if (!params.backdropFilters.empty()) {
      LayerParams backdrop;
      backdrop.backdropFilters = std::move(params.backdropFilters);
      params.backdropFilters.clear();
      backdrop.opacity = params.opacity;
      backdrop.keepWhenEmpty = true;
      gfx::Path shape;
      shape.addRoundedRect(roundedBorderFor(layer.layoutObject(), props.paintOffset));
      backdrop.clipPath = shape.transformed(toTarget);
      backdrop.bounds = backdrop.clipPath->bounds();
      backdrop.bounds.inflate(1, 1);
      LayerPlacement backdropPlacement;
      backdropPlacement.plane = placement.plane;
      backdropPlacement.applyOutputClip = true;   // an ancestor's overflow clip limits what it shows
      if (plane) backdrop.transform3d = params.transform3d;
      builder.beginLayer(std::move(backdrop), backdropPlacement);
      builder.endLayer();
    }
  }
  if (placement.noCull) ctx.beginNoCull();
  builder.beginLayer(std::move(params), placement);
  // As Blink's ViewPainter: the root element's opacity, filter and blend also apply to the canvas background (measured:
  // html{opacity:.5;background:red} is pink on the white base).
  if (ctx.pendingCanvasBackground() && layer.layoutObject().isDocumentElement()) {
    ctx.pendingCanvasBackground()();
    ctx.setPendingCanvasBackground(nullptr);
    ctx.setState(props.local);
  }
  paintLayerContents(layer, props, ctx);
  builder.endLayer();
  if (placement.noCull) ctx.endNoCull();
}

// A plane's border box in the enclosing plane's space after the perspective divide. That map keeps planes planes and depth
// order along the lines of sight, which are parallel to z there; larger z is nearer the viewer.
struct PlaneQuad {
  double x[4] = {}, y[4] = {}, z[4] = {};
  double centerDepth = 0;
  double nx = 0, ny = 0, nz = 0, d = 0;   // the plane: n . p = d, the unit normal towards the viewer
  bool hasSides = false;                  // false: a corner is behind the eye, or it is seen edge-on
  double minX = 0, maxX = 0, minY = 0, maxY = 0;
};

PlaneQuad planeQuad(const gfx::Transform& m, const gfx::Rect& box) {
  PlaneQuad q;
  auto depthAt = [&](double x, double y) {
    double z = m.at(2, 0) * x + m.at(2, 1) * y + m.at(2, 3), w = m.at(3, 0) * x + m.at(3, 1) * y + m.at(3, 3);
    return w != 0 ? z / w : z;
  };
  q.centerDepth = depthAt(box.x + box.width / 2.0, box.y + box.height / 2.0);
  const double xs[4] = {box.x, box.right(), box.right(), box.x}, ys[4] = {box.y, box.y, box.bottom(), box.bottom()};
  for (int i = 0; i < 4; ++i) {
    const double w = m.at(3, 0) * xs[i] + m.at(3, 1) * ys[i] + m.at(3, 3);
    if (!(w > 1e-9)) return q;
    q.x[i] = (m.at(0, 0) * xs[i] + m.at(0, 1) * ys[i] + m.at(0, 3)) / w;
    q.y[i] = (m.at(1, 0) * xs[i] + m.at(1, 1) * ys[i] + m.at(1, 3)) / w;
    q.z[i] = depthAt(xs[i], ys[i]);
  }
  const double ux = q.x[2] - q.x[0], uy = q.y[2] - q.y[0], uz = q.z[2] - q.z[0];
  const double vx = q.x[3] - q.x[1], vy = q.y[3] - q.y[1], vz = q.z[3] - q.z[1];
  double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
  const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
  if (!std::isfinite(length) || length < 1e-9 || std::fabs(nz) < 1e-6 * length) return q;
  const double sign = nz > 0 ? 1 / length : -1 / length;
  q.nx = nx * sign;
  q.ny = ny * sign;
  q.nz = nz * sign;
  q.d = q.nx * q.x[0] + q.ny * q.y[0] + q.nz * q.z[0];
  q.minX = *std::min_element(q.x, q.x + 4);
  q.maxX = *std::max_element(q.x, q.x + 4);
  q.minY = *std::min_element(q.y, q.y + 4);
  q.maxY = *std::max_element(q.y, q.y + 4);
  q.hasSides = true;
  return q;
}

// Newell's test: `a` can paint before `b` when it lies entirely behind b's plane or `b` entirely in front of a's.
bool paintsBefore(const PlaneQuad& a, const PlaneQuad& b) {
  constexpr double kOnPlane = 0.01;   // CSS px
  bool behind = true, inFront = true;
  for (int i = 0; i < 4; ++i) {
    if (b.nx * a.x[i] + b.ny * a.y[i] + b.nz * a.z[i] - b.d > kOnPlane) behind = false;
    if (a.nx * b.x[i] + a.ny * b.y[i] + a.nz * b.z[i] - a.d < -kOnPlane) inFront = false;
  }
  return behind || inFront;
}

void collectPlanes(const PaintLayer& layer, PaintContext& ctx, std::vector<const PaintLayer*>& out) {
  out.push_back(&layer);
  for (const std::vector<PaintLayer*>* list : {&layer.negativeZOrderList(), &layer.normalFlowAndZeroList(), &layer.positiveZOrderList()})
    for (const PaintLayer* child : *list)
      if (isContextPlane(*child, ctx)) collectPlanes(*child, ctx, out);
}

// CSS Transforms 2: a 3D rendering context composites its planes by depth. Deviation (ARCHITECTURE.md §10): planes are not split
// at their intersections with a BSP tree as Chrome does. Instead they are ordered by which side of each other they lie on, which
// is exact for planes that do not cut through each other, and by the depth of their centers where that says nothing.
void paint3dContext(const PaintLayer& root, const BoxPaintProperties&, PaintContext& ctx) {
  std::vector<const PaintLayer*> planes;
  collectPlanes(root, ctx, planes);
  const uint32_t enclosing = ctx.builder().plane();
  struct Entry { const PaintLayer* layer; const BoxPaintProperties* props; PlaneQuad quad; };
  std::vector<Entry> entries;
  entries.reserve(planes.size());
  for (const PaintLayer* plane : planes) {
    const BoxPaintProperties* p = ctx.trees().propertiesFor(plane->layoutObject());
    if (p) entries.push_back({plane, p, planeQuad(ctx.trees().transformToAncestor(p->local.transform, enclosing), borderBoxFor(plane->layoutObject(), p->paintOffset))});
  }
  std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.quad.centerDepth < b.quad.centerDepth; });
  // The pairs cost n^2, so a page with very many planes keeps the depth sort alone.
  constexpr size_t kMaxPlanesCompared = 256;
  const size_t n = entries.size();
  if (n > kMaxPlanesCompared) {
    for (const Entry& e : entries) paintLayerInGroup(*e.layer, *e.props, ctx, true);
    return;
  }
  // The sides only matter where planes overlap on screen. An order they impose moves a plane after those it must follow; among
  // the free ones (and in a cycle, which planes that interleave can make) the depth of the centers still decides.
  std::vector<uint8_t> follows(n * n);   // [i * n + j]: j must paint after i
  std::vector<uint32_t> waitingFor(n);
  for (size_t i = 0; i < n; ++i) {
    const PlaneQuad& a = entries[i].quad;
    for (size_t j = i + 1; j < n; ++j) {
      const PlaneQuad& b = entries[j].quad;
      if (!a.hasSides || !b.hasSides || a.maxX <= b.minX || b.maxX <= a.minX || a.maxY <= b.minY || b.maxY <= a.minY) continue;
      const bool aFirst = paintsBefore(a, b), bFirst = paintsBefore(b, a);
      if (aFirst == bFirst) continue;
      follows[aFirst ? i * n + j : j * n + i] = 1;
      ++waitingFor[aFirst ? j : i];
    }
  }
  std::vector<uint8_t> painted(n);
  for (size_t step = 0; step < n; ++step) {
    size_t next = n;
    for (size_t i = 0; i < n && next == n; ++i)
      if (!painted[i] && !waitingFor[i]) next = i;
    for (size_t i = 0; i < n && next == n; ++i)
      if (!painted[i]) next = i;
    painted[next] = 1;
    paintLayerInGroup(*entries[next].layer, *entries[next].props, ctx, true);
    for (size_t j = 0; j < n; ++j)
      if (follows[next * n + j] && !painted[j]) --waitingFor[j];
  }
}

}  // namespace

void paintFragmentPhase(const PhysicalBoxFragment& f, PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  paintBox(f, offset, phase, ctx);
}

void paintLayer(const PaintLayer& layer, PaintContext& ctx) {
  if (isHiddenForPaint(&layer.layoutObject(), nullptr)) return;
  const BoxPaintProperties* props = ctx.trees().propertiesFor(layer.layoutObject());
  if (!props) return;
  if (props->contextRoot) paint3dContext(layer, *props, ctx);
  else paintLayerInGroup(layer, *props, ctx, props->plane);
  ctx.setState(props->local);
}

}  // namespace web::paint

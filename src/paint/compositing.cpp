// Paint for the compositor (see compositing.h).
#include "paint/compositing.h"

#include <optional>

#include "dom/document.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/painters.h"
#include "paint/property_trees.h"
#include "paint/stacking/layer_painter.h"

namespace web::paint {

SegmentKey SegmentClassifier::keyForTransform(uint32_t transform) {
  auto it = transforms_.find(transform);
  if (it != transforms_.end()) return it->second;
  SegmentKey key{SegmentKind::Fixed, 0};
  for (uint32_t n = transform, guard = 0; guard < 4096; n = trees_.transform(n).parent, ++guard) {
    if (n == PropertyTrees::kViewportScrollTranslation) {
      key = {SegmentKind::Contents, 0};
      break;
    }
    if (trees_.transform(n).sticky && trees_.transform(n).stickyToViewport) {
      key = {SegmentKind::Sticky, n};
      break;
    }
    if (n == 0) break;
  }
  transforms_.emplace(transform, key);
  return key;
}

SegmentKey SegmentClassifier::keyFor(PropertyTreeState s) {
  const uint64_t id = static_cast<uint64_t>(s.transform) << 32 | s.clip;
  auto it = cache_.find(id);
  if (it != cache_.end()) return it->second;
  SegmentKey key = keyForTransform(s.transform);
  // A clip has to move with what it clips: a document clip around content that sticks, or a viewport clip around content that
  // scrolls, would be wrong in the layer at any other scroll offset (cc gives such layers a clip node; this falls back).
  for (uint32_t c = s.clip, guard = 0; c != 0 && guard < 4096; c = trees_.clip(c).parent, ++guard)
    if (!(keyForTransform(trees_.clip(c).transform) == key)) {
      key = {SegmentKind::Unsupported, 0};
      break;
    }
  cache_.emplace(id, key);
  return key;
}

namespace {

bool blendsWithBackdrop(const LayerParams& p) {
  return !p.backdropFilters.empty() || (p.blend != gfx::BlendMode::Normal && p.blend != gfx::BlendMode::SourceOver);
}

// A group at the top of a layer above the bottom one that reads what is below it (a blend mode, a backdrop filter) would
// read the layers under it, which the compositor does not give it.
bool readsLowerLayers(const DisplayList& list) {
  int depth = 0;
  for (const DisplayItem& item : list.items()) {
    if (const auto* begin = std::get_if<BeginLayerItem>(&item)) {
      if (depth == 0 && blendsWithBackdrop(begin->params)) return true;
      ++depth;
    } else if (std::holds_alternative<EndLayerItem>(item)) {
      --depth;
    }
  }
  return false;
}

}  // namespace

CompositedPaint paintDocumentForCompositing(const layout::LayoutView& view, const PaintLayerTree& layers, const PropertyTrees& trees,
                                            const PaintOptions& options) {
  CompositedPaint out;
  out.background = gfx::Color::white();
  // CSS Compositing 1 §3.2: a page whose root group isolates (something blends in it) is one group across every layer.
  if (!layers.isEmpty() && layers.root().needsIsolation()) {
    out.unsupported = "mix-blend-mode in the root stacking context";
    return out;
  }
  SegmentClassifier classifier(trees);
  // The builder's own cull keeps both spaces; PaintContext culls each to its rect (the viewport, the interest rect).
  DisplayListBuilder builder(&trees, options.cullRect.unionRect(options.interestRect));
  builder.setSegmenter([&classifier](PropertyTreeState s) { return classifier.keyFor(s).encode(); });
  if (!layers.isEmpty()) {
    PaintContext ctx(builder, options, trees, layers, view);
    paintDocumentContents(view, layers, trees, ctx, &out.background);
    if (ctx.paintedScrollDependent()) out.unsupported = "background-attachment: fixed";
  }
  const bool mixed = builder.segmentsMixed();
  for (DisplayListBuilder::Segment& s : builder.finishSegments()) {
    PaintSegment segment{std::move(s.list), SegmentKey::decode(s.key)};
    segment.scrollsWithViewport = segment.key.kind == SegmentKind::Contents;
    if (segment.key.kind == SegmentKind::Sticky)
      for (uint32_t n = segment.key.node, guard = 0; guard < 4096; n = trees.transform(n).parent, ++guard) {
        if (n == PropertyTrees::kViewportScrollTranslation) {
          segment.scrollsWithViewport = true;
          break;
        }
        if (n == 0) break;
        const TransformNode& t = trees.transform(n);
        if (t.stickyToViewport) segment.stickies.emplace_back(n, gfx::Point(static_cast<float>(t.matrix.at(0, 3)), static_cast<float>(t.matrix.at(1, 3))));
      }
    out.segments.push_back(std::move(segment));
  }
  if (!out.unsupported.empty()) return out;
  if (mixed) out.unsupported = "an effect group holds content that scrolls differently";
  if (out.segments.size() > 32) out.unsupported = "more than 32 layers";
  for (size_t i = 0; i < out.segments.size() && out.unsupported.empty(); ++i) {
    const PaintSegment& s = out.segments[i];
    if (s.key.kind == SegmentKind::Unsupported) out.unsupported = "a clip that scrolls differently from what it clips";
    else if (i == 0 && s.key.kind != SegmentKind::Contents) out.unsupported = "the page does not start with scrolling content";
    else if (i > 0 && readsLowerLayers(*s.list)) out.unsupported = "a blend mode or backdrop filter over scrolling content";
  }
  return out;
}

RefPtr<const DisplayList> composeSegments(const CompositedPaint& paint, const PropertyTrees& trees, gfx::Point scroll) {
  DisplayListBuilder builder;
  for (const PaintSegment& s : paint.segments) {
    gfx::Point at = s.scrollsWithViewport ? gfx::Point(-scroll.x, -scroll.y) : gfx::Point();
    for (const auto& [node, recorded] : s.stickies) {
      const gfx::Transform& m = trees.transform(node).matrix;
      at = at + gfx::Point(static_cast<float>(m.at(0, 3)) - recorded.x, static_cast<float>(m.at(1, 3)) - recorded.y);
    }
    builder.drawChildFrame({s.list, gfx::Rect(), at});
  }
  return builder.finish();
}

RefPtr<const DisplayList> paintViewportScrollbar(const layout::LayoutView& view, const PaintLayerTree& layers, const PropertyTrees& trees,
                                                 const PaintOptions& options) {
  DisplayListBuilder builder(&trees, options.cullRect);
  if (const layout::PhysicalBoxFragment* f = view.firstFragment(); f && !layers.isEmpty()) {
    PaintContext ctx(builder, options, trees, layers, view);
    ScrollPainter::paintOverlay(*f, layout::PhysicalOffset{}, ctx);
  }
  return builder.finish();
}

}  // namespace web::paint

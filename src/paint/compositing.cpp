// Paint for the compositor (see compositing.h).
#include "paint/compositing.h"

#include <algorithm>
#include <optional>

#include "dom/document.h"
#include "layout/fragment/fragment_data.h"
#include "layout/layout_object.h"
#include "layout/scroll/scrollable_area.h"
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
  // scrolls, would be wrong in the layer at any other scroll offset. The first such clip and those above it become the layer's
  // clip (cc's clip node of the layer, applied when it is drawn) if they are rectangles of one outer space.
  uint32_t c = s.clip;
  for (int guard = 0; c != 0 && guard < 4096 && keyForTransform(trees_.clip(c).transform) == key; ++guard) c = trees_.clip(c).parent;
  if (c != 0) {
    const SegmentKey outer = keyForTransform(trees_.clip(c).transform);
    bool ok = outer.kind == SegmentKind::Contents || outer.kind == SegmentKind::Fixed;
    for (uint32_t a = c, guard = 0; ok && a != 0 && guard < 4096; a = trees_.clip(a).parent, ++guard) {
      const ClipNode& n = trees_.clip(a);
      ok = !n.clipPath && !n.clipRect.isRounded() && keyForTransform(n.transform) == outer &&
           trees_.transformToAncestor(n.transform, 0).toAffine().preservesAxisAlignment();
    }
    key = ok ? SegmentKey{key.kind, key.node, c} : SegmentKey{SegmentKind::Unsupported, 0, 0};
  }
  cache_.emplace(id, key);
  return key;
}

std::optional<std::pair<gfx::Rect, bool>> SegmentClassifier::layerClipRect(const SegmentKey& key) const {
  if (!key.layerClip) return std::nullopt;
  gfx::Rect r = infiniteRect();
  for (uint32_t a = key.layerClip, guard = 0; a != 0 && guard < 4096; a = trees_.clip(a).parent, ++guard) {
    const ClipNode& n = trees_.clip(a);
    r = r.intersection(trees_.transformToAncestor(n.transform, 0).mapRect(n.clipRect.rect));
  }
  return std::make_pair(r, const_cast<SegmentClassifier*>(this)->keyForTransform(trees_.clip(key.layerClip).transform).kind == SegmentKind::Contents);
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
    if (const auto* begin = std::get_if<BeginLayerItem>(&item)) {   // groups at opacity 0 are never recorded (endLayer)
      if (depth == 0 && blendsWithBackdrop(begin->params)) return true;
      ++depth;
    } else if (std::holds_alternative<EndLayerItem>(item)) {
      --depth;
    }
  }
  return false;
}

// Where a segment's content can be, in document space, at any scroll offset: fixed content anywhere along the scroll, sticky
// content anywhere its containing block lets the sticky box go, within the layer clip.
gfx::Rect reach(const PaintSegment& s, const PropertyTrees& trees, bool rootScrollsX) {
  gfx::Rect r = s.list->bounds();
  r.inflate(2, 2);
  const auto anywhere = [&](gfx::Rect e) {
    const gfx::Rect inf = infiniteRect();
    return gfx::Rect(rootScrollsX ? inf.x : e.x, inf.y, rootScrollsX ? inf.width : e.width, inf.height);
  };
  if (!s.scrollsWithViewport) return anywhere(r);
  if (s.key.kind == SegmentKind::Sticky && !s.stickies.empty()) {
    const auto& [node, recorded] = s.stickies.front();   // the innermost
    if (const layout::StickyConstraints* c = trees.transform(node).sticky) {
      const layout::PhysicalRect& cb = c->containingBlockRect;
      const layout::PhysicalRect& box = c->stickyBoxRect;
      const float left = (cb.x() - box.x()).toFloat(), right = (cb.right() - box.right()).toFloat();
      const float top = (cb.y() - box.y()).toFloat(), bottom = (cb.bottom() - box.bottom()).toFloat();
      r = gfx::Rect::fromEdges(r.x + std::min(0.0f, left) - recorded.x, r.y + std::min(0.0f, top) - recorded.y,
                               r.right() + std::max(0.0f, right) - recorded.x, r.bottom() + std::max(0.0f, bottom) - recorded.y);
      if (s.stickies.size() > 1) r = anywhere(r);   // nested sticky boxes travel together: keep it simple
    } else {
      r = anywhere(r);
    }
  }
  if (s.clip && s.clipScrolls) r = r.intersection(*s.clip);
  return r;
}

// Blink's overlap testing (PaintArtifactCompositor merges a chunk into an earlier layer when it overlaps nothing in between): a
// later segment that scrolls with the viewport joins the bottom layer when nothing painted between them can overlap it at any
// scroll offset. Wikipedia paints its main column after the sticky sidebars beside it.
void mergeIntoBottom(CompositedPaint& out, const PropertyTrees& trees, const layout::LayoutView& view) {
  const layout::ScrollableArea* area = view.scrollableArea();
  const bool rootScrollsX = area && area->maximumScrollOffset().x > area->minimumScrollOffset().x;
  std::vector<PaintSegment> kept;
  std::vector<gfx::Rect> between;
  for (size_t i = 0; i < out.segments.size(); ++i) {
    PaintSegment& s = out.segments[i];
    if (i > 0 && !kept.empty() && kept[0].key.kind == SegmentKind::Contents && s.key.kind == SegmentKind::Contents && !s.clip) {
      const gfx::Rect r = s.list->bounds().inflated(2, 2);
      if (std::none_of(between.begin(), between.end(), [&](const gfx::Rect& e) { return e.intersects(r); })) {
        kept[0].list = DisplayList::concatenate(std::move(kept[0].list), std::move(s.list));
        continue;
      }
    }
    if (i > 0) between.push_back(reach(s, trees, rootScrollsX));
    kept.push_back(std::move(s));
  }
  out.segments = std::move(kept);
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
  builder.setSegmenter([&classifier](PropertyTreeState s) {
    const SegmentKey key = classifier.keyFor(s);
    return DisplayListBuilder::SegmentChoice{key.encode(), key.layerClip};
  });
  if (!layers.isEmpty()) {
    PaintContext ctx(builder, options, trees, layers, view);
    paintDocumentContents(view, layers, trees, ctx, &out.background);
    if (ctx.paintedScrollDependent()) out.unsupported = "background-attachment: fixed";
  }
  const bool mixed = builder.segmentsMixed();
  for (DisplayListBuilder::Segment& s : builder.finishSegments()) {
    PaintSegment segment{std::move(s.list), SegmentKey::decode(s.key)};
    segment.scrollsWithViewport = segment.key.kind == SegmentKind::Contents;
    if (std::optional<std::pair<gfx::Rect, bool>> clip = classifier.layerClipRect(segment.key)) {
      segment.clip = clip->first;
      segment.clipScrolls = clip->second;
    }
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
  if (!mixed) mergeIntoBottom(out, trees, view);
  if (mixed) out.unsupported = "an effect group holds content that scrolls differently";
  if (out.segments.size() > 32) out.unsupported = "more than 32 layers";
  for (size_t i = 0; i < out.segments.size() && out.unsupported.empty(); ++i) {
    PaintSegment& s = out.segments[i];
    if (s.key.kind == SegmentKind::Unsupported) out.unsupported = "a clip that scrolls differently from what it clips";
    else if (i == 0 && s.key.kind != SegmentKind::Contents) out.unsupported = "the page does not start with scrolling content";
    else if (i > 0) s.readsBackdrop = readsLowerLayers(*s.list);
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
    // The layer clip is in the space the layer moves in: the document's (scrolled) or the viewport's.
    gfx::Rect clip;
    if (s.clip) clip = s.clipScrolls ? s.clip->moved(gfx::Point(-scroll.x, -scroll.y)) : *s.clip;
    builder.drawChildFrame({s.list, clip, at});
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

// DisplayList and DisplayListBuilder (docs/design/paint.md §2). The builder turns property-tree states into
// Save/Clip*/Transform/Restore items lazily (only when a draw item needs them), culls draw items outside the
// conservative clip, computes layer bounds from the recorded items, and folds a group opacity into its single child
// item when that is equivalent (Blink's PaintChunksToCcLayer opacity folding).
#include "paint/display_list.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

#include "paint/property_trees.h"

namespace web::paint {

namespace {

// A url() filter is opaque to paint; this much room keeps a typical filter region's shadow or blur inside the layer.
constexpr float kReferenceFilterOutset = 64;

gfx::Rect glyphBounds(const DrawGlyphsItem& g) {
  gfx::Rect r;
  bool any = false;
  for (const gfx::ExtCanvas::GlyphDraw& d : g.glyphs) {
    if (!d.outline || d.outline->isEmpty()) continue;
    gfx::Rect b = d.outline->bounds().moved(d.position);
    r = any ? r.uniteEvenIfEmpty(b) : b;
    any = true;
  }
  if (g.stroke) r.inflate(g.stroke->width, g.stroke->width);
  return r;
}

gfx::Rect shadowBounds(gfx::Rect r, const gfx::Shadow& s) {
  float spread = std::max(0.0f, s.spread) + s.blurSigma * 3;
  r.inflate(spread, spread);
  return r.moved(s.offset).unionRect(r);
}

}  // namespace

std::optional<gfx::Rect> drawItemBounds(const DisplayItem& item) {
  return std::visit([](const auto& i) -> std::optional<gfx::Rect> {
    using T = std::decay_t<decltype(i)>;
    if constexpr (std::is_same_v<T, FillRectItem>) return i.rect;
    else if constexpr (std::is_same_v<T, FillRoundedRectItem>) return i.rect.rect;
    else if constexpr (std::is_same_v<T, FillPathItem>) return i.path.bounds();
    else if constexpr (std::is_same_v<T, StrokePathItem>) return i.path.strokeBounds(i.stroke);
    else if constexpr (std::is_same_v<T, DrawBorderItem>) return i.outer.rect;
    else if constexpr (std::is_same_v<T, DrawImageItem>) return i.dest;
    else if constexpr (std::is_same_v<T, DrawImageTiledItem>) return i.area;
    else if constexpr (std::is_same_v<T, DrawGlyphsItem>) return glyphBounds(i);
    else if constexpr (std::is_same_v<T, DrawBoxShadowItem>) return i.inset ? i.box.rect : shadowBounds(i.box.rect, i.shadow);
    else if constexpr (std::is_same_v<T, DrawPathShadowItem>) return shadowBounds(i.path.bounds(), i.shadow);
    else if constexpr (std::is_same_v<T, DrawChildFrameItem>) {
      if (!i.clip.isEmpty()) return i.clip;
      return i.list ? i.list->bounds().moved(i.offset) : gfx::Rect();
    }
    else if constexpr (std::is_same_v<T, DrawCanvasBitmapItem>) return i.dest;
    else if constexpr (std::is_same_v<T, DrawCaretItem>) return i.rect;
    else if constexpr (std::is_same_v<T, DrawFocusRingItem>) {
      gfx::Rect r;
      for (const gfx::RoundedRect& ring : i.rings) r = r.unionRect(ring.rect);
      r.inflate(i.width, i.width);
      return r;
    } else return std::nullopt;
  }, item);
}

size_t DisplayList::byteSize() const {
  size_t size = sizeof(*this) + items_.capacity() * sizeof(DisplayItem) + states_.capacity() * sizeof(PropertyTreeState);
  for (const DisplayItem& item : items_) {
    if (const auto* p = std::get_if<FillPathItem>(&item)) size += p->path.elements().size() * sizeof(gfx::Path::Element);
    else if (const auto* s = std::get_if<StrokePathItem>(&item)) size += s->path.elements().size() * sizeof(gfx::Path::Element);
    else if (const auto* c = std::get_if<ClipPathItem>(&item)) size += c->path.elements().size() * sizeof(gfx::Path::Element);
    else if (const auto* g = std::get_if<DrawGlyphsItem>(&item)) size += g->glyphs.size() * sizeof(gfx::ExtCanvas::GlyphDraw);
  }
  return size;
}

float filterChainOutset(const gfx::FilterChain& chain) {
  float total = 0;
  for (const gfx::FilterOp& op : chain) {
    if (op.kind == gfx::FilterOp::Kind::Blur) total += 3 * std::max(0.0f, op.amount) + 2;
    else if (op.kind == gfx::FilterOp::Kind::DropShadow)
      total += 3 * std::max(0.0f, op.amount) + 2 + std::max(std::fabs(op.offset.x), std::fabs(op.offset.y));
    else if (op.kind == gfx::FilterOp::Kind::Reference) total += kReferenceFilterOutset;
  }
  return std::isfinite(total) ? total : 0;
}

// Blink's BoxReflection::ReflectionMatrix.
gfx::AffineTransform Reflection::mirror() const {
  switch (direction) {
    case Direction::Above: return {1, 0, 0, -1, 0, 2.0 * box.y - offset};
    case Direction::Below: return {1, 0, 0, -1, 0, 2.0 * box.bottom() + offset};
    case Direction::Left: return {-1, 0, 0, 1, 2.0 * box.x - offset, 0};
    case Direction::Right: return {-1, 0, 0, 1, 2.0 * box.right() + offset, 0};
  }
  return {};
}

RefPtr<const DisplayList> DisplayList::concatenate(RefPtr<const DisplayList> first, RefPtr<const DisplayList> next) {
  auto out = makeRef<DisplayList>();
  for (const DisplayList* part : {first.get(), next.get()}) {
    if (!part) continue;
    auto& src = const_cast<DisplayList&>(*part);
    const bool own = part->refCount() == 1;   // the parameter is the only holder: the caller moved its reference in
    for (size_t i = 0; i < src.items_.size(); ++i) {
      out->items_.push_back(own ? std::move(src.items_[i]) : src.items_[i]);
      out->states_.push_back(src.states_[i]);
    }
    out->bounds_ = out->bounds_.unionRect(part->bounds_);
  }
  return out;
}

DisplayListBuilder::DisplayListBuilder(const PropertyTrees* trees, gfx::Rect cullRect, uint32_t rootPlane)
    : list_(makeRef<DisplayList>()), trees_(trees) {
  Scope root;
  root.plane = rootPlane;
  if (!cullRect.isEmpty()) root.visible = cullRect;
  scopes_.push_back(std::move(root));
  clearApplied();
  requested_.transform = rootPlane;
}

DisplayListBuilder::~DisplayListBuilder() = default;

void DisplayListBuilder::setState(PropertyTreeState s) {
  if (!(s == requested_)) resolved_.reset();
  requested_ = s;
}

void DisplayListBuilder::push(DisplayItem item) {
  list_->items_.push_back(std::move(item));
  list_->states_.push_back(requested_);
}

void DisplayListBuilder::clearApplied() {
  applied_ = PropertyTreeState{scopes_.back().plane, scopes_.back().baseClip, 0};
  resolved_.reset();
}

void DisplayListBuilder::closeStateSave() {
  if (!stateSaveOpen_) return;
  push(RestoreItem{});
  stateSaveOpen_ = false;
  clearApplied();
}

// The clips from `clip` up to (not including) `base`, innermost first. A clip that is not below `base` (an abspos box that
// escapes a clip around its effect group) lists its whole chain.
std::vector<uint32_t> DisplayListBuilder::clipChain(uint32_t clip, uint32_t base) const {
  std::vector<uint32_t> chain;
  for (uint32_t c = clip; c != 0 && c != base; c = trees_->clip(c).parent) chain.push_back(c);
  return chain;
}

// Applies clips root-most first, each mapped into `plane` (the transform item comes after them).
void DisplayListBuilder::pushClipChain(const std::vector<uint32_t>& chain, uint32_t plane) {
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    const ClipNode& node = trees_->clip(*it);
    gfx::AffineTransform toPlane = trees_->transformToAncestor(node.transform, plane).toAffine();
    if (node.clipPath) {
      push(ClipPathItem{node.clipPath->transformed(toPlane), gfx::FillRule::NonZero});
    } else if (!node.clipRect.isRounded() && toPlane.preservesAxisAlignment()) {
      push(ClipRectItem{toPlane.mapRect(node.clipRect.rect)});
    } else if (toPlane.isIdentityOrTranslation()) {
      gfx::RoundedRect moved = node.clipRect;
      moved.rect = toPlane.mapRect(moved.rect);
      push(ClipRoundedRectItem{moved});
    } else {
      push(ClipPathItem{node.clipRect.toPath().transformed(toPlane), gfx::FillRule::NonZero});
    }
  }
}

// requested_ in the current scope, computed once per state: culling must not need items pushed for it.
const DisplayListBuilder::Resolved& DisplayListBuilder::resolved() {
  if (resolved_) return *resolved_;
  Resolved r;
  const Scope& scope = scopes_.back();
  r.clip = scope.visible;
  if (trees_) {
    uint32_t transform = localSaveDepth_ > 0 ? applied_.transform : requested_.transform;
    uint32_t clip = localSaveDepth_ > 0 ? applied_.clip : requested_.clip;
    r.transform = trees_->transformToAncestor(transform, scope.plane).toAffine();
    for (uint32_t c : clipChain(clip, scope.baseClip)) {
      const ClipNode& node = trees_->clip(c);
      gfx::Rect bounds = trees_->transformToAncestor(node.transform, scope.plane).mapRect(node.clipPath ? node.clipPath->bounds() : node.clipRect.rect);
      r.clip = r.clip ? r.clip->intersection(bounds) : bounds;
    }
  }
  resolved_ = std::move(r);
  return *resolved_;
}

// Materializes requested_ (transform and clip; effects are structural BeginLayer/EndLayer items) relative to the scope's
// base state: clips first in the plane's space, then the item transform. Painter-local saves are balanced before a change.
void DisplayListBuilder::ensureState() {
  if (!trees_ || localSaveDepth_ > 0) return;
  if (requested_.transform == applied_.transform && requested_.clip == applied_.clip) return;
  closeStateSave();
  const Scope& scope = scopes_.back();
  if (requested_.transform == scope.plane && requested_.clip == scope.baseClip) return;
  const gfx::AffineTransform& transform = resolved().transform;
  std::vector<uint32_t> chain = clipChain(requested_.clip, scope.baseClip);
  applied_ = requested_;
  if (chain.empty() && transform.isIdentity()) return;
  push(SaveItem{});
  stateSaveOpen_ = true;
  pushClipChain(chain, scope.plane);
  if (!transform.isIdentity()) push(TransformItem{transform});
}

RefPtr<const DisplayList> DisplayListBuilder::takeList() {
  list_->bounds_ = scopes_.front().ink;
  RefPtr<const DisplayList> out = list_;
  list_ = makeRef<DisplayList>();
  scopes_.front().ink = gfx::Rect();
  scopes_.front().drawCount = 0;
  clearApplied();
  return out;
}

void DisplayListBuilder::cutSegment() {
  if (!segmenter_) return;
  const SegmentChoice choice = override_ ? SegmentChoice{*override_, 0} : segmenter_(requested_);
  const uint64_t key = choice.key;
  if (scopes_.size() > 1) {
    if (segmentKey_ && key != *segmentKey_) mixed_ = true;
    return;
  }
  // A painter's save block keeps one state, so it never needs a cut inside.
  if (localSaveDepth_ > 0 || (segmentKey_ && key == *segmentKey_)) return;
  if (segmentKey_ && !list_->items_.empty()) {
    closeStateSave();
    segments_.push_back({takeList(), *segmentKey_});
  }
  segmentKey_ = key;
  if (scopes_.front().baseClip != choice.baseClip) {
    closeStateSave();
    scopes_.front().baseClip = choice.baseClip;
    clearApplied();
  }
}

std::vector<DisplayListBuilder::Segment> DisplayListBuilder::finishSegments() {
  RefPtr<const DisplayList> last = finish();
  if (segmentKey_ && !last->items().empty()) segments_.push_back({last, *segmentKey_});
  std::vector<Segment> out = std::move(segments_);
  segments_.clear();
  segmentKey_.reset();
  scopes_.front().baseClip = 0;
  clearApplied();
  return out;
}

void DisplayListBuilder::pushDraw(DisplayItem item) {
  std::optional<gfx::Rect> local = drawItemBounds(item);
  gfx::Rect inPlane;
  if (local) {
    const Resolved& r = resolved();
    inPlane = (localSaveDepth_ > 0 ? r.transform * localTransform_ : r.transform).mapRect(*local);
    if (r.clip) {
      inPlane = inPlane.intersection(*r.clip);
      if (inPlane.isEmpty()) return;   // culled: entirely outside the conservative clip
    }
  }
  cutSegment();
  ensureState();
  push(std::move(item));
  Scope& scope = scopes_.back();
  ++scope.drawCount;
  scope.ink = scope.ink.unionRect(inPlane);
}

void DisplayListBuilder::save() {
  cutSegment();
  ensureState();
  ++localSaveDepth_;
  localStack_.push_back(localTransform_);
  push(SaveItem{});
}

void DisplayListBuilder::restore() {
  if (localSaveDepth_ == 0) return;
  --localSaveDepth_;
  localTransform_ = localStack_.back();
  localStack_.pop_back();
  push(RestoreItem{});
}

void DisplayListBuilder::transform(const gfx::AffineTransform& t) {
  ensureState();
  if (localSaveDepth_ > 0) localTransform_ = localTransform_ * t;
  push(TransformItem{t});
}

void DisplayListBuilder::clipRect(const gfx::Rect& r) { ensureState(); push(ClipRectItem{r}); }
void DisplayListBuilder::clipRoundedRect(const gfx::RoundedRect& r) { ensureState(); push(ClipRoundedRectItem{r}); }
void DisplayListBuilder::clipPath(gfx::Path p, gfx::FillRule rule) { ensureState(); push(ClipPathItem{std::move(p), rule}); }
void DisplayListBuilder::clipOutRoundedRect(const gfx::RoundedRect& r) { ensureState(); push(ClipOutRoundedRectItem{r}); }

void DisplayListBuilder::beginLayer(LayerParams params, LayerPlacement placement) {
  while (localSaveDepth_ > 0) restore();
  cutSegment();
  closeStateSave();
  const Scope& parent = scopes_.back();
  Scope scope;
  scope.firstIndex = list_->items_.size();
  scope.plane = placement.plane.value_or(parent.plane);
  scope.baseClip = parent.baseClip;
  scope.visible = parent.visible;
  if (placement.applyOutputClip && trees_) {
    std::vector<uint32_t> chain = clipChain(requested_.clip, parent.baseClip);
    if (!chain.empty()) {
      push(SaveItem{});
      pushClipChain(chain, parent.plane);
      scope.outputSave = true;
      scope.baseClip = requested_.clip;
      scope.outputClip = infiniteRect();
      for (uint32_t c : chain) {
        const ClipNode& node = trees_->clip(c);
        gfx::Rect bounds = node.clipPath ? node.clipPath->bounds() : node.clipRect.rect;
        scope.outputClip = scope.outputClip.intersection(trees_->transformToAncestor(node.transform, parent.plane).mapRect(bounds));
      }
      if (scope.visible) scope.visible = scope.visible->intersection(scope.outputClip);
    }
  }
  // Inside a plane the visible area is only known through an affine inverse.
  if (placement.plane && scope.visible) {
    gfx::Transform toParent = trees_ ? trees_->transformToAncestor(*placement.plane, parent.plane) : gfx::Transform();
    std::optional<gfx::Transform> inverse = toParent.isAffine() ? toParent.inverse() : std::nullopt;
    if (inverse) scope.visible = inverse->mapRect(*scope.visible);
    else scope.visible.reset();
  }
  if (placement.noCull) scope.visible.reset();
  scope.beginIndex = list_->items_.size();
  push(BeginLayerItem{std::move(params)});
  scopes_.push_back(std::move(scope));
  clearApplied();
}

namespace {

// Folds the group opacity into the item when the item's alpha can carry it exactly (a single draw item cannot
// overlap itself in the cases accepted here).
bool foldOpacity(DisplayItem& item, float opacity) {
  auto foldPaint = [&](gfx::Paint& p) {
    if (p.kind != gfx::Paint::Kind::Solid) return false;
    p.color = p.color.multipliedAlpha(opacity);
    return true;
  };
  if (auto* r = std::get_if<FillRectItem>(&item)) return foldPaint(r->paint);
  if (auto* r = std::get_if<FillRoundedRectItem>(&item)) return foldPaint(r->paint);
  if (auto* p = std::get_if<FillPathItem>(&item)) return foldPaint(p->paint);
  if (auto* g = std::get_if<DrawGlyphsItem>(&item)) return !g->stroke && !g->colorGlyphs && foldPaint(g->paint);
  if (auto* i = std::get_if<DrawImageItem>(&item)) {
    i->opacity *= opacity;
    return true;
  }
  return false;
}

}  // namespace

void DisplayListBuilder::endLayer() {
  if (scopes_.size() < 2) return;
  while (localSaveDepth_ > 0) restore();   // painters balance their saves; never let one leak out of a layer
  closeStateSave();
  Scope scope = std::move(scopes_.back());
  scopes_.pop_back();
  auto& items = list_->items_;
  auto& states = list_->states_;
  LayerParams& params = std::get<BeginLayerItem>(items[scope.beginIndex]).params;
  // Nothing visible inside, opacity 0, or an empty clip path (CSS Masking 1 §5: everything is clipped): drop the group. At
  // opacity 0 a backdrop filter shows nothing either (Filter Effects 2 §3: the filtered backdrop shows through the element's
  // opacity; raster skips such a group): it would only widen what the compositor's layer covers.
  const bool emptyClip = params.clipPath && params.clipPath->isEmpty();
  const bool invisible = emptyClip || params.opacity <= 0;
  if ((scope.drawCount == 0 && !params.keepWhenEmpty) || invisible) {
    items.resize(scope.firstIndex);
    states.resize(scope.firstIndex);
    clearApplied();
    return;
  }
  const float outset = filterChainOutset(params.filters);
  if (params.bounds.isEmpty()) {
    params.bounds = scope.ink;
    params.bounds.inflate(1 + outset, 1 + outset);   // anti-aliased edges, what the filters spread
    if (params.clipPath) {
      gfx::Rect shape = params.clipPath->bounds();
      shape.inflate(1 + outset, 1 + outset);
      params.bounds = params.bounds.intersection(shape);
    }
    if (params.bounds.isEmpty() && !params.keepWhenEmpty) {
      items.resize(scope.firstIndex);
      states.resize(scope.firstIndex);
      clearApplied();
      return;
    }
  }
  gfx::Rect inParent = params.bounds;
  if (params.reflection) inParent = inParent.unionRect(params.reflection->mirror().mapRect(params.bounds));
  if (params.transform3d) inParent = params.transform3d->mapRect(inParent);
  if (scope.outputSave) inParent = inParent.intersection(scope.outputClip);
  Scope& parent = scopes_.back();
  parent.ink = parent.ink.unionRect(inParent);
  parent.drawCount += scope.drawCount ? scope.drawCount : 1;
  if (scope.drawCount == 1 && params.isOpacityOnly()) {
    for (size_t i = scope.beginIndex + 1; i < items.size(); ++i) {
      DisplayItemType t = typeOf(items[i]);
      if (t <= DisplayItemType::ClipOutRoundedRect) continue;   // Save, Restore, Transform, Clip*
      if (t != DisplayItemType::BeginLayer && foldOpacity(items[i], params.opacity)) {
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(scope.beginIndex));
        states.erase(states.begin() + static_cast<std::ptrdiff_t>(scope.beginIndex));
        if (scope.outputSave) push(RestoreItem{});
        clearApplied();
        return;
      }
      break;
    }
  }
  push(EndLayerItem{});
  if (scope.outputSave) push(RestoreItem{});
  clearApplied();
}

void DisplayListBuilder::fillRect(const gfx::Rect& r, const gfx::Paint& p) { pushDraw(FillRectItem{r, p}); }
void DisplayListBuilder::fillRoundedRect(const gfx::RoundedRect& r, const gfx::Paint& p) { pushDraw(FillRoundedRectItem{r, p}); }
void DisplayListBuilder::fillPath(gfx::Path path, gfx::FillRule rule, const gfx::Paint& p) {
  pushDraw(FillPathItem{std::move(path), rule, p});
}
void DisplayListBuilder::strokePath(gfx::Path path, const gfx::StrokeStyle& s, const gfx::Paint& p) {
  pushDraw(StrokePathItem{std::move(path), s, p});
}
void DisplayListBuilder::drawBorder(DrawBorderItem i) { pushDraw(std::move(i)); }
void DisplayListBuilder::drawImage(DrawImageItem i) { if (i.image) pushDraw(std::move(i)); }
void DisplayListBuilder::drawImageTiled(DrawImageTiledItem i) { if (i.image) pushDraw(std::move(i)); }
void DisplayListBuilder::drawGlyphs(DrawGlyphsItem i) { if (!i.glyphs.empty() && !i.invisible) pushDraw(std::move(i)); }
void DisplayListBuilder::drawBoxShadow(DrawBoxShadowItem i) { pushDraw(std::move(i)); }
void DisplayListBuilder::drawPathShadow(DrawPathShadowItem i) { pushDraw(std::move(i)); }
void DisplayListBuilder::drawChildFrame(DrawChildFrameItem i) { if (i.list) pushDraw(std::move(i)); }
void DisplayListBuilder::drawCanvasBitmap(DrawCanvasBitmapItem i) { if (i.bitmap) pushDraw(std::move(i)); }
void DisplayListBuilder::drawCaret(DrawCaretItem i) { pushDraw(std::move(i)); }
void DisplayListBuilder::drawFocusRing(DrawFocusRingItem i) { if (!i.rings.empty()) pushDraw(std::move(i)); }

RefPtr<const DisplayList> DisplayListBuilder::finish() {
  while (localSaveDepth_ > 0) restore();
  while (scopes_.size() > 1) endLayer();
  closeStateSave();
  RefPtr<const DisplayList> out = takeList();
  requested_ = applied_;
  return out;
}

}  // namespace web::paint

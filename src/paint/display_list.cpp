// DisplayList and DisplayListBuilder (docs/design/paint.md §2). The builder turns property-tree states into
// Save/Clip*/Transform/Restore items lazily (only when a draw item needs them), culls draw items outside the
// conservative clip, computes layer bounds from the recorded items, and folds a group opacity into its single child
// item when that is equivalent (Blink's PaintChunksToCcLayer opacity folding).
#include "paint/display_list.h"

#include <algorithm>
#include <type_traits>

#include "paint/property_trees.h"

namespace web::paint {

namespace {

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
    else if constexpr (std::is_same_v<T, DrawChildFrameItem>) return i.clip.isEmpty() ? std::nullopt : std::optional<gfx::Rect>(i.clip);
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

DisplayListBuilder::DisplayListBuilder(const PropertyTrees* trees, gfx::Rect cullRect)
    : list_(makeRef<DisplayList>()), trees_(trees), cullRect_(cullRect) {
  if (!cullRect_.isEmpty()) appliedClip_ = cullRect_;
}

DisplayListBuilder::~DisplayListBuilder() = default;

void DisplayListBuilder::setState(PropertyTreeState s) { requested_ = s; }

void DisplayListBuilder::push(DisplayItem item) {
  list_->items_.push_back(std::move(item));
  list_->states_.push_back(requested_);
}

void DisplayListBuilder::closeStateSave() {
  if (!stateSaveOpen_) return;
  push(RestoreItem{});
  stateSaveOpen_ = false;
  applied_ = PropertyTreeState{0, 0, applied_.effect};
  appliedTransform_ = gfx::AffineTransform();
  appliedClip_ = cullRect_.isEmpty() ? std::nullopt : std::optional<gfx::Rect>(cullRect_);
}

// Materializes requested_ (transform and clip; effects are structural BeginLayer/EndLayer items) relative to the
// scope base, which is always the root state: clips are applied in root space root-most first, then the
// item transform. Painter-local saves must be balanced before a state change.
void DisplayListBuilder::ensureState() {
  if (!trees_ || localSaveDepth_ > 0) return;
  if (requested_.transform == applied_.transform && requested_.clip == applied_.clip) return;
  closeStateSave();
  applied_ = requested_;
  if (requested_.transform == 0 && requested_.clip == 0) return;
  push(SaveItem{});
  stateSaveOpen_ = true;
  std::vector<uint32_t> chain;
  for (uint32_t c = requested_.clip; c != 0; c = trees_->clip(c).parent) chain.push_back(c);
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    const ClipNode& node = trees_->clip(*it);
    gfx::AffineTransform toDoc = trees_->transformToAncestor(node.transform, 0).toAffine();
    if (node.clipPath) {
      push(ClipPathItem{node.clipPath->transformed(toDoc), gfx::FillRule::NonZero});
    } else if (!node.clipRect.isRounded() && toDoc.preservesAxisAlignment()) {
      push(ClipRectItem{toDoc.mapRect(node.clipRect.rect)});
    } else {
      gfx::Path p;
      p.addRoundedRect(node.clipRect);
      push(ClipPathItem{p.transformed(toDoc), gfx::FillRule::NonZero});
    }
    gfx::Rect docClip = toDoc.mapRect(node.clipRect.rect);
    appliedClip_ = appliedClip_ ? appliedClip_->intersection(docClip) : docClip;
  }
  appliedTransform_ = trees_->transformToAncestor(requested_.transform, 0).toAffine();
  if (!appliedTransform_.isIdentity()) push(TransformItem{appliedTransform_});
}

void DisplayListBuilder::pushDraw(DisplayItem item) {
  ensureState();
  std::optional<gfx::Rect> local = drawItemBounds(item);
  std::optional<gfx::Rect> doc;
  if (local && !localTransformed_) {
    doc = appliedTransform_.mapRect(*local);
    if (appliedClip_) {
      doc = doc->intersection(*appliedClip_);
      if (doc->isEmpty()) return;   // culled: entirely outside the conservative clip
    }
  }
  push(std::move(item));
  for (Scope& s : scopes_) {
    ++s.drawCount;
    if (doc) s.inkBounds = s.inkBounds.unionRect(*doc);
    else s.unbounded = true;
  }
  if (doc) list_->bounds_ = list_->bounds_.unionRect(*doc);
}

void DisplayListBuilder::save() {
  ensureState();
  ++localSaveDepth_;
  push(SaveItem{});
}

void DisplayListBuilder::restore() {
  if (localSaveDepth_ == 0) return;
  --localSaveDepth_;
  if (localSaveDepth_ == 0) localTransformed_ = false;
  push(RestoreItem{});
}

void DisplayListBuilder::transform(const gfx::AffineTransform& t) {
  ensureState();
  if (localSaveDepth_ > 0) localTransformed_ = true;
  push(TransformItem{t});
}

void DisplayListBuilder::clipRect(const gfx::Rect& r) { ensureState(); push(ClipRectItem{r}); }
void DisplayListBuilder::clipRoundedRect(const gfx::RoundedRect& r) { ensureState(); push(ClipRoundedRectItem{r}); }
void DisplayListBuilder::clipPath(gfx::Path p, gfx::FillRule rule) { ensureState(); push(ClipPathItem{std::move(p), rule}); }
void DisplayListBuilder::clipOutRoundedRect(const gfx::RoundedRect& r) { ensureState(); push(ClipOutRoundedRectItem{r}); }

void DisplayListBuilder::beginLayer(LayerParams params) {
  closeStateSave();
  scopes_.push_back(Scope{list_->items_.size(), {}, false, 0});
  push(BeginLayerItem{std::move(params)});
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
  if (scopes_.empty()) return;
  while (localSaveDepth_ > 0) restore();   // painters balance their saves; never let one leak out of a layer
  closeStateSave();
  Scope scope = scopes_.back();
  scopes_.pop_back();
  auto& items = list_->items_;
  auto& states = list_->states_;
  auto& begin = std::get<BeginLayerItem>(items[scope.beginIndex]);
  if (scope.drawCount == 0) {   // nothing visible inside: drop the whole group
    items.resize(scope.beginIndex);
    states.resize(scope.beginIndex);
    return;
  }
  if (begin.params.bounds.isEmpty() && !scope.unbounded) {
    begin.params.bounds = scope.inkBounds;
    begin.params.bounds.inflate(1, 1);   // anti-aliased edges
  }
  if (scope.drawCount == 1 && begin.params.isOpacityOnly()) {
    for (size_t i = scope.beginIndex + 1; i < items.size(); ++i) {
      DisplayItemType t = typeOf(items[i]);
      if (t <= DisplayItemType::ClipOutRoundedRect) continue;   // Save, Restore, Transform, Clip*
      if (t != DisplayItemType::BeginLayer && foldOpacity(items[i], begin.params.opacity)) {
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(scope.beginIndex));
        states.erase(states.begin() + static_cast<std::ptrdiff_t>(scope.beginIndex));
        return;
      }
      break;
    }
  }
  push(EndLayerItem{});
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
  while (!scopes_.empty()) endLayer();
  closeStateSave();
  RefPtr<const DisplayList> out = list_;
  list_ = makeRef<DisplayList>();
  requested_ = applied_ = PropertyTreeState{};
  return out;
}

}  // namespace web::paint

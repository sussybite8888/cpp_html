// InteractiveWindow (see interactive_window.h). Owner: browser-interactive-web.
#include "browser/interactive/interactive_window.h"

#include <spawn.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "base/event_loop.h"
#include "base/time.h"
#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/headless.h"
#include "browser/input/event_handler.h"
#include "browser/navigation/frame_loader.h"
#include "browser/rendering.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "layout/cssom_view.h"
#include "paint/property_trees.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/html_element.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/scroll/scroll_util.h"
#include "paint/compositing.h"
#include "paint/hit_test/hit_test.h"
#include "paint/raster.h"

extern char** environ;

namespace web::browser {

namespace {

constexpr double kFrameInterval = 1.0 / 60.0;
// How long the root must stay still before the patches over the overlay layers are made (a 60 Hz trackpad scroll sends a step
// every 16.7 ms; the engine's fake mouse move after a scroll waits 100 ms).
constexpr double kPatchDelay = 0.05;
constexpr double kTaskBudget = 0.006;  // seconds of engine tasks per loop turn before input and painting get their share
// Blink's CullRectUpdater: scrolling contents are recorded for the viewport expanded by kPixelDistanceToExpand in every
// direction; they are recorded again once the viewport comes within this much of the recorded rect's edge (compositor.md §3).
constexpr float kInterestExpansion = 4000;
constexpr float kInterestReRecordMargin = 1000;

bool isTextField(html::forms::InputType t) {
  using T = html::forms::InputType;
  switch (t) {
    case T::Text: case T::Search: case T::Tel: case T::Url: case T::Email: case T::Password: case T::Number:
    case T::Date: case T::Month: case T::Week: case T::Time: case T::DatetimeLocal:
      return true;
    default:
      return false;
  }
}

std::string htmlEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

// Items of a display list with those of the child frame lists it draws (FrameTimes::items).
size_t countItems(const paint::DisplayList& list, int depth = 0) {
  size_t n = list.items().size();
  if (depth < 32)
    for (const paint::DisplayItem& item : list.items())
      if (const auto* child = std::get_if<paint::DrawChildFrameItem>(&item))
        if (child->list) n += countItems(*child->list, depth + 1);
  return n;
}

double millisSince(double start) { return (monotonicNow() - start) * 1000.0; }

std::string expandHome(const std::string& input) {
  if (input.rfind("~/", 0) != 0) return input;
  const char* home = std::getenv("HOME");
  return home ? std::string(home) + input.substr(1) : input;
}

}  // namespace

InteractiveWindow::InteractiveWindow(const InteractiveOptions& options) : options_(options) {
  options_.headless = false;  // scrollbars are painted, the page has focus only while the window does
  options_.virtualTime = false;
  options_.viewportWidth = std::max(1, options_.windowWidth);
  options_.viewportHeight = std::max(1, options_.windowHeight - static_cast<int>(AddressStrip::kHeight));
  darkStrip_ = options_.colorScheme == css::MediaEnvironment::ColorScheme::Dark;
  page_ = std::make_unique<Page>(options_, this);
}

InteractiveWindow::~InteractiveWindow() {
  page_.reset();
  pageExt_.reset();
  stripExt_.reset();
}

double InteractiveWindow::nowSeconds() const { return monotonicNow(); }

bool InteractiveWindow::createWindow(std::string* error) {
  SdlPresenterOptions sdl;
  sdl.title = options_.title;
  sdl.width = options_.windowWidth;
  sdl.height = options_.windowHeight;
  sdl.dummyDriver = options_.dummyVideoDriver;
  std::unique_ptr<Presenter> presenter = createSdlPresenter(sdl, error);
  if (!presenter) return false;
  attachPresenter(std::move(presenter));
  return true;
}

void InteractiveWindow::attachPresenter(std::unique_ptr<Presenter> presenter) {
  presenter_ = std::move(presenter);
  if (!link_) compositor_ = std::make_unique<compositor::Compositor>(*presenter_);
  presenter_->onLiveResize = [this] {
    if (inLiveResize_ || !page_ || page_->isTornDown()) return;
    inLiveResize_ = true;
    relayout();
    inLiveResize_ = false;
  };
  strip_ = AddressStrip({[this] { return String::fromUtf8(presenter_->clipboardText()); },
                         [this](const String& s) { presenter_->setClipboardText(s.toUtf8()); }});
  relayout();
}

// --- surfaces ------------------------------------------------------------------------------------------------------------

// Sizes the canvases to the window's drawable: the page below the strip, DSF = drawable / window (HiDPI).
void InteractiveWindow::buildSurface() {
  window_ = presenter_->windowSize();
  const gfx::IntSize output = presenter_->outputSize();
  window_.width = std::max(window_.width, 1);
  window_.height = std::max(window_.height, 1);
  dsf_ = std::clamp(static_cast<float>(output.width) / static_cast<float>(window_.width), 1.0f, 8.0f);
  const int strip = static_cast<int>(AddressStrip::kHeight);
  viewport_ = gfx::IntSize(window_.width, std::max(1, window_.height - strip));
  stripPixels_ = static_cast<int>(std::lround(AddressStrip::kHeight * dsf_));
  pagePixels_ = gfx::IntSize(std::max(1, static_cast<int>(std::lround(viewport_.width * dsf_))),
                             std::max(1, static_cast<int>(std::lround(viewport_.height * dsf_))));
  pageExt_.reset();
  stripExt_.reset();
  pageCanvas_ = std::make_unique<::Canvas>(::Canvas::createVirtual(pagePixels_.width, pagePixels_.height));
  stripCanvas_ = std::make_unique<::Canvas>(::Canvas::createVirtual(pagePixels_.width, std::max(1, stripPixels_)));
  pageExt_ = std::make_unique<gfx::ExtCanvas>(*pageCanvas_);
  stripExt_ = std::make_unique<gfx::ExtCanvas>(*stripCanvas_);
  pageExt_->clear(gfx::Color::white());
  // Paint only what the viewport shows (Frame::setCaptureRect: the paint cull rect, viewport space): a long page's display
  // list, its diff and its raster then cost what one screen holds. A scroll paints again anyway.
  page_->mainFrame().setCaptureRect(viewportCullRect());
  host_.reset(dsf_, pagePixels_);
  updateInterestRect();
  hostLists_.clear();
  layeredShown_ = false;
  pending_ = compositor::Commit();
  pending_.resized = true;
  damage_.reset();
  strip_.setWidth(static_cast<float>(window_.width));
  stripDirty_ = true;
  stripBlinkPhase_ = -1;
}

// The window changed size or moved to a display with another scale: relayout without losing the page's content.
void InteractiveWindow::relayout() {
  relayoutNeeded_ = false;
  buildSurface();
  page_->setDeviceScaleFactor(dsf_);
  page_->setViewportSize(viewport_.width, viewport_.height);
  uploadAll();
  renderNow();
}

namespace {

// Rows of `r` copied out of a cpp_canvas surface (pixelData: straight-alpha RGBA after everything recorded has run): commits
// carry their own pixels, the engine keeps drawing on its surfaces.
compositor::Pixels copyPixels(::Canvas& canvas, const gfx::IntRect& r) {
  compositor::Pixels p;
  p.rect = r;
  p.rgba.resize(static_cast<size_t>(r.width) * r.height * 4);
  const uint8_t* pixels = canvas.pixelData();
  const size_t stride = static_cast<size_t>(canvas.pixelWidth()) * 4, row = static_cast<size_t>(r.width) * 4;
  for (int y = 0; y < r.height; ++y) std::memcpy(p.rgba.data() + y * row, pixels + static_cast<size_t>(r.y + y) * stride + static_cast<size_t>(r.x) * 4, row);
  return p;
}

}  // namespace

void InteractiveWindow::uploadPage(const gfx::IntRect& r) {
  gfx::IntRect clipped = r.intersection(gfx::IntRect(0, 0, pagePixels_.width, pagePixels_.height));
  if (clipped.isEmpty()) return;
  pending_.flat.push_back(copyPixels(*pageCanvas_, clipped));
  stats_.uploadedPixels += static_cast<uint64_t>(clipped.width) * clipped.height;
  presentNeeded_ = true;
}

void InteractiveWindow::uploadStrip() {
  const int width = stripCanvas_->pixelWidth(), height = stripCanvas_->pixelHeight();
  pending_.strip = copyPixels(*stripCanvas_, gfx::IntRect(0, 0, width, height));
  stats_.uploadedPixels += static_cast<uint64_t>(width) * height;
  presentNeeded_ = true;
}

// Scrolling: the pixels already on the surface move by the blit. They are copied once and written back with cpp_canvas's
// device blit; that is an exact replace for opaque pixels, which every pixel of the page surface is (each raster starts
// with the opaque base background). Anything else takes the general replace (writePixels).
void InteractiveWindow::moveSurfacePixels(const ScrollBlit& b) {
  const gfx::IntRect from(b.dest.x - b.dx, b.dest.y - b.dy, b.dest.width, b.dest.height);
  if (from.isEmpty() || !gfx::IntRect(0, 0, pagePixels_.width, pagePixels_.height).contains(from)) return;
  const uint8_t* pixels = pageCanvas_->pixelData();
  const size_t stride = static_cast<size_t>(pageCanvas_->pixelWidth()) * 4, row = static_cast<size_t>(from.width) * 4;
  scrollPixels_.resize(row * static_cast<size_t>(from.height));
  uint8_t alpha = 255;
  for (int y = 0; y < from.height; ++y) {
    const uint8_t* source = pixels + static_cast<size_t>(from.y + y) * stride + static_cast<size_t>(from.x) * 4;
    uint8_t* out = scrollPixels_.data() + static_cast<size_t>(y) * row;
    std::memcpy(out, source, row);
    for (size_t i = 3; i < row; i += 4) alpha &= out[i];
  }
  if (alpha == 255) {
    pageCanvas_->save();
    pageCanvas_->resetTransform();
    pageCanvas_->setGlobalAlpha(1);
    pageCanvas_->blitDevice(scrollPixels_.data(), from.width, from.height, b.dest.x, b.dest.y);
    pageCanvas_->restore();
    return;
  }
  auto moved = makeRef<gfx::Bitmap>(from.width, from.height, std::vector<uint8_t>(scrollPixels_.begin(), scrollPixels_.end()));
  pageExt_->writePixels(*moved, gfx::IntPoint(b.dest.x, b.dest.y));
}

void InteractiveWindow::uploadAll() {
  if (!layeredShown_) uploadPage(gfx::IntRect(0, 0, pagePixels_.width, pagePixels_.height));
  uploadStrip();
}

// A frame painted in layers updates the LayerTreeHost, which invalidates and rasterizes tiles (compositor.md §3-§4); any other
// re-rasterizes what changed since the previous list (damage.h) on the flat surface. Both end in the next commit.
void InteractiveWindow::paintPage(RefPtr<const paint::DisplayList> list) {
  double mark = monotonicNow();
  frameTimes_.items = countItems(*list);
  Frame& frame = page_->mainFrame();
  if (const paint::CompositedPaint* composited = frame.compositedPaint(); composited && frame.hasLayoutView()) {
    const gfx::Point scroll = frame.layoutView().viewportScroller().scrollOffset();
    std::vector<RefPtr<const paint::DisplayList>> lists;
    for (const paint::PaintSegment& s : composited->segments) lists.push_back(s.list);
    std::string reason;
    bool ok = true;
    if (lists != hostLists_ || !layeredShown_) ok = host_.update(*composited, frame.propertyTrees(), frame.layoutView(), scroll, frame.interestRect(), &reason);
    if (ok) {
      hostLists_ = std::move(lists);
      frameTimes_.damage += millisSince(mark);
      host_.setPriorityOffset(compositor_ ? compositor_->scrollOffset() : compositorOffset_);
      host_.commit(pending_, scroll, *list, scrollOnlyFrame_ && frame.pageChanges() == changesBeforeFrame_);
      patchDeadline_ = host_.patchesPartial() ? nowSeconds() + kPatchDelay : 0;
      pending_.background = composited->background;
      const compositor::LayerTreeHost::Counters c = host_.takeCounters();
      frameTimes_.raster += c.ms;
      frameTimes_.rasterPixels += c.pixels;
      frameTimes_.tiles += c.tiles;
      stats_.rasterPixels += c.pixels;
      frameTimes_.layered = true;
      if (!layeredShown_) damage_.reset();   // the flat surface is stale from now on
      layeredShown_ = true;
      presentNeeded_ = true;
      return;
    }
    frameTimes_.flatReason = reason;
  } else {
    frameTimes_.flatReason = frame.compositingReason();
  }
  if (layeredShown_) {
    layeredShown_ = false;
    hostLists_.clear();
    host_.reset(dsf_, pagePixels_);
    damage_.reset();
  }
  std::optional<gfx::Point> rootScroll;
  if (page_->mainFrame().hasLayoutView()) rootScroll = page_->mainFrame().layoutView().viewportScroller().scrollOffset();
  DamageResult damage = damage_.update(list, viewport_, dsf_, rootScroll);
  frameTimes_.damage += millisSince(mark);
  if (damage.kind == DamageResult::Kind::None) return;
  mark = monotonicNow();
  const uint64_t rasterBefore = stats_.rasterPixels, uploadBefore = stats_.uploadedPixels;
  if (damage.blit) {
    // Scrolling: the pixels already on the surface move; the exposed strip and whatever else changed are painted below.
    moveSurfacePixels(*damage.blit);
    ++stats_.scrollBlits;
  }
  for (const gfx::IntRect& rect : damage.rects) {
    paint::RasterOptions raster;
    raster.translationInvariant = true;
    raster.deviceScaleFactor = dsf_;
    raster.damage = rect;
    paint::rasterize(*list, *pageExt_, raster);
    stats_.rasterPixels += static_cast<uint64_t>(rect.width) * rect.height;
  }
  (damage.kind == DamageResult::Kind::Full ? stats_.fullRasters : stats_.partialRasters)++;
  stats_.lastDamageArea = damage.area();
  frameTimes_.raster += millisSince(mark);
  mark = monotonicNow();
  for (const gfx::IntRect& r : damage.uploads()) uploadPage(r);
  frameTimes_.upload += millisSince(mark);
  frameTimes_.rasterPixels += stats_.rasterPixels - rasterBefore;
  frameTimes_.uploadedPixels += stats_.uploadedPixels - uploadBefore;
  frameTimes_.scrollBlit = frameTimes_.scrollBlit || damage.blit.has_value();
  frameTimes_.fullRaster = frameTimes_.fullRaster || damage.kind == DamageResult::Kind::Full;
}

void InteractiveWindow::paintStrip() {
  const double mark = monotonicNow();
  stripDirty_ = false;
  strip_.setTime(nowSeconds());
  stripState_.dark = darkStrip_;
  RefPtr<const paint::DisplayList> list = strip_.paint(stripState_);
  stripBlinkPhase_ = strip_.animationPhase(stripState_);
  paint::RasterOptions raster;
  raster.translationInvariant = true;
  raster.deviceScaleFactor = dsf_;
  paint::rasterize(*list, *stripExt_, raster);
  uploadStrip();
  frameTimes_.strip += millisSince(mark);
}

void InteractiveWindow::didRenderFrame(const paint::DisplayList* list) {
  if (!list || !presenter_) return;
  lastList_ = RefPtr<const paint::DisplayList>(list);
  paintPage(lastList_);
}

// What the compositor presented last (the offscreen presenter keeps it): strip and page, device px.
RefPtr<gfx::Bitmap> InteractiveWindow::composite() {
  auto* off = dynamic_cast<OffscreenPresenter*>(presenter_.get());
  if (!off || off->pixels().empty()) return nullptr;
  const gfx::IntSize out = off->outputSize();
  if (off->pixels().size() != static_cast<size_t>(out.width) * out.height * 4) return nullptr;
  return makeRef<gfx::Bitmap>(out.width, out.height, std::vector<uint8_t>(off->pixels().begin(), off->pixels().end()));
}

RefPtr<gfx::Bitmap> InteractiveWindow::presentedPage() {
  RefPtr<gfx::Bitmap> whole = composite();
  if (!whole || whole->width() < pagePixels_.width || whole->height() < stripPixels_ + pagePixels_.height) return nullptr;
  std::vector<uint8_t> rows(static_cast<size_t>(pagePixels_.width) * pagePixels_.height * 4);
  const size_t stride = static_cast<size_t>(whole->width()) * 4, row = static_cast<size_t>(pagePixels_.width) * 4;
  for (int y = 0; y < pagePixels_.height; ++y)
    std::memcpy(rows.data() + y * row, whole->bytes().data() + static_cast<size_t>(stripPixels_ + y) * stride, row);
  return makeRef<gfx::Bitmap>(pagePixels_.width, pagePixels_.height, std::move(rows));
}

gfx::Rect InteractiveWindow::viewportCullRect() const {
  return gfx::Rect(0, 0, static_cast<float>(viewport_.width), static_cast<float>(viewport_.height));
}

RefPtr<gfx::Bitmap> InteractiveWindow::rasterWhole(const paint::DisplayList& list) {
  ::Canvas scratch = ::Canvas::createVirtual(pagePixels_.width, pagePixels_.height);
  gfx::ExtCanvas ext(scratch);
  paint::RasterOptions raster;
  raster.translationInvariant = true;
  raster.deviceScaleFactor = dsf_;
  paint::rasterize(list, ext, raster);
  return ext.readPixels(gfx::IntRect(0, 0, pagePixels_.width, pagePixels_.height));
}

// The pixels where a fresh raster of `list` differs from `against` (page surface size), and their bounds (device px).
uint64_t InteractiveWindow::rasterDifference(const paint::DisplayList& list, const RefPtr<gfx::Bitmap>& against, gfx::IntRect* where) {
  RefPtr<gfx::Bitmap> fresh = rasterWhole(list);
  if (!fresh || !against || fresh->bytes().size() != against->bytes().size()) return 0;
  uint64_t different = 0;
  for (size_t i = 0; i + 3 < fresh->bytes().size(); i += 4)
    if (std::memcmp(fresh->bytes().data() + i, against->bytes().data() + i, 4) != 0) {
      ++different;
      if (where) {
        const gfx::IntRect px(static_cast<int>(i / 4 % static_cast<size_t>(pagePixels_.width)), static_cast<int>(i / 4 / static_cast<size_t>(pagePixels_.width)), 1, 1);
        *where = where->isEmpty() ? px : where->unionRect(px);
      }
    }
  return different;
}

// The presented page against a raster from scratch of the list it shows (composed at the committed offset when layered): what
// the tiles, the patches, the damage path and the compositor left on screen must be exactly that. Asked when the compositor
// has settled at the engine's offset (compositor.md §3 "Exactness"); without the offscreen presenter there is nothing to read.
uint64_t InteractiveWindow::fullRepaintDifference(gfx::IntRect* where) { return fullRepaintDifference(presentedPage(), where); }

uint64_t InteractiveWindow::fullRepaintDifference(const RefPtr<gfx::Bitmap>& presented, gfx::IntRect* where) {
  if (where) *where = gfx::IntRect();
  if (!lastList_ || !pageExt_) return 0;
  return rasterDifference(*lastList_, presented, where);
}

bool InteractiveWindow::paintCurrent() const {
  return page_ && !page_->isTornDown() && page_->mainFrame().lifecycleState() == DocumentLifecycle::PaintClean;
}

// The last list (viewport-culled, or the composited layers recorded for the interest rect) against a paint of the whole page
// without culling and without layers.
uint64_t InteractiveWindow::cullDifference(gfx::IntRect* where) {
  if (where) *where = gfx::IntRect();
  if (!pageExt_ || !page_ || page_->isTornDown() || !page_->mainFrame().hasLayoutView() || !lastList_) return 0;
  Frame& frame = page_->mainFrame();
  RefPtr<const paint::DisplayList> culled = lastList_;
  frame.setCompositing(std::nullopt);
  frame.setCaptureRect(gfx::Rect());
  frame.invalidatePaint();
  frame.updateLifecycle(LifecycleTarget::Paint);
  RefPtr<const paint::DisplayList> whole = frame.displayList();
  frame.setCaptureRect(viewportCullRect());
  updateInterestRect();
  frame.invalidatePaint();
  frame.updateLifecycle(LifecycleTarget::Paint);
  hostLists_.clear();   // the host compares what it rasterized with the next paint
  if (!whole) return 0;
  return rasterDifference(*whole, rasterWhole(*culled), where);
}

// --- the loop --------------------------------------------------------------------------------------------------------------

void InteractiveWindow::requestFrame() {
  if (page_ && !page_->isTornDown()) page_->renderingScheduler().scheduleFrame();
}

// The compositor's scrolls reach the engine at the start of the rendering update (cc's BeginMainFrame applies the scroll
// deltas first), so the update's scroll steps fire `scroll` for them (HTML §8.1.7.3 step 5, compositor.md §5).
void InteractiveWindow::applyScrollSyncs() {
  if (syncs_.empty() || !page_->mainFrame().hasLayoutView()) return;
  for (const compositor::ScrollSync& s : syncs_) {
    page_->scrollManager().scrollFromCompositor(page_->mainFrame(), s.delta);
    appliedSync_ = std::max(appliedSync_, s.id);
  }
  syncs_.clear();
}

void InteractiveWindow::setCompositing(bool on) {
  compositing_ = on;
  if (page_ && !page_->isTornDown()) updateInterestRect();
}

// The main frame records for the compositor (Frame::setCompositing): the interest rect on whole tiles of the LayerTreeHost.
void InteractiveWindow::updateInterestRect() {
  if (!compositing_) return page_->mainFrame().setCompositing(std::nullopt);
  const gfx::IntSize tile = host_.tileSize();
  Frame::CompositingPolicy policy;
  policy.expansion = kInterestExpansion;
  policy.reRecordMargin = kInterestReRecordMargin;
  policy.grid = gfx::Size(static_cast<float>(tile.width) / dsf_, static_cast<float>(tile.height) / dsf_);
  page_->mainFrame().setCompositing(policy);
}

// Where the compositor must leave a wheel to the engine (compositor.md §3, Chrome's wheel event handler region and non-fast
// scrollable region): over a non-passive wheel listener (DOM §2.6 "default passive value": window, document, <html> and <body>
// listeners are passive unless they opt out), over a scroller it does not scroll, over a frame. Recomputed after full paints
// (a DOM or listener change comes with one).
compositor::ScrollHitRegions InteractiveWindow::scrollHitRegions() {
  Frame& frame = page_->mainFrame();
  dom::Document* doc = frame.document();
  if (!doc || !frame.hasLayoutView()) return {};
  if (frame.paintCount() == regionsPaint_) return regions_;
  regionsPaint_ = frame.paintCount();
  compositor::ScrollHitRegions r;
  const paint::PropertyTrees& trees = frame.propertyTrees();
  const gfx::Point scroll = frame.layoutView().viewportScroller().scrollOffset();
  auto scrollsWithRoot = [&](uint32_t transform) {
    for (uint32_t n = transform, guard = 0; n != 0 && guard < 4096; n = trees.transform(n).parent, ++guard)
      if (n == paint::PropertyTrees::kViewportScrollTranslation) return true;
    return false;
  };
  auto place = [&](gfx::Rect viewportRect, bool scrolls) { return std::make_pair(scrolls ? viewportRect.moved(scroll) : viewportRect, scrolls); };
  static const AtomicString wheel("wheel"), mousewheel("mousewheel");
  auto blocks = [&](const dom::EventTarget& t) {
    for (const dom::RegisteredListener& l : t.listeners())
      if (!l.removed && !l.passive && (l.type == wheel || l.type == mousewheel)) return true;
    return false;
  };
  dom::EventTarget* window = doc->windowEventTarget();
  r.everywhere = (window && blocks(*window)) || blocks(*doc);
  for (dom::Node* n = doc->documentElement(); n && !r.everywhere; n = dom::NodeTraversal::next(*n)) {
    if (!n->hasAnyEventListeners() || !blocks(*n) || !n->isElementNode()) continue;
    if (n == doc->documentElement() || n == doc->body()) {
      r.everywhere = true;
      break;
    }
    // The element and everything it holds (events from its descendants reach the listener).
    gfx::Rect area;
    for (dom::Node* d = n; d; d = dom::NodeTraversal::next(*d, n))
      if (d->isElementNode())
        if (RefPtr<dom::DOMRect> b = layout::getBoundingClientRect(static_cast<dom::Element&>(*d)))
          area = area.unionRect(gfx::Rect(static_cast<float>(b->x()), static_cast<float>(b->y()), static_cast<float>(b->width()), static_cast<float>(b->height())));
    const layout::LayoutObject* o = n->layoutObject();
    const paint::BoxPaintProperties* p = o ? trees.propertiesFor(*o) : nullptr;
    if (!area.isEmpty()) r.blocking.push_back(place(area, !p || scrollsWithRoot(p->local.transform)));
  }
  // Scrollers inside the page (the compositor scrolls the root only) that the user can move: overflow hidden and clip take
  // no wheel (CSS Overflow 3 §3.1), so a wheel over them chains on (GitHub's cards are overflow: hidden with room to move: 74
  // of 80 wheels of a paced scroll went to the engine and waited behind its 40 ms frames).
  for (size_t t = 1; t < trees.transformCount(); ++t) {
    const paint::TransformNode& node = trees.transform(static_cast<uint32_t>(t));
    if (!node.scrollNode || t == paint::PropertyTrees::kViewportScrollTranslation) continue;
    const paint::ScrollNode& s = trees.scroll(node.scrollNode);
    if (!s.area) continue;
    const gfx::Point lo = s.area->minimumScrollOffset(), hi = s.area->maximumScrollOffset();
    const bool x = lo.x < hi.x && scroll::userScrollable(*s.area, true), y = lo.y < hi.y && scroll::userScrollable(*s.area, false);
    if (!x && !y) continue;
    const gfx::Rect port = trees.transformToAncestor(node.parent, 0).mapRect(s.containerRect);
    if (x) r.scrollersX.push_back(place(port, scrollsWithRoot(node.parent)));
    if (y) r.scrollersY.push_back(place(port, scrollsWithRoot(node.parent)));
  }
  if (const style::ComputedStyle* rs = scroll::scrollerStyle(frame.layoutView().viewportScroller()))
    r.rootSnaps = rs->scrollSnapType().axis != style::ScrollSnapType::Axis::None;
  for (const auto& child : frame.children()) {
    const gfx::IntSize size = child->frameViewportSize();
    if (child->owner() && size.width > 0 && size.height > 0)
      r.mainThread.push_back(place(gfx::Rect(child->ownerContentOrigin(), gfx::Size(static_cast<float>(size.width), static_cast<float>(size.height))), true));
  }
  regions_ = r;
  return r;
}

void InteractiveWindow::commitFrame() {
  compositor::Commit c = std::move(pending_);
  pending_ = compositor::Commit();
  c.frame = ++commits_;
  c.deviceScaleFactor = dsf_;
  c.viewportPixels = pagePixels_;
  c.stripPixels = stripPixels_;
  c.tileSize = host_.tileSize();
  c.wheelId = appliedWheelId_;
  c.layered = layeredShown_;
  if (!c.layered) c.reason = frameTimes_.flatReason.empty() ? page_->mainFrame().compositingReason() : frameTimes_.flatReason;
  if (page_->mainFrame().hasLayoutView()) {
    const layout::ScrollableArea& area = page_->mainFrame().layoutView().viewportScroller();
    c.scroll = {area.scrollOffset(), area.minimumScrollOffset(), area.maximumScrollOffset(), appliedSync_};
    if (c.layered) c.regions = scrollHitRegions();
  }
  const double mark = monotonicNow();
  if (link_) {
    link_->commit(std::move(c));
  } else {
    compositor_->apply(std::move(c));
    frameTimes_.upload += millisSince(mark);
    drawCompositor(false);
  }
  presentNeeded_ = false;
}

void InteractiveWindow::drawCompositor(bool alone) {
  if (!compositor_) return;
  const compositor::Compositor::FrameStats drawn = compositor_->draw(nowSeconds());
  ++stats_.presents;
  // A wheel-notch animation steps in every draw, the one that ends a frame too: its steps go to the engine as they are drawn
  // (taken only by the loop's own draws, the last step of an animation that ended in a frame's draw never reached the engine,
  // which stayed 2 px short of the compositor).
  if (std::optional<compositor::ScrollSync> sync = compositor_->takeScrollSync()) {
    syncs_.push_back(*sync);
    requestFrame();
  }
  if (alone) {
    FrameTimes t;
    t.compositorFrame = true;
    t.present = drawn.drawMs;
    t.render = drawn.drawMs;
    t.presentedAt = monotonicNow();
    t.wheelId = appliedWheelId_;
    t.checkerboard = drawn.checkerboard;
    t.layered = compositor_->isLayered();
    if (frameObserver_) frameObserver_(t);
    return;
  }
  frameTimes_.present += drawn.drawMs;
  frameTimes_.presentedAt = monotonicNow();
  frameTimes_.checkerboard = drawn.checkerboard;
}

void InteractiveWindow::renderNow() {
  if (!page_ || page_->isTornDown() || !presenter_) return;
  if (relayoutNeeded_) return relayout();
  flushWheel();
  const double start = nowSeconds();
  frameRequested_ = false;
  nextFrameTime_ = start + kFrameInterval;
  // No task ran and no input but scrolls came since the last frame: repaint nothing the frame does not know is stale
  // (compositor.md §5; a scroll alone leaves a composited paint as it is).
  if (onlyScrolled_) page_->skipNextPaintInvalidation();
  const bool onlyScrolled = onlyScrolled_;
  onlyScrolled_ = true;
  const uint64_t paintsBefore = page_->mainFrame().paintCount(), changesBefore = page_->mainFrame().pageChanges();
  scrollOnlyFrame_ = onlyScrolled;
  changesBeforeFrame_ = changesBefore;
  applyScrollSyncs();
  if (page_->mainFrame().hasLayoutView()) compositorOffset_ = page_->mainFrame().layoutView().viewportScroller().scrollOffset();
  page_->renderingScheduler().runFrame();
  ++stats_.frames;
  frameTimes_.page = page_->lastRenderingTimes();
  refreshChrome();
  if (stripDirty_) paintStrip();
  syncClipboardToSystem();
  frameTimes_.wheelId = appliedWheelId_;
  frameTimes_.paints = page_->mainFrame().paintCount() - paintsBefore;
  // Scroll-only: nothing but scrolls came, and the page changed nothing in response (its scroll listeners, animations).
  frameTimes_.scrollOnly = onlyScrolled && page_->mainFrame().pageChanges() == changesBefore;
  if (frameTimes_.scrollOnly && frameTimes_.layered) stats_.scrollOnlyPaints += frameTimes_.paints;
  commitFrame();
  frameTimes_.render = millisSince(start);
  if (frameObserver_) frameObserver_(frameTimes_);
  frameTimes_ = FrameTimes();
}

// One turn of the loop without waiting: engine tasks (bounded), a rendering update when one is due, the strip, present.
void InteractiveWindow::step() {
  if (!page_ || page_->isTornDown() || !presenter_) return;
  const double now = nowSeconds();
  strip_.setTime(now);
  flushWheel();
  flushComposition();
  if (relayoutNeeded_) relayout();
  EventLoop& loop = page_->eventLoop();
  const bool networkBefore = !page_->isNetworkIdle();
  size_t ran = 0;
  const double until = now + kTaskBudget;
  const double tasksStart = monotonicNow();
  while (!held_ && monotonicNow() < until && loop.runOneTask()) ++ran;
  if (ran) frameTimes_.tasks += millisSince(tasksStart);
  if (ran > wakeTasks_) onlyScrolled_ = false;   // a task may change what is painted without saying so (a decoded image)
  wakeTasks_ = 0;
  // A decoded image, a finished fetch: not everything that changes what is painted asks for a rendering update itself.
  if (ran && (networkBefore || !page_->isNetworkIdle())) requestFrame();
  if (patchDeadline_ > 0 && now >= patchDeadline_ && !held_) {
    patchDeadline_ = 0;
    requestFrame();
  }
  if (frameRequested_ && now >= nextFrameTime_ && !held_) {
    rasterSoon();
    renderNow();
  } else {
    refreshChrome();
    if (stripDirty_) paintStrip();
    syncClipboardToSystem();
    if (presentNeeded_) {
      compositor::Commit c = std::move(pending_);   // the strip (and tiles) alone: not a new frame of the page
      pending_ = compositor::Commit();
      c.frame = 0;
      if (link_) link_->commit(std::move(c));
      else compositor_->apply(std::move(c)), drawCompositor(true);
      presentNeeded_ = false;
    }
    // An impl-side scroll animation (wheel notches) advances at the frame rate; its offset reaches the engine as syncs.
    if (compositor_ && compositor_->needsDraw() && now >= nextFrameTime_) {
      nextFrameTime_ = now + kFrameInterval;
      drawCompositor(true);
    }
  }
  if (cursorDirty_) updateCursor();
  updateTextInputRect();
}

bool InteractiveWindow::pumpUntil(const std::function<bool()>& done, double timeoutSeconds) {
  const double deadline = nowSeconds() + timeoutSeconds;
  while (!done()) {
    if (nowSeconds() > deadline || quit_ || page_->isTornDown()) return false;
    step();
    if (!page_->eventLoop().hasReadyTasks()) page_->eventLoop().waitForWork(0.002);
  }
  return true;
}

int InteractiveWindow::run() {
  std::string error;
  if (!presenter_ && !createWindow(&error)) {
    std::fprintf(stderr, "html_view: %s\n", error.c_str());
    return 1;
  }
  runLoop(nullptr, std::numeric_limits<double>::infinity());
  return 0;
}

bool InteractiveWindow::runLoop(const std::function<bool()>& done, double seconds) {
  if (!presenter_ || !page_) return false;
  const double deadline = nowSeconds() + seconds;
  auto dispatch = [this](SDL_Event& ev) {
    handleEvent(ev);
    if (ev.type == SDL_DROPFILE || ev.type == SDL_DROPTEXT) SDL_free(ev.drop.file);
  };
  while (!quit_ && !page_->isTornDown()) {
    if (done && done()) return true;
    if (nowSeconds() >= deadline) return false;
    // How long the loop may sleep: until the next frame or timer, a few ms while a fetch is in flight (its completion posts
    // a task from another thread and cannot wake SDL), a quarter second when there is nothing to do.
    double timeout = 0.25;
    EventLoop& loop = page_->eventLoop();
    if (frameRequested_) timeout = std::max(0.0, nextFrameTime_ - nowSeconds());
    else if (loop.hasReadyTasks()) timeout = 0;
    else {
      if (std::optional<double> next = loop.nextTimerDeadline()) timeout = std::min(timeout, std::max(0.0, *next - loop.now()));
      if (!page_->isNetworkIdle()) timeout = std::min(timeout, 0.004);
      if (strip_.animates(stripState_)) timeout = std::min(timeout, 0.033);
    }
    if (patchDeadline_ > 0) timeout = std::min(timeout, std::max(0.0, patchDeadline_ - nowSeconds()));
    timeout = std::min(timeout, std::max(0.0, deadline - nowSeconds()));
    // Raster-ahead (compositor.md §4): idle time goes to the interest rect's tiles, nearest the viewport first, one per turn.
    if (timeout > 0.001 && !held_ && rasterAhead()) timeout = 0;
    SDL_Event ev;
    if (presenter_->waitEvent(&ev, timeout)) {
      dispatch(ev);
      while (presenter_->waitEvent(&ev, 0)) dispatch(ev);
    }
    mods_ = presenter_->modifierState();
    step();
  }
  return false;
}

// --- chrome: title, address, buttons, errors ---------------------------------------------------------------------------

void InteractiveWindow::refreshChrome() {
  Frame& main = page_->mainFrame();
  dom::Document* doc = main.document();
  String url = doc ? doc->url().toString() : String();
  if (url == "about:blank") url = String::emptyString();
  if (url != shownURL_) {
    shownURL_ = url;
    strip_.setLocation(url);
    stripDirty_ = true;
    chromeDirty_ = true;
  }
  if (chromeDirty_ || (doc && !doc->title().isEmpty() && doc->title().toUtf8() != windowTitle_)) {
    chromeDirty_ = false;
    String title = doc ? doc->title() : String();
    std::string text = !title.isEmpty() ? title.toUtf8() : (!url.isEmpty() ? url.toUtf8() : options_.title);
    if (text != windowTitle_) {
      windowTitle_ = text;
      presenter_->setTitle(text);
    }
  }
  StripState state;
  state.canGoBack = main.loader().canGoBack();
  state.canGoForward = main.loader().canGoForward();
  state.loading = !page_->isLoadComplete();
  state.dark = darkStrip_;
  if (!stripStateKnown_ || state.canGoBack != stripState_.canGoBack || state.canGoForward != stripState_.canGoForward ||
      state.loading != stripState_.loading || state.dark != stripState_.dark) {
    stripState_ = state;
    stripStateKnown_ = true;
    stripDirty_ = true;
  }
  if (strip_.animationPhase(stripState_) != stripBlinkPhase_) stripDirty_ = true;
  if (page_->loadFailed()) {
    if (!failureShown_) {
      failureShown_ = true;
      showFailure();
    }
  } else {
    failureShown_ = false;
  }
}

// A navigation that failed leaves the old page showing; like Chrome, show an error page for the address instead.
void InteractiveWindow::showFailure() {
  ++stats_.failurePages;
  const std::string message = page_->mainFrame().loader().lastError();
  std::string html =
      "<!doctype html><meta charset=utf-8><title>This page can\xE2\x80\x99t be reached</title>"
      "<body style=\"font:14px system-ui,Helvetica,sans-serif;color:#5f6368;margin:0;padding:96px 24px;max-width:600px\">"
      "<h1 style=\"font-size:24px;font-weight:500;color:#202124\">This page can\xE2\x80\x99t be reached</h1><p>" +
      htmlEscape(message.empty() ? "The page could not be loaded." : message) + "</p>";
  url::URL base = pendingURL_.empty() ? url::URL::parse(std::string_view("about:blank")) : url::URL::parse(std::string_view(pendingURL_));
  if (!base.isValid()) base = url::URL::parse(std::string_view("about:blank"));
  page_->loadHTML(String::fromUtf8(html), base);
  requestFrame();
}

void InteractiveWindow::navigateTo(const std::string& urlOrPath) {
  std::optional<url::URL> u = HeadlessRenderer::resolveURLOrPath(expandHome(urlOrPath));
  failureShown_ = false;
  if (!u) {
    pendingURL_.clear();
    page_->mainFrame().loader().stopAllLoaders();
    page_->loadHTML(String::fromUtf8("<!doctype html><meta charset=utf-8><title>Invalid address</title><body style=\"font:14px system-ui,sans-serif;padding:96px 24px\"><h1>Invalid address</h1><p>" + htmlEscape(urlOrPath) + "</p>"),
                    url::URL::parse(std::string_view("about:blank")));
    requestFrame();
    return;
  }
  pendingURL_ = u->serialize();
  page_->load(*u);
  requestFrame();
}

bool InteractiveWindow::open(const std::string& urlOrPath, std::string* error) {
  if (urlOrPath.empty() || urlOrPath == "about:blank") {
    page_->load(url::URL::parse(std::string_view("about:blank")));
    if (presenter_) focusAddressBar();
    return true;
  }
  std::optional<url::URL> u = HeadlessRenderer::resolveURLOrPath(expandHome(urlOrPath));
  if (!u) {
    if (error) *error = "invalid URL or path: " + urlOrPath;
    return false;
  }
  pendingURL_ = u->serialize();
  page_->load(*u);
  return true;
}

void InteractiveWindow::openNewWindow(const url::URL& u) {
  const std::string url = u.serialize();
  newWindows_.push_back(url);
  if (options_.smoke) return;
  if (options_.executablePath.empty()) {
    navigateTo(url);  // no way to start another window: the page opens here
    return;
  }
  spawnWindow(url);
}

// target=_blank, window.open and a form with a new target: another html_view process shows the URL.
void InteractiveWindow::spawnWindow(const std::string& url) {
  static bool reaping = false;
  if (!reaping) {
    std::signal(SIGCHLD, SIG_IGN);
    reaping = true;
  }
  std::string exe = options_.executablePath, arg = url;
  char* argv[] = {exe.data(), arg.data(), nullptr};
  pid_t pid = 0;
  if (posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv, environ) != 0) navigateTo(url);
}

void InteractiveWindow::consoleMessage(int level, const String& text) {
  if (level >= options_.logLevel) std::fprintf(stderr, "%s\n", text.toUtf8().c_str());
}

// --- cursor, IME, clipboard ------------------------------------------------------------------------------------------------

void InteractiveWindow::setCursor(const String& css) {
  cursorKeyword_ = css.toUtf8();
  cursorDirty_ = true;
}

void InteractiveWindow::updateCursor() {
  cursorDirty_ = false;
  sdlinput::CursorChoice choice;
  const bool overStrip = lastMouse_.y < AddressStrip::kHeight && pressTarget_ != PressTarget::Page;
  if (overStrip) {
    switch (strip_.hovered()) {
      case StripPart::Field: choice.cursor = SDL_SYSTEM_CURSOR_IBEAM; break;
      case StripPart::Back: case StripPart::Forward: case StripPart::Reload: choice.cursor = SDL_SYSTEM_CURSOR_HAND; break;
      default: break;
    }
  } else {
    String keyword = String::fromUtf8(cursorKeyword_);
    if (keyword.isEmpty() || keyword == "auto") {
      // CSS UI 4 §5.1 auto: the text cursor over text and editable content, the arrow elsewhere (Chrome's SelectCursor).
      keyword = String("default");
      Frame& main = page_->mainFrame();
      if (mouseInPage_ && main.hasLayoutView() && main.document()) {
        paint::HitTestResult hit;
        paint::HitTestRequest request;
        request.flags = paint::HitTestRequest::ReadOnly | paint::HitTestRequest::AllowChildFrameContent | paint::HitTestRequest::TextOffsets;
        const gfx::Point p = toPage(static_cast<int>(lastMouse_.x), static_cast<int>(lastMouse_.y));
        if (paint::hitTest(main.layoutView(), gfx::LayoutPoint(gfx::LayoutUnit(p.x), gfx::LayoutUnit(p.y)), request, hit)) {
          dom::Element* e = hit.innerElement;
          const bool field = e && (dynamic_cast<html::HTMLInputElement*>(e) != nullptr || e->localName() == "textarea");
          if (hit.textPosition || field) keyword = String("text");
        }
      }
    }
    choice = sdlinput::cursorFor(keyword.view());
  }
  if (!cursorShown_ || choice.cursor != shownCursor_.cursor || choice.hidden != shownCursor_.hidden) {
    presenter_->setCursor(choice);
    shownCursor_ = choice;
    cursorShown_ = true;
  }
}

// IME candidates appear at the caret of the field being edited.
void InteractiveWindow::updateTextInputRect() {
  gfx::IntRect rect;
  if (strip_.editing()) {
    gfx::Rect r = strip_.caretRect();
    rect = gfx::IntRect(static_cast<int>(r.x), static_cast<int>(r.y), std::max(1, static_cast<int>(r.width)), static_cast<int>(r.height));
  } else if (dom::Element* focused = page_->focusController().focusedElement()) {
    Frame& frame = page_->focusController().focusedFrame();
    CaretRect caret = frame.editor().caretRect();
    if (caret.visible && frame.hasLayoutView()) {
      gfx::Point scroll = frame.layoutView().viewportScroller().scrollOffset();
      rect = gfx::IntRect(static_cast<int>(caret.rect.x - scroll.x), static_cast<int>(caret.rect.y - scroll.y + AddressStrip::kHeight),
                          std::max(1, static_cast<int>(caret.rect.width)), static_cast<int>(caret.rect.height));
    } else {
      (void)focused;
      rect = textInputRect_;
    }
  }
  if (!(rect == textInputRect_)) {
    textInputRect_ = rect;
    presenter_->setTextInputRect(rect);
  }
}

// The page's clipboard (Editor::clipboardText, also navigator.clipboard.writeText) and the system's are kept equal: the system
// text is read before the page may paste it, and what the page copied is published after every turn.
void InteractiveWindow::syncClipboardFromSystem() {
  String system = String::fromUtf8(presenter_->clipboardText());
  if (system != systemClipboard_) {
    systemClipboard_ = system;
    Editor::setClipboardText(system);
    editorClipboard_ = system;
  }
}

void InteractiveWindow::syncClipboardToSystem() {
  const String& now = Editor::clipboardText();
  if (now != editorClipboard_) {
    editorClipboard_ = now;
    systemClipboard_ = now;
    presenter_->setClipboardText(now.toUtf8());
  }
}

// --- events --------------------------------------------------------------------------------------------------------------

void InteractiveWindow::handleEvent(const SDL_Event& e) {
  if (!page_ || page_->isTornDown() || !presenter_) return;
  if (e.type != SDL_MOUSEWHEEL) onlyScrolled_ = false;
  const double mark = monotonicNow();
  dispatchEvent(e);
  frameTimes_.input += millisSince(mark);
}

void InteractiveWindow::dispatchEvent(const SDL_Event& e) {
  if (e.type != SDL_MOUSEWHEEL) flushWheel();
  switch (e.type) {
    case SDL_QUIT: quit_ = true; break;
    case SDL_WINDOWEVENT: handleWindow(e.window); break;
    case SDL_MOUSEMOTION: handleMouseMotion(e.motion); break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: handleMouseButton(e.button); break;
    case SDL_MOUSEWHEEL: handleWheel(e.wheel); break;
    case SDL_KEYDOWN:
    case SDL_KEYUP: handleKey(e.key); break;
    case SDL_TEXTINPUT: handleText(e.text); break;
    case SDL_TEXTEDITING: handleEditing(e.edit); break;
    case SDL_DROPFILE:
      if (e.drop.file) navigateTo(e.drop.file);
      break;
    default: break;
  }
}

void InteractiveWindow::handleWindow(const SDL_WindowEvent& w) {
  switch (w.event) {
    case SDL_WINDOWEVENT_SIZE_CHANGED:
    case SDL_WINDOWEVENT_RESIZED:
    case SDL_WINDOWEVENT_DISPLAY_CHANGED:
      if (presenter_->windowSize() != window_ || presenter_->outputSize().width != static_cast<int>(std::lround(window_.width * dsf_))) relayoutNeeded_ = true;
      break;
    case SDL_WINDOWEVENT_EXPOSED:
      if (compositor_) drawCompositor(true);   // the textures are all there: draw them again
      break;
    case SDL_WINDOWEVENT_FOCUS_GAINED:
    case SDL_WINDOWEVENT_FOCUS_LOST: {
      windowFocused_ = w.event == SDL_WINDOWEVENT_FOCUS_GAINED;
      // The OS appearance may have changed while the window was in the background.
      if (windowFocused_ && options_.appearanceProbe) {
        const bool dark = options_.appearanceProbe();
        if (dark != darkStrip_) {
          darkStrip_ = dark;
          chromeDirty_ = true;
        }
      }
      FocusController& focus = page_->focusController();
      focus.setActive(windowFocused_);
      focus.setFocused(windowFocused_ && !strip_.editing());
      if (!windowFocused_) leavePage();
      stripDirty_ = true;
      requestFrame();
      break;
    }
    case SDL_WINDOWEVENT_LEAVE:
      if (pressTarget_ == PressTarget::None) leavePage();
      strip_.mouseLeft();
      stripDirty_ = true;
      cursorDirty_ = true;
      break;
    default: break;
  }
}

void InteractiveWindow::sendMouse(PlatformMouseEvent::Type type, gfx::Point css, int button, int clickCount) {
  PlatformMouseEvent m;
  m.type = type;
  m.position = css;
  m.button = button;
  m.buttons = buttons_;
  m.clickCount = clickCount;
  m.modifiers = sdlinput::modifiersFrom(mods_);
  m.timeStamp = page_->nowMs();
  page_->mainFrame().eventHandler().handleMouse(m);
}

void InteractiveWindow::leavePage() {
  if (!mouseInPage_) return;
  mouseInPage_ = false;
  sendMouse(PlatformMouseEvent::Leave, toPage(static_cast<int>(lastMouse_.x), static_cast<int>(lastMouse_.y)), 0, 0);
  requestFrame();
}

void InteractiveWindow::handleMouseMotion(const SDL_MouseMotionEvent& e) {
  lastMouse_ = gfx::Point(static_cast<float>(e.x), static_cast<float>(e.y));
  buttons_ = sdlinput::buttonsFrom(e.state);
  cursorDirty_ = true;
  const bool strip = pressTarget_ == PressTarget::Strip || (pressTarget_ == PressTarget::None && e.y < AddressStrip::kHeight);
  if (strip) {
    leavePage();
    strip_.mouseMove(lastMouse_, (buttons_ & 1) != 0);
    stripDirty_ = true;
    return;
  }
  if (strip_.hovered() != StripPart::None) {
    strip_.mouseLeft();
    stripDirty_ = true;
  }
  mouseInPage_ = true;
  sendMouse(PlatformMouseEvent::Move, toPage(e.x, e.y), 0, 0);
  requestFrame();
}

void InteractiveWindow::handleMouseButton(const SDL_MouseButtonEvent& e) {
  flushComposition();
  mods_ = presenter_->modifierState();
  lastMouse_ = gfx::Point(static_cast<float>(e.x), static_cast<float>(e.y));
  cursorDirty_ = true;
  const bool down = e.type == SDL_MOUSEBUTTONDOWN;
  const int bit = sdlinput::buttonBit(e.button);
  if (down) {
    buttons_ |= bit;
    if (pressTarget_ == PressTarget::None) {
      if (e.y < AddressStrip::kHeight) {
        pressTarget_ = PressTarget::Strip;
        const bool wasEditing = strip_.editing();
        strip_.mouseDown(lastMouse_, e.clicks);
        if (strip_.editing() && !wasEditing) focusAddressBar();
      } else {
        if (strip_.editing()) releaseAddressBar(true);
        pressTarget_ = PressTarget::Page;
      }
      presenter_->captureMouse(true);
    }
    stripDirty_ = true;
    if (pressTarget_ == PressTarget::Page) {
      mouseInPage_ = true;
      syncClipboardFromSystem();
      sendMouse(PlatformMouseEvent::Down, toPage(e.x, e.y), sdlinput::pointerButton(e.button), std::max<int>(1, e.clicks));
    }
  } else {
    buttons_ &= ~bit;
    if (pressTarget_ == PressTarget::Strip) {
      stripPartActivated(strip_.mouseUp(lastMouse_));
      stripDirty_ = true;
    } else if (pressTarget_ == PressTarget::Page) {
      sendMouse(PlatformMouseEvent::Up, toPage(e.x, e.y), sdlinput::pointerButton(e.button), std::max<int>(1, e.clicks));
    }
    if (buttons_ == 0) {
      pressTarget_ = PressTarget::None;
      presenter_->captureMouse(false);
    }
  }
  requestFrame();
}

// Wheel events that arrive together (a trackpad sends one every few ms) reach the page as one, as Chrome coalesces them
// before each frame: one hit test, one wheel event and one scroll instead of one per SDL event. They are sent before the
// next event of another kind, the next turn's tasks and the next frame (flushWheel).
void InteractiveWindow::handleWheel(const SDL_MouseWheelEvent& e) {
  if (e.mouseY < AddressStrip::kHeight) return;
  PlatformWheelEvent w = wheel_.map(e, toPage(e.mouseX, e.mouseY), buttons_, sdlinput::modifiersFrom(mods_), nowSeconds());
  if (pendingWheel_ && pendingWheel_->precise == w.precise && pendingWheel_->position == w.position && pendingWheel_->modifiers == w.modifiers &&
      pendingWheel_->buttons == w.buttons) {
    pendingWheel_->deltaX += w.deltaX;
    pendingWheel_->deltaY += w.deltaY;
    pendingWheelId_ = std::max(pendingWheelId_, e.timestamp);
    return;
  }
  flushWheel();
  pendingWheel_ = w;
  pendingWheelId_ = e.timestamp;
}

void InteractiveWindow::flushWheel() {
  if (!pendingWheel_ || !page_ || page_->isTornDown()) return;
  const double mark = monotonicNow();
  const PlatformWheelEvent w = *pendingWheel_;
  pendingWheel_.reset();
  appliedWheelId_ = std::max(appliedWheelId_, pendingWheelId_);
  if (!routeWheel(w, pendingWheelId_)) {
    onlyScrolled_ = false;
    page_->mainFrame().eventHandler().handleWheel(w);
  }
  requestFrame();  // a scroll offset change does not ask for an update itself
  frameTimes_.input += millisSince(mark);
}

// Single-thread mode: the window's own compositor gets the wheel first, as the UI thread's does (threaded_window.cpp). When
// it scrolls, the frame is drawn at once and the engine dispatches the wheel event without cancelling or scrolling.
bool InteractiveWindow::routeWheel(const PlatformWheelEvent& w, uint32_t) {
  if (!compositor_ || !compositing_ || !compositor_->scrollByWheel(w, nowSeconds())) return false;
  if (std::optional<compositor::ScrollSync> sync = compositor_->takeScrollSync()) syncs_.push_back(*sync);
  drawCompositor(true);
  page_->mainFrame().eventHandler().dispatchCompositorWheel(w);
  return true;
}

// Threaded mode: the UI thread's compositor scrolled (and, for a wheel, the event is still to be dispatched here).
void InteractiveWindow::compositorScrolled(const compositor::ScrollSync& sync, const SDL_MouseWheelEvent* e) {
  if (!page_ || page_->isTornDown()) return;
  if (sync.id) {
    syncs_.push_back(sync);
    compositorOffset_ = compositorOffset_ + sync.delta;
  }
  if (e) {
    if (e->mouseY >= AddressStrip::kHeight)
      page_->mainFrame().eventHandler().dispatchCompositorWheel(
          wheel_.map(*e, toPage(e->mouseX, e->mouseY), buttons_, sdlinput::modifiersFrom(mods_), nowSeconds()));
    appliedWheelId_ = std::max(appliedWheelId_, e->timestamp);
  }
  requestFrame();
}

bool InteractiveWindow::rasterAhead() {
  if (!layeredShown_ || !page_ || page_->isTornDown()) return false;
  host_.setPriorityOffset(compositor_ ? compositor_->scrollOffset() : compositorOffset_);
  compositor::Commit c;
  const bool did = host_.rasterAhead(c);
  const compositor::LayerTreeHost::Counters counters = host_.takeCounters();   // idle work, not a frame's
  stats_.aheadTiles += counters.tiles;
  stats_.rasterPixels += counters.pixels;
  if (!did) return false;
  c.frame = 0;
  if (link_) link_->commit(std::move(c));
  else compositor_->apply(std::move(c));
  return true;
}

// Smoothness first (cc's TileManager): tiles the compositor shows or is about to are rasterized before a rendering update, for up
// to 8 ms, and go to it at once. An animating page renders a frame every vsync, which left raster-ahead (idle time only) none.
void InteractiveWindow::rasterSoon() {
  if (!layeredShown_ || !page_ || page_->isTornDown()) return;
  host_.setPriorityOffset(compositor_ ? compositor_->scrollOffset() : compositorOffset_);
  compositor::Commit c;
  const double start = monotonicNow();
  while (monotonicNow() - start < 0.008 && host_.rasterSoon(c)) {
  }
  const compositor::LayerTreeHost::Counters counters = host_.takeCounters();
  stats_.aheadTiles += counters.tiles;
  stats_.rasterPixels += counters.pixels;
  if (c.tiles.empty()) return;
  c.frame = 0;
  if (link_) link_->commit(std::move(c));
  else compositor_->apply(std::move(c));
}

void InteractiveWindow::flushComposition() {
  flushPendingKey();
  if (!compositionEndPending_) return;
  compositionEndPending_ = false;
  if (composing_) {
    composing_ = false;
    PlatformCompositionEvent end;
    end.type = PlatformCompositionEvent::End;
    page_->mainFrame().eventHandler().handleComposition(end);
  }
}

void InteractiveWindow::handleKey(const SDL_KeyboardEvent& e) {
  flushComposition();
  mods_ = e.keysym.mod;
  PlatformKeyEvent k = sdlinput::keyEvent(e);
  if (k.type != PlatformKeyEvent::Up && browserShortcut(k, e.keysym.mod)) {
    haveLastKey_ = false;
    return;
  }
  if (strip_.editing()) {
    applyStripKey(strip_.handleKey(k));
    stripDirty_ = true;
    return;
  }
  // Option+letter types a composed character ("a" with Option is "å"): the key value is the text the SDL_TEXTINPUT after this
  // event carries, so the keydown waits for it (flushPendingKey sends it as is when no text comes).
  if (k.type == PlatformKeyEvent::RawDown && (k.modifiers & kModifierAlt)) {
    pendingKey_ = k;
    havePendingKey_ = true;
    pendingKeyMods_ = e.keysym.mod;
    return;
  }
  dispatchKey(k, e.keysym.mod);
}

void InteractiveWindow::dispatchKey(const PlatformKeyEvent& k, uint16_t sdlMods) {
  if (k.type != PlatformKeyEvent::Up) {
    lastKey_ = k;
    haveLastKey_ = true;
  }
  syncClipboardFromSystem();
  const bool consumed = page_->mainFrame().eventHandler().handleKey(k);
  if (!consumed && k.type != PlatformKeyEvent::Up) editingShortcut(k, sdlMods);
  requestFrame();
}

void InteractiveWindow::flushPendingKey() {
  if (!havePendingKey_) return;
  havePendingKey_ = false;
  dispatchKey(pendingKey_, pendingKeyMods_);
}

void InteractiveWindow::handleText(const SDL_TextInputEvent& e) {
  const String text = sdlinput::stringFromUtf8(e.text);
  if (havePendingKey_) {
    if (!strip_.editing() && !composing_ && sdlinput::typesCharacter(pendingKey_) && !text.isEmpty()) {
      pendingKey_.key = text;
    }
    flushPendingKey();
  }
  if (strip_.editing()) {
    strip_.insertText(text);
    stripDirty_ = true;
    return;
  }
  if (composing_) {  // the IME commits: composition end carries the text, which the editor inserts
    composing_ = false;
    compositionEndPending_ = false;
    PlatformCompositionEvent end;
    end.type = PlatformCompositionEvent::End;
    end.data = text;
    page_->mainFrame().eventHandler().handleComposition(end);
    requestFrame();
    return;
  }
  PlatformKeyEvent k = sdlinput::textEvent(e.text, haveLastKey_ ? &lastKey_ : nullptr, sdlinput::modifiersFrom(mods_));
  page_->mainFrame().eventHandler().handleKey(k);
  requestFrame();
}

// IME composition (SDL_TEXTEDITING): start/update while text is being composed. An empty update ends it, but the committed
// text arrives in the SDL_TEXTINPUT that follows, so the end waits for it (or for the next event or turn).
void InteractiveWindow::handleEditing(const SDL_TextEditingEvent& e) {
  const String text = sdlinput::stringFromUtf8(e.text);
  if (strip_.editing()) {
    strip_.setComposition(text);
    stripDirty_ = true;
    return;
  }
  if (text.isEmpty()) {
    if (composing_) compositionEndPending_ = true;
    return;
  }
  compositionEndPending_ = false;
  EventHandler& handler = page_->mainFrame().eventHandler();
  PlatformCompositionEvent c;
  if (!composing_) {
    composing_ = true;
    c.type = PlatformCompositionEvent::Start;
    handler.handleComposition(c);
  }
  c.type = PlatformCompositionEvent::Update;
  c.data = text;
  handler.handleComposition(c);
  requestFrame();
}

// --- browser commands --------------------------------------------------------------------------------------------------------

bool InteractiveWindow::focusIsEditable() {
  dom::Element* e = page_->focusController().focusedElement();
  if (!e) return false;
  if (auto* input = dynamic_cast<html::HTMLInputElement*>(e)) return isTextField(input->inputType());
  if (e->isHTMLElement()) {
    if (e->localName() == "textarea") return true;
    if (static_cast<html::HTMLElement*>(e)->isContentEditable()) return true;
  }
  return e->document().designMode() == "on";
}

void InteractiveWindow::focusAddressBar() {
  if (!strip_.editing()) strip_.beginEditing(true);
  else strip_.setSelection(0, strip_.text().length());
  page_->focusController().setFocused(false);
  stripDirty_ = true;
}

void InteractiveWindow::releaseAddressBar(bool) {
  if (strip_.editing()) strip_.cancelEditing();
  page_->focusController().setFocused(windowFocused_);
  stripDirty_ = true;
}

void InteractiveWindow::applyStripKey(const AddressStrip::KeyResult& r) {
  if (r.navigate) {
    strip_.setLocation(String::fromUtf8(*r.navigate));
    page_->focusController().setFocused(windowFocused_);
    navigateTo(*r.navigate);
  } else if (r.cancelled) {
    page_->focusController().setFocused(windowFocused_);
  }
}

void InteractiveWindow::stripPartActivated(StripPart part) {
  FrameLoader& loader = page_->mainFrame().loader();
  switch (part) {
    case StripPart::Back:
      if (loader.canGoBack()) loader.traverseByDelta(-1);
      break;
    case StripPart::Forward:
      if (loader.canGoForward()) loader.traverseByDelta(1);
      break;
    case StripPart::Reload:
      if (!page_->isLoadComplete()) loader.stopAllLoaders();
      else loader.reload();
      break;
    default: break;
  }
  requestFrame();
}

// Shortcuts the browser takes before the page sees the key (the page cannot cancel them, as in Chrome).
bool InteractiveWindow::browserShortcut(const PlatformKeyEvent& k, uint16_t mod) {
  const bool primary = sdlinput::hasPrimaryModifier(mod), alt = mod & KMOD_ALT;
  const bool editing = strip_.editing();
  auto is = [&](const char* key) { return k.key == key; };
  auto lower = [&](char c) { return k.key.length() == 1 && (k.key[0] | 0x20) == static_cast<char16_t>(c); };
  auto navigate = [&](int delta) {
    FrameLoader& loader = page_->mainFrame().loader();
    if (delta < 0 ? loader.canGoBack() : loader.canGoForward()) loader.traverseByDelta(delta);
    requestFrame();
    return true;
  };
  if (primary && !alt) {
    if (lower('q') || lower('w')) return quit_ = true;
    if (lower('l')) return focusAddressBar(), true;
    if (lower('r')) {
      if (!k.repeat) page_->mainFrame().loader().reload();
      return true;
    }
    if (is("[")) return k.repeat || navigate(-1);
    if (is("]")) return k.repeat || navigate(1);
  }
  if (is("F5") && !primary) {
    if (!k.repeat) page_->mainFrame().loader().reload();
    return true;
  }
  if (is("F6")) return focusAddressBar(), true;
  // Back and forward by arrow keys, unless the arrow means something to a text field (word motion with Alt, line ends with Command).
  if ((is("ArrowLeft") || is("ArrowRight")) && (alt != primary) && !editing && !focusIsEditable())
    return k.repeat || navigate(is("ArrowLeft") ? -1 : 1);
  if (is("Escape") && !editing && !page_->isLoadComplete()) {
    page_->mainFrame().loader().stopAllLoaders();
    return false;  // the page still gets the key
  }
  return false;
}

// The editing commands of the system menu, run when the page left the key alone (Chrome: the Edit menu).
void InteractiveWindow::editingShortcut(const PlatformKeyEvent& k, uint16_t mod) {
  if (!sdlinput::hasPrimaryModifier(mod) || (mod & KMOD_ALT) || k.key.length() != 1) return;
  Editor& editor = page_->focusController().focusedFrame().editor();
  switch (k.key[0] | 0x20) {
    case 'c': editor.copy(); break;
    case 'x': editor.cut(); break;
    case 'v': editor.paste(); break;
    case 'z': editor.execCommand(String((mod & KMOD_SHIFT) ? "redo" : "undo"), false, String::emptyString()); break;
    default: break;
  }
}

}  // namespace web::browser

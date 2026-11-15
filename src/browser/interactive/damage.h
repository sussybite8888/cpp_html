// Damage tracking for the interactive window (docs/design/browser.md §8: "repaints only damaged rects (paint keeps the
// previous display list and diffs ...)"). The previous frame's display list is kept; the next one is compared with it item
// by item, each item together with the transform and clip it draws under (a small interpreter of the structural items), so
// that a change to a Transform or Clip item also damages the draws below it. What differs is turned into device-pixel
// rectangles; the window re-rasterizes exactly those (RasterOptions::damage) and uploads exactly those to the texture.
//
// Scrolling is special-cased the way compositors do: when the first structural difference between two frames is a
// Transform that moved by a whole number of device pixels (a scroll translation), the pixels already on the surface are
// moved (ScrollBlit) and only the strip the scroll exposed, the draws that do not scroll (fixed boxes, overlay scrollbars)
// and the genuinely changed items are painted again.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "paint/display_list.h"

namespace web::browser {

// Pixels of `dest` (device px, surface space) are copied from `dest` moved by (-dx, -dy) before anything is painted again.
struct ScrollBlit {
  gfx::IntRect dest;
  int dx = 0, dy = 0;
};

struct DamageResult {
  enum class Kind : uint8_t { None, Partial, Full, ScrollBlit } kind = Kind::None;
  std::optional<ScrollBlit> blit;
  std::vector<gfx::IntRect> rects;  // device px, surface space, disjoint-ish and clipped to the surface; paint these again
  // Every rectangle whose pixels changed (the blit's destination and `rects`): what the texture must receive.
  std::vector<gfx::IntRect> uploads() const;
  int64_t area() const;  // device pixels in `rects`
};

class DisplayListDamage {
 public:
  // Compares `next` with the list the surface shows and remembers it as the one the surface will show. The first call,
  // and a call after reset(), a change of size or of scale factor, damages the whole surface (Kind::Full). `rootScroll` is
  // the root scroller's offset (CSS px) the list was painted at, when the caller knows it: a change of it is a scroll of the
  // whole viewport even where no single transform item says so.
  DamageResult update(RefPtr<const paint::DisplayList> next, gfx::IntSize viewportCss, float deviceScaleFactor,
                      std::optional<gfx::Point> rootScroll = std::nullopt);
  // A composited layer's invalidation (compositor.md §4): the CSS px rectangles, in the list's own space, where `next` draws
  // differently from the list given last time (everything the first time). Nothing is clipped to a viewport: a layer's tiles
  // cover what was recorded, and an item the interest rect newly takes in or leaves out is a change where it is.
  std::vector<gfx::Rect> changedRects(RefPtr<const paint::DisplayList> next);
  // Where the list given last to changedRects draws (each draw's visible extent, effects included), list space CSS px.
  std::vector<gfx::Rect> inkRects() const;
  // The surface was lost or cleared: the next update repaints everything.
  void reset();
  bool hasPrevious() const { return previous_ != nullptr; }

 private:
  struct Entry {
    const paint::DisplayItem* item = nullptr;
    gfx::AffineTransform ctm;  // after the item
    gfx::Rect clip;            // after the item, viewport space CSS px
    gfx::Rect bounds;          // a draw's visible bounds (the extent of its widest effect layer); empty otherwise
    gfx::Rect contentClip;     // the clip items alone (not the viewport), viewport space CSS px; meaningful when contentClipped
    uint32_t layerEnd = 0;     // BeginLayer: index of its EndLayer (0: none)
    bool isDraw = false;
    bool contentClipped = false;
  };
  struct Walk {
    std::vector<Entry> entries;
    std::vector<gfx::Rect> backdropExtents;  // layers whose backdrop filter reads the pixels behind them
    std::optional<size_t> scrollEnd;         // the Restore that ends the overridden Transform's scope
  };
  struct Override {
    size_t index;
    gfx::AffineTransform transform;
  };
  Walk walk(const paint::DisplayList&, gfx::Rect viewport, const Override* override_) const;
  void diff(const Walk& before, const Walk& after, std::vector<gfx::Rect>& out) const;
  std::vector<std::pair<size_t, size_t>> uniqueAnchors(const std::vector<Entry>& a, size_t a0, size_t a1, const std::vector<Entry>& b,
                                                       size_t b0, size_t b1) const;
  std::optional<DamageResult> tryScrollBlit(const paint::DisplayList& next, const Walk& before, const Walk& after, gfx::Rect viewport, float dsf);
  std::optional<DamageResult> tryRootScrollBlit(const Walk& before, const Walk& after, gfx::Rect viewport, float dsf, gfx::Point delta, int dx,
                                                int dy) const;
  bool sameEntry(const Entry& x, const Entry& y) const;
  void addBackdropExtents(std::vector<gfx::Rect>& css, std::initializer_list<const Walk*> walks) const;

  RefPtr<const paint::DisplayList> previous_;
  Walk previousWalk_;
  gfx::IntSize viewport_;
  float dsf_ = 0;
  std::optional<gfx::Point> previousRootScroll_;
};

// Whole-item equality used by the diff (exposed for tests): two items that draw the same pixels under the same state.
bool displayItemsEqual(const paint::DisplayItem& a, const paint::DisplayItem& b);
bool displayListsEqual(const paint::DisplayList* a, const paint::DisplayList* b);
// Rect algebra the window shares: `a` minus `b` as up to four rectangles, and a greedy merge to at most `maxCount`.
std::vector<gfx::IntRect> subtractRect(const gfx::IntRect& a, const gfx::IntRect& b);
void mergeRects(std::vector<gfx::IntRect>& rects, size_t maxCount);

}  // namespace web::browser

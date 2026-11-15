// The compositor (docs/design/compositor.md): Chrome's impl thread for html_view. It keeps the layers of the newest Commit
// with their tiles as presenter textures, owns the root scroller's offset while the user scrolls, and draws frames from the
// tiles it has: a wheel with no main-thread scrolling reason moves the offset and is presented at once, whatever the engine
// is doing, and the engine learns the offset from the ScrollSync at its next rendering update. It never draws with
// cpp_canvas: tiles arrive rasterized, and composing them is texture copies (SDL_RenderCopy at the display's scale).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "browser/compositor/compositor_frame.h"
#include "browser/input/event_handler.h"
#include "browser/scroll/scroll_animation.h"

namespace web::browser {
class Presenter;
}

namespace web::browser::compositor {

class Compositor {
 public:
  explicit Compositor(Presenter&);
  ~Compositor();
  Compositor(const Compositor&) = delete;
  Compositor& operator=(const Compositor&) = delete;

  // A new main frame (or the tiles raster-ahead produced since: a Commit with `frame` 0 carries only tiles).
  void apply(Commit&&);

  // Chrome's InputHandler::ScrollBegin/ScrollUpdate: a wheel over the page (CSS px in the viewport) either scrolls the root
  // here (true) or must go to the engine (false: a main-thread reason, a blocking listener, a scroller this does not scroll).
  bool scrollByWheel(const PlatformWheelEvent&, double nowSeconds);
  // The offset change not yet sent to the engine, if any (it is then counted as sent).
  std::optional<ScrollSync> takeScrollSync();
  // Why the last wheel that went to the engine went there (cc's MainThreadScrollingReasons), and how many went so far.
  const std::string& lastMainThreadReason() const { return mainThreadReason_; }
  uint64_t mainThreadWheels() const { return mainThreadWheels_; }

  // Something changed since the last frame (a commit, tiles, a scroll, a running animation).
  bool needsDraw() const { return needsDraw_ || animation_.has_value(); }
  void redrawAll() { needsDraw_ = fullDamage_ = true; }   // the window lost its pixels (SDL_WINDOWEVENT_EXPOSED)
  struct FrameStats {
    double drawMs = 0;           // composing and presenting
    int64_t checkerboard = 0;    // viewport device px with no tile to show
    int tilesDrawn = 0, uploads = 0;
    bool settled = false;        // drawn from the patches: equal to a full repaint at the committed offset
  };
  // Draws the frame for `nowSeconds` (advancing an impl-side scroll animation) and presents it.
  FrameStats draw(double nowSeconds);

  gfx::Point scrollOffset() const { return offset_; }            // CSS px, what the compositor shows
  bool isLayered() const { return commit_.layered; }
  const std::string& flatReason() const { return commit_.reason; }
  const Commit& lastCommit() const { return commit_; }
  // True when what is shown is what the engine committed: no scroll the engine has not acknowledged, no animation.
  bool isSettled() const;
  size_t tileCount() const { return tiles_.size(); }

 private:
  struct Texture {
    uint32_t id = 0;
    gfx::IntSize size;
  };
  void setOffset(gfx::Point offset);
  bool hits(const std::vector<std::pair<gfx::Rect, bool>>&, gfx::Point) const;
  uint32_t texture(gfx::IntSize size, bool blend);
  void release(uint32_t id, gfx::IntSize size);
  void upload(uint32_t id, const Pixels&, gfx::IntPoint at);
  void dropAll();
  void damage(const gfx::IntRect& windowRect);

  Presenter& presenter_;
  Commit commit_;   // layers, regions and scroll state of the newest commit (its pixels are moved into textures)
  std::map<std::tuple<uint32_t, int32_t, int32_t>, Texture> tiles_;
  std::vector<std::pair<Texture, gfx::IntRect>> patches_, flat_;
  bool patchesPartial_ = false;   // patches_ cover the backdrop-reading layers only (Commit::patchesPartial)
  std::optional<Texture> page_, strip_;
  std::multimap<std::pair<int, int>, uint32_t> free_;   // textures to reuse, by size
  gfx::Point offset_;                // the root scroller's offset as shown (CSS px)
  uint64_t nextSync_ = 1, sentSync_ = 0;
  std::vector<std::pair<uint64_t, gfx::Point>> unacknowledged_;   // syncs sent and their deltas
  gfx::Point unsent_;                // delta not yet in a sync
  std::optional<ScrollOffsetAnimation> animation_;   // a wheel notch animating here (cc's impl-side smooth scroll)
  bool needsDraw_ = true, fullDamage_ = true;
  gfx::IntRect damage_;   // window device px changed since the last frame
  int uploadsSinceDraw_ = 0;
  std::string mainThreadReason_;
  uint64_t mainThreadWheels_ = 0;
};

}  // namespace web::browser::compositor

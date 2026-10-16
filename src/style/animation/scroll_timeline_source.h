// Scroll and view timelines read layout data through this interface, which layout installs
// (StyleEngine::setScrollTimelineSource); style never depends on layout (docs/design/style.md §10).
// Declared by w0-style; owned by style-animations.
#pragma once

#include <optional>

#include "gfx/writing_mode.h"

namespace web::dom {
class Element;
}

namespace web::style {

struct ScrollTimelineData {
  double scrollOffset = 0, scrollRange = 0;
  bool isActive = false;
  gfx::WritingMode writingMode = gfx::WritingMode::HorizontalTb;
};
struct ViewTimelineData {  // in the scroller's axis
  double subjectStart = 0, subjectEnd = 0, viewportStart = 0, viewportEnd = 0;
  double startInset = 0, endInset = 0;
  bool isActive = false;
};
enum class Axis : uint8_t { Block, Inline, X, Y };

class ScrollTimelineSource {
 public:
  virtual ~ScrollTimelineSource() = default;
  virtual std::optional<ScrollTimelineData> scrollData(const dom::Element& scroller, Axis) = 0;
  virtual std::optional<ViewTimelineData> viewData(const dom::Element& subject, const dom::Element& scroller, Axis) = 0;
};

}  // namespace web::style

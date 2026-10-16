// VisualViewport (CSSOM View §9). Owner after wave 0: browser-core.
#include "browser/visual_viewport.h"

#include "browser/frame.h"
#include "browser/window.h"

namespace web::browser {

double VisualViewport::pageLeft() const { return frame_ ? frame_->window().scrollX() : 0; }
double VisualViewport::pageTop() const { return frame_ ? frame_->window().scrollY() : 0; }
double VisualViewport::width() const { return frame_ ? frame_->frameViewportSize().width : 0; }
double VisualViewport::height() const { return frame_ ? frame_->frameViewportSize().height : 0; }

}  // namespace web::browser

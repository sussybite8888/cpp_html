// Input dispatch. Wave-0 stubs (w0-webapi-browser); owner: browser-input-focus.
#include "browser/input/event_handler.h"

namespace web::browser {

bool EventHandler::handleMouse(const PlatformMouseEvent& event) {
  lastMousePosition_ = event.position;
  return false;
}
bool EventHandler::handleWheel(const PlatformWheelEvent&) { return false; }
bool EventHandler::handleKey(const PlatformKeyEvent&) { return false; }
bool EventHandler::handleComposition(const PlatformCompositionEvent&) { return false; }
void EventHandler::updateHoverAfterLayout() {}

}  // namespace web::browser

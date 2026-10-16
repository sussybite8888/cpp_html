// HeadlessRenderer::dispatchInput (html_render --input): synthetic pointer and key events in chrome_ref.mjs's
// JSON format ({"type": "mouseMoved"|"mousePressed"|"mouseReleased"|"keyDown"|"keyUp"|"char"|"wait", ...}),
// mapped to PlatformMouseEvent / PlatformKeyEvent and EventHandler. Owner: browser-input-focus; until that package
// lands the option is reported as not implemented (html_render exits 2).
#include "browser/headless.h"

namespace web::browser {

bool HeadlessRenderer::dispatchInput(const JsonValue&, std::string* error) {
  if (error) *error = "--input is not implemented yet (browser-input-focus)";
  return false;
}

}  // namespace web::browser

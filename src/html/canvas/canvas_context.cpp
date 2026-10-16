// Canvas context factory registry (owner: html-elements-embedded).
#include "html/canvas/canvas_context.h"

#include <map>

namespace web::html {

namespace {
std::map<String, CanvasContextFactory>& factories() {
  static auto* map = new std::map<String, CanvasContextFactory>();
  return *map;
}
}  // namespace

void registerCanvasContextFactory(const String& contextType, CanvasContextFactory factory) {
  if (!factory) {
    factories().erase(contextType);
    return;
  }
  factories()[contextType] = std::move(factory);
}

const CanvasContextFactory* canvasContextFactory(const String& contextType) {
  auto it = factories().find(contextType);
  return it == factories().end() ? nullptr : &it->second;
}

}  // namespace web::html

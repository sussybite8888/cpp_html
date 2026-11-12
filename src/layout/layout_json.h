// Layout JSON writer (ARCHITECTURE.md §14, docs/design/layout.md §14): the shared fidelity format compared against
// tools/chrome/layout_dump.js. Numbers equal what scripts observe: boxes come from the CSSOM View functions, text
// fragments from the geometry mapper, styles from getComputedStyle. Created by w0-layout; owned afterwards by
// layout-cssom-view-json.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "base/json.h"
#include "base/string.h"
#include "generated/css/property_ids.h"

namespace web::dom {
class Document;
class Element;
}  // namespace web::dom

namespace web::layout {

class LayoutView;

struct LayoutJsonPageInfo {
  String url;
  int viewportWidth = 1280, viewportHeight = 720;
  float deviceScaleFactor = 1;
  String generator;
};

struct LayoutJsonOptions {
  bool includeStyle = true;
  bool includeText = true;
  bool includeShadow = false;  // --shadow: open shadow roots after their host's light children
  bool includeFonts = false;   // --fonts
  std::vector<css::PropertyId> styleProperties;  // empty = ARCHITECTURE.md §14.2 default list
  // Dump of a child frame's document ({document, nodes, frames} in top-document coordinates), filled by browser;
  // null result or no callback = no entry.
  std::function<JsonValue(const dom::Element& frameOwner)> dumpChildFrame;
};

JsonValue dumpLayoutJson(dom::Document&, LayoutView&, const LayoutJsonPageInfo&, const LayoutJsonOptions&);
std::string serializeLayoutJson(const JsonValue&);  // compact, one node per line

// The ARCHITECTURE.md §14.2 default style property list.
const std::vector<css::PropertyId>& defaultLayoutJsonStyleProperties();

}  // namespace web::layout

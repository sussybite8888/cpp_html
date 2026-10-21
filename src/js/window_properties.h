// The WindowProperties named properties object (HTML §7.2.3.4 "named access
// on the Window object", WebIDL §3.7.4) between a Window global and
// Window.prototype. Internal header (src/js, src/bindings, browser through a
// hook). Document-tree child navigables are browser-navigation's: it installs
// WindowNamedFrames; without it only elements are named properties.
#pragma once

#include <vector>

#include "base/atomic_string.h"
#include "js/quickjs_interop.h"

namespace web::dom {
class Document;
class Element;
}  // namespace web::dom

namespace web::js {

struct WindowNamedFrames {
  // The target names of `window`'s document-tree child navigables, in order.
  std::vector<AtomicString> (*names)(Realm& window);
  // The WindowProxy (the child's global, or a CrossOriginWindowProxy for a
  // cross-origin child) of the child navigable named `name`, as script of
  // `accessing` sees it; JS_UNDEFINED when none. New reference.
  JSValue (*byName)(Realm& window, Realm& accessing, const AtomicString& name);
  // The number of document-tree child navigables and the WindowProxy of the
  // index-th one (window[index], the cross-origin [[GetOwnProperty]]).
  size_t (*count)(Realm& window);
  JSValue (*at)(Realm& window, Realm& accessing, size_t index);
};
const WindowNamedFrames* windowNamedFrames();
void setWindowNamedFrames(const WindowNamedFrames* frames);

// HTML §7.2.2.3 "named objects" of `document` for `name`: embed, form, img
// and object elements with that name, and HTML elements with that id, in
// the document tree, in tree order.
std::vector<dom::Element*> windowNamedObjects(dom::Document& document, const AtomicString& name);

}  // namespace web::js

// Helpers shared by the embedded-content element classes (HTML §4.8): attribute names, element tasks,
// URL parsing against the node document, and enumerated-attribute reflection.
#pragma once

#include <functional>

#include "base/atomic_string.h"
#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "url/url.h"

namespace web::html::embedded {

// A content attribute's qualified name, interned once per name.
#define EMBEDDED_ATTR(fn, text)                                                         \
  inline const dom::QualifiedName& fn() {                                               \
    static const dom::QualifiedName q = dom::QualifiedName::attribute(AtomicString(text)); \
    return q;                                                                           \
  }
EMBEDDED_ATTR(srcAttr, "src")
EMBEDDED_ATTR(srcsetAttr, "srcset")
EMBEDDED_ATTR(sizesAttr, "sizes")
EMBEDDED_ATTR(altAttr, "alt")
EMBEDDED_ATTR(crossoriginAttr, "crossorigin")
EMBEDDED_ATTR(usemapAttr, "usemap")
EMBEDDED_ATTR(ismapAttr, "ismap")
EMBEDDED_ATTR(widthAttr, "width")
EMBEDDED_ATTR(heightAttr, "height")
EMBEDDED_ATTR(loadingAttr, "loading")
EMBEDDED_ATTR(decodingAttr, "decoding")
EMBEDDED_ATTR(fetchpriorityAttr, "fetchpriority")
EMBEDDED_ATTR(referrerpolicyAttr, "referrerpolicy")
EMBEDDED_ATTR(typeAttr, "type")
EMBEDDED_ATTR(mediaAttr, "media")
EMBEDDED_ATTR(nameAttr, "name")
EMBEDDED_ATTR(srcdocAttr, "srcdoc")
EMBEDDED_ATTR(sandboxAttr, "sandbox")
EMBEDDED_ATTR(dataAttr, "data")
EMBEDDED_ATTR(posterAttr, "poster")
EMBEDDED_ATTR(preloadAttr, "preload")
EMBEDDED_ATTR(autoplayAttr, "autoplay")
EMBEDDED_ATTR(loopAttr, "loop")
EMBEDDED_ATTR(mutedAttr, "muted")
EMBEDDED_ATTR(kindAttr, "kind")
EMBEDDED_ATTR(srclangAttr, "srclang")
EMBEDDED_ATTR(labelAttr, "label")
EMBEDDED_ATTR(defaultAttr, "default")
EMBEDDED_ATTR(coordsAttr, "coords")
EMBEDDED_ATTR(shapeAttr, "shape")
EMBEDDED_ATTR(hrefAttr, "href")
EMBEDDED_ATTR(relAttr, "rel")
EMBEDDED_ATTR(typemustmatchAttr, "typemustmatch")
EMBEDDED_ATTR(nohrefAttr, "nohref")
#undef EMBEDDED_ATTR

// HTML §2.6.1 "limited to only known values" for an enumerated attribute: the canonical keyword whose
// ASCII-case-insensitive match is `value`, else `missingDefault` (absent attribute) or `invalidDefault`.
String enumeratedValue(const AtomicString& value, std::initializer_list<const char*> keywords, const char* missingDefault,
                       const char* invalidDefault);

// URL §4.? "parse a URL" of a content attribute value against the node document's base URL, stripping leading and
// trailing ASCII whitespace as the attribute-URL rules do; invalid result when parsing fails.
url::URL parseAttributeURL(const dom::Document& document, const String& value);

// HTML §8.1.7.? "queue an element task": runs `task` on the DOM manipulation task source of the element's node
// document while the element is kept alive; dropped when the document's context is destroyed.
void queueElementTask(dom::Element& element, std::function<void()> task);

// DOM §2.? "fire an event named `type` at `target`" (trusted, no bubbling, not cancelable).
void fireSimpleEvent(dom::EventTarget& target, const char* type);

// The CORS settings attribute (HTML §2.6.5): "anonymous" | "use-credentials" | "" (no CORS) as an enum.
enum class CORSMode : uint8_t { None, Anonymous, UseCredentials };
CORSMode corsModeOf(const AtomicString& attribute);

// HTML §2.6.? referrer policy attribute keyword -> loader policy (Default for absent/invalid).
loader::ReferrerPolicy referrerPolicyOf(const AtomicString& attribute);

// Lazy loading in a headless run (WORKPLAN html-elements-embedded: "eager in headless at settle"): runs `resume` from
// an element task after the document's window `load` event has fired (immediately-queued when it already has).
// Deferred work does not delay the load event, as Chrome's lazy images and iframes do not.
void deferUntilWindowLoadFinished(dom::Element& element, std::function<void()> resume);

// The value of a [ReflectURL] attribute (HTML §2.6.1): the absolute URL when the content attribute parses against the
// node document, else the attribute value itself; the empty string when absent.
String reflectedURL(const dom::Element& element, const dom::QualifiedName& name);

}  // namespace web::html::embedded

namespace web::html {

// HTML §4.8.4.3.? "delay the load event": holds one count of the document's load event delay for as long as a
// reference is alive (an in-flight request, or a queued load/error event task).
class LoadDelay final : public RefCounted<LoadDelay> {
 public:
  explicit LoadDelay(dom::Document& document) : document_(&document) { document_->incrementLoadEventDelayCount(); }
  ~LoadDelay() override { document_->decrementLoadEventDelayCount(); }

 private:
  RefPtr<dom::Document> document_;
};

}  // namespace web::html

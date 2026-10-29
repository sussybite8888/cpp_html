// Element class registration: HTML §15.5 obsolete elements with an IDL interface (font marquee frameset dir param).
#include "html/elements/html_element.h"
#include "html/elements/obsolete/html_obsolete_elements.h"

namespace web::html {

void registerObsoleteElements(ElementClassRegistry& registry) {
  registry.add<HTMLFontElement>(AtomicString("font"));
  registry.add<HTMLMarqueeElement>(AtomicString("marquee"));
  registry.add<HTMLFrameSetElement>(AtomicString("frameset"));
  registry.add<HTMLDirectoryElement>(AtomicString("dir"));
  registry.add<HTMLParamElement>(AtomicString("param"));
}

}  // namespace web::html

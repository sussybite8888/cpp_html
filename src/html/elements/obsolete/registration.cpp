// Element class registration: HTML §16 obsolete features (font marquee frame frameset dir ...).
// Owner: html-elements-core. Wave-0 stub (w0-existing): registers no class, so these
// tags instantiate HTMLElement until the owner adds its classes.
#include "html/elements/html_element.h"

namespace web::html {

void registerObsoleteElements(ElementClassRegistry& registry) {}

}  // namespace web::html

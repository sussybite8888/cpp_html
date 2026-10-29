// Element class registration: HTML §4.3 sections and §4.4 grouping content (body, headings, p, hr, pre, blockquote, ol,
// ul, menu, li, dl, div). article, section, nav, aside, header, footer, address, main, hgroup, search, figure, figcaption,
// dd, dt and center are plain HTMLElement.
#include "html/elements/html_element.h"
#include "html/elements/sections/html_sections.h"

namespace web::html {

void registerSectioningAndGroupingElements(ElementClassRegistry& registry) {
  registry.add<HTMLBodyElement>(AtomicString("body"));
  for (const char* h : {"h1", "h2", "h3", "h4", "h5", "h6"}) registry.add<HTMLHeadingElement>(AtomicString(h));
  registry.add<HTMLParagraphElement>(AtomicString("p"));
  registry.add<HTMLHRElement>(AtomicString("hr"));
  for (const char* t : {"pre", "listing", "xmp"}) registry.add<HTMLPreElement>(AtomicString(t));
  registry.add<HTMLQuoteElement>(AtomicString("blockquote"));
  registry.add<HTMLOListElement>(AtomicString("ol"));
  registry.add<HTMLUListElement>(AtomicString("ul"));
  registry.add<HTMLMenuElement>(AtomicString("menu"));
  registry.add<HTMLLIElement>(AtomicString("li"));
  registry.add<HTMLDListElement>(AtomicString("dl"));
  registry.add<HTMLDivElement>(AtomicString("div"));
}

}  // namespace web::html

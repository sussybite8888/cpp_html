// Template contents (HTML §4.12.3) as the parser, the serializer and the
// tree dump see them.
//
// The HTML template element class (owned by html-interactive-scripting)
// implements TemplateContentHost. Until it exists, ensureTemplateElementClass()
// registers a minimal class for <template> that holds the contents fragment;
// it registers nothing when another package already claims the tag, so the
// real class wins as soon as it lands (it must implement TemplateContentHost
// for the parser to find its contents).
#pragma once

namespace web::dom {
class DocumentFragment;
class Element;
}  // namespace web::dom

namespace web::html {

class TemplateContentHost {
 public:
  // The template contents: a DocumentFragment whose node document is the
  // element's node document's "appropriate template contents owner
  // document" (Document::ensureTemplateDocument()), created on first use.
  virtual dom::DocumentFragment& templateContent() = 0;

 protected:
  ~TemplateContentHost() = default;
};

// The contents of an HTML <template> element whose class implements
// TemplateContentHost, or null for any other element.
dom::DocumentFragment* templateContentOf(dom::Element& element);
const dom::DocumentFragment* templateContentOf(const dom::Element& element);

// Registers the parser's template element class for "template" unless an
// element package already registered one. Idempotent.
void ensureTemplateElementClass();

}  // namespace web::html

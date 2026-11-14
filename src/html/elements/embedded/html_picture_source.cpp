#include "html/elements/embedded/html_picture_source.h"

#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"

namespace web::html {

using namespace embedded;

namespace {
bool isTag(const dom::Node* n, const char* local) {
  return n && n->isElementNode() && static_cast<const dom::Element*>(n)->isHTMLElement() &&
         static_cast<const dom::Element*>(n)->localName() == AtomicString(local);
}
}  // namespace

// HTML §4.8.4.3 "relevant mutations": a source element was inserted into or removed from the picture.
void HTMLPictureElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  if (change.type == ChildrenChange::Type::TextChanged) return;
  // A source appended after every other child cannot precede an img, so it changes nothing (this keeps a parser that
  // appends thousands of sources linear).
  if (change.type == ChildrenChange::Type::Inserted && !change.nextSibling && isTag(change.node, "source")) return;
  notifyImagesOfSourceChange();
}

void HTMLPictureElement::notifyImagesOfSourceChange() {
  for (dom::Node* child = firstChild(); child; child = child->nextSibling())
    if (isTag(child, "img")) static_cast<HTMLImageElement*>(child)->sourceSetChanged();
}

String HTMLSourceElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLSourceElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }

void HTMLSourceElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  dom::Element* parent = parentElement();
  if (!parent) return;
  // Picture parent: srcset, sizes, media and type are relevant mutations for the img siblings.
  if (isTag(parent, "picture") && (n == "srcset" || n == "sizes" || n == "media" || n == "type"))
    static_cast<HTMLPictureElement*>(parent)->notifyImagesOfSourceChange();
  // HTML §15.4.3: the selected source's width and height are the img's presentational hints.
  else if (isTag(parent, "picture") && (n == "width" || n == "height"))
    for (dom::Node* c = parent->firstChild(); c; c = c->nextSibling())
      if (isTag(c, "img")) static_cast<HTMLImageElement*>(c)->sourceDimensionsChanged();
}

void HTMLSourceElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  // Only the source whose parent just changed matters (the parent's childrenChanged covers picture).
  dom::Element* parent = parentElement();
  if (parent && parent->isHTMLElement() && static_cast<HTMLElement*>(parent)->isMediaElement() && &insertionPoint == parent)
    static_cast<HTMLMediaElement*>(parent)->sourceChildInserted(*this);
}

void HTMLSourceElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
}

}  // namespace web::html

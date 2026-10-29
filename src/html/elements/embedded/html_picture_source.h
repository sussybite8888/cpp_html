// HTMLPictureElement and HTMLSourceElement (HTML §4.8.1, §4.8.2). A source's attribute and tree changes are the
// "relevant mutations" that make the sibling img elements of a picture select their image again; as a child of a
// media element a source feeds the resource selection algorithm (html_media_element.h).
#pragma once

#include "html/elements/html_element.h"

namespace web::html {

class HTMLPictureElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLPictureElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  void childrenChanged(const ChildrenChange& change) override;
  // Tells every img child that its source set may have changed.
  void notifyImagesOfSourceChange();
};

class HTMLSourceElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLSourceElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  String src() const;  // [ReflectURL]
  void setSrc(const String& value);
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  bool mayHavePendingActivity() const override { return false; }
};

}  // namespace web::html

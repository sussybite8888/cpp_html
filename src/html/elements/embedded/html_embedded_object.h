// HTMLEmbedElement and HTMLObjectElement (HTML §4.8.6 embed, §4.8.7 object). There are no plugins: the resource is
// fetched and treated as an image (decoded by loader::ImageResource, like <img>), as a nested document (a child
// frame through the FrameOwnerHost, like <iframe>), or, for anything else, as unsupported. A failing or unsupported
// <object> renders its fallback content (children) and fires `error`.
#pragma once

#include "gfx/image.h"
#include "html/frame_owner.h"
#include "loader/image_resource.h"

namespace web::html {

class LoadDelay;

// What an embed/object element currently shows.
enum class EmbeddedContent : uint8_t { None, Image, Frame };

class HTMLEmbeddedObjectBase : public HTMLFrameOwnerElement, private loader::ResourceClient {
 public:
  ~HTMLEmbeddedObjectBase() override;
  EmbeddedContent contentType() const { return content_; }
  // <object> only: the fallback content (the children) is rendered instead of a resource.
  bool useFallbackContent() const { return useFallback_; }
  RefPtr<loader::ImageResource> imageResource() const { return content_ == EmbeddedContent::Image ? image_ : nullptr; }
  gfx::IntrinsicSize intrinsicSize() const;
  dom::Document* getSVGDocument() const;
  bool isReplacedElement() const override { return content_ != EmbeddedContent::None; }
  bool isInteractiveContent() const override { return true; }
  void contentFrameLoaded() override;
  bool mayHavePendingActivity() const override { return false; }

 protected:
  HTMLEmbeddedObjectBase(dom::Document& document, const dom::QualifiedName& name, bool isObject);
  virtual const dom::QualifiedName& resourceAttribute() const = 0;  // src (embed) or data (object)
  void didFinishInsertingIntoDocument() override;
  void attributeChangedForResource(const dom::AttributeModification& mod);
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void collectDimensionHints(dom::PresentationalHintCollector& out) const;
  static bool isDimensionAttribute(const dom::QualifiedName& name);

 private:
  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse&) override;
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;

  void reload();
  void stopLoading();
  void fail(bool fireError);
  void succeed(EmbeddedContent content);
  void invalidateRendering();

  bool isObject_;
  EmbeddedContent content_ = EmbeddedContent::None;
  bool useFallback_ = false;
  bool renderedFallback_ = false;  // useFallback_ when the boxes were last invalidated
  bool decidedFrame_ = false;
  uint64_t generation_ = 0;
  RefPtr<loader::Resource> resource_;
  RefPtr<loader::ImageResource> image_;
  RefPtr<LoadDelay> delay_;
  url::URL url_;
};

class HTMLEmbedElement final : public HTMLEmbeddedObjectBase {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLEmbedElement(dom::Document& document, const dom::QualifiedName& name) : HTMLEmbeddedObjectBase(document, name, false) {}
  String src() const;  // [ReflectURL]
  void setSrc(const String& value);
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 protected:
  const dom::QualifiedName& resourceAttribute() const override;
};

class HTMLObjectElement final : public HTMLEmbeddedObjectBase {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLObjectElement(dom::Document& document, const dom::QualifiedName& name) : HTMLEmbeddedObjectBase(document, name, true) {}
  String data() const;  // [ReflectURL]
  void setData(const String& value);
  String codeBase() const;
  void setCodeBase(const String& value);
  dom::Element* form() const { return nullptr; }  // form owner association: html-forms-dom
  // Constraint validation: an object element is barred from constraint validation (HTML §4.10.18.3).
  bool willValidate() const { return false; }
  String validationMessage() const { return String::emptyString(); }
  bool checkValidity() { return true; }
  bool reportValidity() { return true; }
  void setCustomValidity(const String& message) { customValidity_ = message; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 protected:
  const dom::QualifiedName& resourceAttribute() const override;

 private:
  String customValidity_;
};

}  // namespace web::html

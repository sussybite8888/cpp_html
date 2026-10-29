// HTMLCanvasElement (HTML §4.12.5): the bitmap size, getContext() through the context factory registry, toDataURL(),
// toBlob(), transferControlToOffscreen() and the origin-clean flag. Pixels belong to the context
// (canvas_context.h); a canvas with no context is transparent black.
#pragma once

#include <functional>
#include <optional>

#include "base/promise.h"
#include "gfx/bitmap.h"
#include "html/canvas/canvas_context.h"
#include "html/elements/html_element.h"

namespace web::html {

// HTML §4.12.5 BlobCallback. The bindings implement it for JS functions; blob is the Blob created by the installed
// CanvasBlobFactory (empty when the image cannot be encoded).
class BlobCallback : public RefCounted<BlobCallback> {
 public:
  ~BlobCallback() override = default;
  virtual void call(WrappableRef blob) = 0;
};

// Hooks for classes of higher modules: webapi installs the Blob factory, canvas2d the OffscreenCanvas factory and the
// parser of the getContext() options dictionary.
using CanvasBlobFactory = std::function<WrappableRef(Bytes data, const String& mimeType)>;
void setCanvasBlobFactory(CanvasBlobFactory factory);
class HTMLCanvasElement;
using OffscreenCanvasFactory = std::function<WrappableRef(HTMLCanvasElement& canvas)>;
void setOffscreenCanvasFactory(OffscreenCanvasFactory factory);
// Reads the context creation attributes out of the `options` argument of getContext (a JS value the html module does
// not know about, passed by address); installed by the bindings layer.
using CanvasOptionsParser = std::function<CanvasContextAttributes(const void* scriptValue, ExceptionState& es)>;
void setCanvasOptionsParser(CanvasOptionsParser parser);

class HTMLCanvasElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static constexpr uint32_t kDefaultWidth = 300, kDefaultHeight = 150;
  HTMLCanvasElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLCanvasElement() override;

  // --- IDL ----------------------------------------------------------------------------------------------------------
  uint32_t width() const;
  void setWidth(uint32_t value, ExceptionState& es);
  uint32_t height() const;
  void setHeight(uint32_t value, ExceptionState& es);
  // HTML §4.12.5.1 getContext(contextId, options): the active context, a new one from the registry, or null.
  RefPtr<CanvasRenderingContext> getContextWithAttributes(const String& contextId, const CanvasContextAttributes& attributes,
                                                          ExceptionState& es);
  template <class Options>
  RefPtr<CanvasRenderingContext> getContext(const String& contextId, const Options& options, ExceptionState& es);
  RefPtr<CanvasRenderingContext> getContext(const String& contextId, ExceptionState& es) {
    return getContextWithAttributes(contextId, CanvasContextAttributes(), es);
  }
  // HTML §4.12.5.? toDataURL(type, quality). `quality` is the JS argument when it is a number.
  String toDataURLWithQuality(const String& type, std::optional<double> quality, ExceptionState& es);
  String toDataURL(ExceptionState& es) { return toDataURLWithQuality("image/png", std::nullopt, es); }
  String toDataURL(const String& type, ExceptionState& es) { return toDataURLWithQuality(type, std::nullopt, es); }
  template <class Quality>
  String toDataURL(const String& type, const Quality& quality, ExceptionState& es);
  // HTML §4.12.5.? toBlob(callback, type, quality).
  void toBlobWithQuality(RefPtr<BlobCallback> callback, const String& type, std::optional<double> quality, ExceptionState& es);
  void toBlob(RefPtr<BlobCallback> callback, ExceptionState& es) { toBlobWithQuality(std::move(callback), "image/png", std::nullopt, es); }
  void toBlob(RefPtr<BlobCallback> callback, const String& type, ExceptionState& es) {
    toBlobWithQuality(std::move(callback), type, std::nullopt, es);
  }
  template <class Quality>
  void toBlob(RefPtr<BlobCallback> callback, const String& type, const Quality& quality, ExceptionState& es);
  // HTML §4.12.5.? transferControlToOffscreen(): the OffscreenCanvas wrapper object.
  ScriptWrappable* transferControlToOffscreen(ExceptionState& es);

  // --- for canvas2d, paint and layout ---------------------------------------------------------------------------------
  const RefPtr<CanvasRenderingContext>& context() const { return context_; }
  // The pixels painted for the element: the context's bitmap, or null when the canvas is empty or has no context.
  RefPtr<const gfx::Bitmap> bitmap() const { return context_ ? context_->bitmap() : nullptr; }
  gfx::IntSize size() const { return gfx::IntSize(static_cast<int>(width()), static_cast<int>(height())); }
  // HTML "origin-clean": cleared when a cross-origin image/canvas/video is drawn without CORS permission.
  bool originClean() const { return originClean_; }
  void setOriginClean(bool value) { originClean_ = value; }
  bool isPlaceholder() const { return placeholder_; }
  // Notified when the context draws, so painting is scheduled.
  void didDraw();

  bool isCanvasElement() const override { return true; }
  bool isReplacedElement() const override { return true; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  // Canvas fallback content (the children) is rendered only without a context (HTML §4.12.5 "fallback content").
  bool hasRenderedContext() const { return context_ != nullptr; }

 private:
  String encode(const String& type, std::optional<double> quality, Bytes* data, String* mimeType) const;
  void resizeContext();

  RefPtr<CanvasRenderingContext> context_;
  WrappableRef offscreen_;
  String contextId_;
  bool originClean_ = true;
  bool placeholder_ = false;
};

// --- templates (instantiated by the bindings with js::ScriptValue arguments) -----------------------------------------------

namespace canvas_detail {
// The numeric value of an `any` argument (ScriptValue, or std::optional of one), else nullopt.
template <class V>
std::optional<double> numberOf(const V& value) {
  if constexpr (requires { value.has_value(); *value; }) {
    if (!value.has_value()) return std::nullopt;
    return numberOf(*value);
  } else if constexpr (requires { value.asNumber(); }) {
    return value.asNumber();
  } else if constexpr (std::is_arithmetic_v<V>) {
    return static_cast<double>(value);
  } else {
    return std::nullopt;
  }
}
CanvasContextAttributes parseOptions(const void* scriptValue, ExceptionState& es);
}  // namespace canvas_detail

template <class Options>
RefPtr<CanvasRenderingContext> HTMLCanvasElement::getContext(const String& contextId, const Options& options, ExceptionState& es) {
  CanvasContextAttributes attributes;
  if constexpr (requires { options.isObject(); }) {
    if (options.isObject()) attributes = canvas_detail::parseOptions(&options, es);
  } else if constexpr (requires { options.has_value(); }) {
    if (options.has_value()) attributes = canvas_detail::parseOptions(&*options, es);
  }
  if (es.hadException()) return nullptr;
  return getContextWithAttributes(contextId, attributes, es);
}

template <class Quality>
String HTMLCanvasElement::toDataURL(const String& type, const Quality& quality, ExceptionState& es) {
  return toDataURLWithQuality(type, canvas_detail::numberOf(quality), es);
}

template <class Quality>
void HTMLCanvasElement::toBlob(RefPtr<BlobCallback> callback, const String& type, const Quality& quality, ExceptionState& es) {
  toBlobWithQuality(std::move(callback), type, canvas_detail::numberOf(quality), es);
}

}  // namespace web::html

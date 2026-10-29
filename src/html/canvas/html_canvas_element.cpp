#include "html/canvas/html_canvas_element.h"

#include "base/base64.h"
#include "base/string_utils.h"
#include "codec/jpeg.h"
#include "codec/png.h"
#include "dom/document.h"

namespace web::html {

using dom::QualifiedName;

namespace {
QualifiedName attr(const char* name) { return QualifiedName::attribute(AtomicString(name)); }

// Chrome refuses canvases beyond 2^28 pixels; toDataURL here also stays well below 2^25 pixels (128 MiB of RGBA)
// so that script cannot make the engine allocate unbounded memory by resizing a canvas.
constexpr uint64_t kMaxEncodePixels = 1ull << 25;

CanvasBlobFactory& blobFactory() {
  static auto* f = new CanvasBlobFactory();
  return *f;
}
OffscreenCanvasFactory& offscreenFactory() {
  static auto* f = new OffscreenCanvasFactory();
  return *f;
}
CanvasOptionsParser& optionsParser() {
  static auto* f = new CanvasOptionsParser();
  return *f;
}

// HTML §2.3.4.? "rules for parsing non-negative integers" with the default for out-of-range or invalid values.
uint32_t dimensionAttribute(const AtomicString& value, uint32_t fallback) {
  if (value.isNull()) return fallback;
  auto parsed = parseHTMLNonNegativeInteger(value.view());
  if (!parsed || *parsed > 2147483647u) return fallback;
  return *parsed;
}
}  // namespace

void setCanvasBlobFactory(CanvasBlobFactory factory) { blobFactory() = std::move(factory); }
void setOffscreenCanvasFactory(OffscreenCanvasFactory factory) { offscreenFactory() = std::move(factory); }
void setCanvasOptionsParser(CanvasOptionsParser parser) { optionsParser() = std::move(parser); }

CanvasContextAttributes canvas_detail::parseOptions(const void* scriptValue, ExceptionState& es) {
  if (!optionsParser()) return CanvasContextAttributes();
  return optionsParser()(scriptValue, es);
}

HTMLCanvasElement::HTMLCanvasElement(dom::Document& document, const QualifiedName& name) : HTMLElement(document, name) {}
HTMLCanvasElement::~HTMLCanvasElement() = default;

// HTML §4.12.5: width and height reflect with defaults 300 and 150.
uint32_t HTMLCanvasElement::width() const { return dimensionAttribute(getAttribute(attr("width")), kDefaultWidth); }
uint32_t HTMLCanvasElement::height() const { return dimensionAttribute(getAttribute(attr("height")), kDefaultHeight); }

void HTMLCanvasElement::setWidth(uint32_t value, ExceptionState& es) {
  if (placeholder_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Cannot resize canvas after call to transferControlToOffscreen().");
    return;
  }
  setAttribute(attr("width"), AtomicString(String::number(value > 2147483647u ? kDefaultWidth : value)));
}
void HTMLCanvasElement::setHeight(uint32_t value, ExceptionState& es) {
  if (placeholder_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Cannot resize canvas after call to transferControlToOffscreen().");
    return;
  }
  setAttribute(attr("height"), AtomicString(String::number(value > 2147483647u ? kDefaultHeight : value)));
}

// HTML §4.12.5: "When the canvas element's width or height attributes are set, changed or removed, the bitmap is
// reset and the context's state is reset" (also when the new value equals the old one).
void HTMLCanvasElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == "width" || n == "height") {
    resizeContext();
    setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
    document().setNeedsLayout();
    if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
  }
}

void HTMLCanvasElement::resizeContext() {
  if (context_) context_->resize(static_cast<int>(width()), static_cast<int>(height()));
}

void HTMLCanvasElement::didDraw() {
  if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
}

// HTML §4.12.5.1 getContext: contextId is matched case-sensitively; the first successful call fixes the context mode
// and later calls with another id return null; the same id returns the same object.
RefPtr<CanvasRenderingContext> HTMLCanvasElement::getContextWithAttributes(const String& contextId, const CanvasContextAttributes& attributes,
                                                                           ExceptionState& es) {
  // Step 1: a canvas whose control was transferred to an OffscreenCanvas throws InvalidStateError.
  if (placeholder_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Canvas has an existing context of a different type");
    return nullptr;
  }
  if (context_) return context_->contextType() == contextId ? context_ : nullptr;
  const CanvasContextFactory* factory = canvasContextFactory(contextId);
  if (!factory) return nullptr;
  RefPtr<CanvasRenderingContext> created = (*factory)(*this, attributes);
  if (!created) return nullptr;
  context_ = created;
  contextId_ = contextId;
  context_->resize(static_cast<int>(width()), static_cast<int>(height()));
  return context_;
}

// Serialises the canvas bitmap ("a serialization of the bitmap as a file"). Types other than PNG and JPEG fall back to
// PNG (HTML §4.12.5.? step "if the user agent doesn't support the type, use image/png").
String HTMLCanvasElement::encode(const String& typeArgument, std::optional<double> quality, Bytes* data, String* mimeType) const {
  const uint64_t w = width(), h = height();
  if (w == 0 || h == 0 || w * h > kMaxEncodePixels) return String();
  RefPtr<const gfx::Bitmap> source = bitmap();
  RefPtr<gfx::Bitmap> blank;
  if (!source || source->width() != static_cast<int>(w) || source->height() != static_cast<int>(h)) {
    blank = gfx::Bitmap::create(static_cast<int>(w), static_cast<int>(h));
    source = blank;
  }
  String type = typeArgument.stripWhitespace().toLowerASCII();
  if (type == "image/jpeg") {
    float q = quality && *quality >= 0 && *quality <= 1 ? static_cast<float>(*quality) : 0.92f;
    *data = codec::encodeJpeg(*source, q);
    *mimeType = "image/jpeg";
  } else {
    *data = codec::encodePng(*source);
    *mimeType = "image/png";
  }
  return *mimeType;
}

String HTMLCanvasElement::toDataURLWithQuality(const String& type, std::optional<double> quality, ExceptionState& es) {
  if (!originClean_) {
    es.throwSecurityError("Tainted canvases may not be exported.");
    return String();
  }
  Bytes data;
  String mime;
  if (encode(type, quality, &data, &mime).isNull() || data.empty()) return "data:,";
  return "data:" + mime + ";base64," + String::fromLatin1(base64Encode(ByteSpan(data.data(), data.size())));
}

// HTML §4.12.5.? toBlob: throws SecurityError for a tainted canvas; the callback runs from a task with the Blob (or
// null when the bitmap is empty or cannot be encoded).
void HTMLCanvasElement::toBlobWithQuality(RefPtr<BlobCallback> callback, const String& type, std::optional<double> quality, ExceptionState& es) {
  if (!originClean_) {
    es.throwSecurityError("Tainted canvases may not be exported.");
    return;
  }
  if (!callback) return;
  Bytes data;
  String mime;
  const bool encoded = !encode(type, quality, &data, &mime).isNull() && !data.empty();
  RefPtr<HTMLCanvasElement> self(this);
  document().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [self, callback, encoded, data = std::move(data), mime]() mutable {
        WrappableRef blob;
        if (encoded && blobFactory()) blob = blobFactory()(std::move(data), mime);
        callback->call(std::move(blob));
      },
      &document().taskGroup());
}

// HTML §4.12.5.? transferControlToOffscreen: throws InvalidStateError when a context already exists; afterwards the
// canvas is a placeholder whose context and size are controlled by the OffscreenCanvas.
ScriptWrappable* HTMLCanvasElement::transferControlToOffscreen(ExceptionState& es) {
  if (placeholder_ || context_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Cannot transfer control from a canvas for which a rendering context has been created.");
    return nullptr;
  }
  if (!offscreenFactory()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "OffscreenCanvas is not available.");
    return nullptr;
  }
  offscreen_ = offscreenFactory()(*this);
  if (!offscreen_.object) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "OffscreenCanvas is not available.");
    return nullptr;
  }
  placeholder_ = true;
  return offscreen_.object;
}

}  // namespace web::html

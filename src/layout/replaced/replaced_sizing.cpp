// Natural sizes of replaced content, the image fallback decision and the object-fit helpers (replaced_sizing.h).
#include "layout/replaced/replaced_sizing.h"

#include <algorithm>
#include <cmath>

#include "dom/document.h"
#include "layout/fragment/physical_fragment.h"
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/html_embedded_object.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"

namespace web::layout {

namespace {

constexpr float kDefaultObjectWidth = 300, kDefaultObjectHeight = 150;  // CSS 2.1 §10.3.2, HTML §15.4.2
constexpr float kBrokenIconSize = 16;  // Blink's broken-image icon
constexpr float kAudioControlsHeight = 54;  // Chrome's media controls: an <audio controls> is 300x54

const html::HTMLImageElement* imageElementOf(const LayoutReplaced& box) {
  const dom::Node* node = box.node();
  if (!node || !node->isElementNode() || box.isPseudoElement()) return nullptr;
  return dynamic_cast<const html::HTMLImageElement*>(node);
}

gfx::IntrinsicSize scaled(gfx::IntrinsicSize s, float zoom) {
  if (zoom == 1) return s;
  if (s.width) s.width = *s.width * zoom;
  if (s.height) s.height = *s.height * zoom;
  return s;
}

// A size from known width and height, with the ratio they give (CSS Images 3 §4.3: no ratio for a zero side).
gfx::IntrinsicSize sizeWithRatio(float w, float h) {
  gfx::IntrinsicSize s;
  s.width = w;
  s.height = h;
  if (w > 0 && h > 0) s.aspectRatio = w / h;
  return s;
}

}  // namespace

// CSS Images 3 §4 (natural dimensions), HTML §15.4.2 ("embedded content": 300x150 default object size).
gfx::IntrinsicSize replacedNaturalSize(const LayoutReplaced& box) {
  const float zoom = box.style().effectiveZoom();
  const dom::Node* node = box.node();
  using Kind = LayoutReplaced::ReplacedKind;
  if (!node || !node->isElementNode() || box.isPseudoElement()) {
    // Anonymous replaced boxes (generated images) are LayoutGeneratedImage, which answers for itself.
    switch (box.replacedKind()) {
      case Kind::Image: case Kind::FormControl: case Kind::Other: return {};
      default: return sizeWithRatio(kDefaultObjectWidth, kDefaultObjectHeight);
    }
  }
  switch (box.replacedKind()) {
    case Kind::Image: {
      // HTML §4.8.4.3: the density-corrected size of the current request; none while unavailable, loading or broken.
      if (const auto* img = imageElementOf(box)) {
        const gfx::IntrinsicSize natural = img->intrinsicSize();
        if (natural.hasAnyDimension() || natural.aspectRatio) return scaled(natural, zoom);
        // The broken-image icon stands in for a broken <img> without alt text (Blink: a 16x16 icon); `alt=""` marks
        // the image as decorative and leaves nothing. An image that has not loaded yet is empty, 0x0, until it does
        // (Blink's LayoutImage without image content), not the 300x150 default of embedded content.
        const bool fallback = imageFallbackModeOf(box) == ImageFallbackMode::Replaced;
        const bool decorative = !imageAltText(box).isNull() && imageAltText(box).isEmpty();
        const float side = fallback && !decorative ? kBrokenIconSize * zoom : 0.f;
        gfx::IntrinsicSize empty;
        empty.width = side;
        empty.height = side;
        return empty;
      }
      // <input type=image> has no image loader in html-forms-dom: empty, like an <img> that has not loaded.
      gfx::IntrinsicSize empty;
      empty.width = 0;
      empty.height = 0;
      return empty;
    }
    case Kind::Canvas: {
      // HTML §4.12.5: the canvas bitmap's size is the natural size; the ratio follows it.
      if (const auto* canvas = dynamic_cast<const html::HTMLCanvasElement*>(node)) {
        const gfx::IntSize s = canvas->size();
        return scaled(sizeWithRatio(static_cast<float>(s.width), static_cast<float>(s.height)), zoom);
      }
      return sizeWithRatio(kDefaultObjectWidth, kDefaultObjectHeight);
    }
    case Kind::Video: {
      // HTML §4.8.9.1 (video): the video's size; without frames the poster's, else the 300x150 default (Blink's
      // LayoutVideo::CalculateIntrinsicSize). Chrome's controls give an <audio> 300x54.
      if (static_cast<const dom::Element*>(node)->localName() == "audio")
        return sizeWithRatio(kDefaultObjectWidth * zoom, kAudioControlsHeight * zoom);
      if (const auto* video = dynamic_cast<const html::HTMLVideoElement*>(node)) {
        if (video->videoWidth() > 0 && video->videoHeight() > 0)
          return scaled(sizeWithRatio(static_cast<float>(video->videoWidth()), static_cast<float>(video->videoHeight())), zoom);
        if (RefPtr<gfx::Image> poster = video->posterImage()) {
          gfx::IntrinsicSize p = poster->intrinsicSize();
          if (p.width && p.height && *p.width > 0 && *p.height > 0) return scaled(sizeWithRatio(*p.width, *p.height), zoom);
        }
      }
      return sizeWithRatio(kDefaultObjectWidth * zoom, kDefaultObjectHeight * zoom);
    }
    case Kind::Embed: case Kind::Object: {
      // HTML §4.8.6/§4.8.7: an image resource shows as an image; a document or an unsupported type has the default
      // object size (300x150, applied by computeReplacedSize) and no natural ratio, like an iframe.
      if (const auto* object = dynamic_cast<const html::HTMLEmbeddedObjectBase*>(node)) {
        if (object->contentType() == html::EmbeddedContent::Image) {
          const gfx::IntrinsicSize s = object->intrinsicSize();
          if (s.hasAnyDimension() || s.aspectRatio) return scaled(s, zoom);
        }
      }
      return {};
    }
    case Kind::IFrame: case Kind::Frame: return {};  // CSS 2.1 §10.3.2 default 300x150 without a ratio (Blink: LayoutIFrame)
    case Kind::FormControl: case Kind::Other: break;
  }
  return {};
}

String imageAltText(const LayoutReplaced& box) {
  const html::HTMLImageElement* img = imageElementOf(box);
  if (!img) return String();
  const AtomicString& alt = img->getAttribute(html::embedded::altAttr());
  return alt.isNull() ? String() : alt.string();
}

// Blink's HTMLImageFallbackHelper::CustomStyleForAltText and HTMLImageElement::CreateLayoutObject: the fallback applies
// to a broken image and to an <img> without a source.
ImageFallbackMode imageFallbackModeOf(const LayoutReplaced& box) {
  const html::HTMLImageElement* img = imageElementOf(box);
  if (!img || box.replacedKind() != LayoutReplaced::ReplacedKind::Image) return ImageFallbackMode::None;
  if (img->imageResource()) return ImageFallbackMode::None;
  const AtomicString& src = img->getAttribute(html::embedded::srcAttr());
  const AtomicString& srcset = img->getAttribute(html::embedded::srcsetAttr());
  const bool hasSource = !src.isNull() && !src.isEmpty();
  const bool noSource = !hasSource && (srcset.isNull() || srcset.isEmpty());
  if (!img->isBroken() && !noSource) return ImageFallbackMode::None;  // still loading: an empty replaced box
  // `alt` text and dimensions decide between the two renderings.
  const style::ComputedStyle& s = box.style();
  const bool dims = (s.width().isSpecified() || s.width().isIntrinsic()) && (s.height().isSpecified() || s.height().isIntrinsic());
  const AtomicString& alt = img->getAttribute(html::embedded::altAttr());
  const bool noAlt = alt.isNull() || alt.isEmpty();
  const bool quirks = img->document().inQuirksMode();
  if (dims && (quirks || noAlt)) return ImageFallbackMode::Replaced;
  if (noAlt) return ImageFallbackMode::Replaced;  // no text to show: the icon in a replaced box
  return ImageFallbackMode::AltText;
}

// CSS Images 3 §5.3: the default sizing algorithm for an image with a natural size and/or ratio.
PhysicalSize concreteObjectSize(const gfx::IntrinsicSize& natural, PhysicalSize def) {
  const auto clampPositive = [](double v) { return LayoutUnit::fromFloatRound(static_cast<float>(std::max(0.0, v))); };
  const bool hasW = natural.width.has_value(), hasH = natural.height.has_value();
  double ratio = 0;
  if (natural.aspectRatio && *natural.aspectRatio > 0) ratio = *natural.aspectRatio;
  else if (hasW && hasH && *natural.height > 0) ratio = *natural.width / *natural.height;
  if (hasW && hasH) return {clampPositive(*natural.width), clampPositive(*natural.height)};
  if (hasW) {
    const double w = *natural.width;
    return {clampPositive(w), ratio > 0 ? clampPositive(w / ratio) : def.height};
  }
  if (hasH) {
    const double h = *natural.height;
    return {ratio > 0 ? clampPositive(h * ratio) : def.width, clampPositive(h)};
  }
  if (ratio > 0) {
    // Step 3: contain constraint rectangle with the ratio inside the default object size.
    const double defW = def.width.toDouble(), defH = def.height.toDouble();
    if (defW <= 0 || defH <= 0) return {};
    if (defW / defH > ratio) return {clampPositive(defH * ratio), def.height};
    return {def.width, clampPositive(defW / ratio)};
  }
  return def;  // step 4: the default object size
}

namespace {

// CSS Images 3 §5.5: the position along one axis; `free` is the container minus the object.
LayoutUnit positionAlong(const style::Length& position, LayoutUnit free) {
  if (position.isAuto() || !position.isSpecified()) return free / 2;
  return position.resolve(free);
}

}  // namespace

PhysicalRect objectFitRect(const style::ComputedStyle& s, PhysicalSize content, const gfx::IntrinsicSize& natural) {
  if (content.width <= LayoutUnit() || content.height <= LayoutUnit()) return {};
  using Fit = style::EObjectFit;
  PhysicalSize concrete = concreteObjectSize(natural, content);
  const Fit fit = s.objectFit();
  PhysicalSize size = content;
  const bool hasRatio = concrete.width > LayoutUnit() && concrete.height > LayoutUnit();
  const auto contain = [&]() {
    if (!hasRatio) return content;
    const double sx = content.width.toDouble() / concrete.width.toDouble(), sy = content.height.toDouble() / concrete.height.toDouble();
    const double k = std::min(sx, sy);
    return PhysicalSize{LayoutUnit::fromFloatRound(static_cast<float>(concrete.width.toDouble() * k)),
                        LayoutUnit::fromFloatRound(static_cast<float>(concrete.height.toDouble() * k))};
  };
  switch (fit) {
    case Fit::Fill: size = content; break;
    case Fit::Contain: size = contain(); break;
    case Fit::Cover: {
      if (!hasRatio) { size = content; break; }
      const double k = std::max(content.width.toDouble() / concrete.width.toDouble(),
                                content.height.toDouble() / concrete.height.toDouble());
      size = {LayoutUnit::fromFloatRound(static_cast<float>(concrete.width.toDouble() * k)),
              LayoutUnit::fromFloatRound(static_cast<float>(concrete.height.toDouble() * k))};
      break;
    }
    case Fit::None: size = concrete; break;
    case Fit::ScaleDown: {
      const PhysicalSize c = contain();
      size = (c.width < concrete.width || c.height < concrete.height) ? c : concrete;
      break;
    }
  }
  const style::LengthPoint& pos = s.objectPosition();
  return {{positionAlong(pos.x, content.width - size.width), positionAlong(pos.y, content.height - size.height)}, size};
}

}  // namespace web::layout

namespace web::layout {

// HTMLImageElement.width / .height, x and y report the used content box of the element's box (html-elements-embedded
// installs nothing itself: its change request asks layout to). The provider sees the box laid out last; an element
// without a box gets the attribute or natural size.
namespace {
[[maybe_unused]] const bool kRenderedSizeProviderInstalled = [] {
  html::HTMLImageElement::setRenderedSizeProvider([](const dom::Element& element) -> std::optional<gfx::IntSize> {
    const dom::Node& node = element;
    const auto* box = node.layoutObject() && node.layoutObject()->isBox() ? static_cast<const LayoutBox*>(node.layoutObject()) : nullptr;
    const PhysicalBoxFragment* fragment = box ? box->firstFragment() : nullptr;
    if (!fragment) return std::nullopt;
    const PhysicalBoxStrut& b = fragment->borders();
    const PhysicalBoxStrut& p = fragment->padding();
    const float zoom = box->style().effectiveZoom() > 0 ? box->style().effectiveZoom() : 1.f;
    const LayoutUnit w = fragment->size().width - b.horizontalSum() - p.horizontalSum();
    const LayoutUnit h = fragment->size().height - b.verticalSum() - p.verticalSum();
    return gfx::IntSize{static_cast<int>(std::lround(w.toFloat() / zoom)), static_cast<int>(std::lround(h.toFloat() / zoom))};
  });
  return true;
}();
}  // namespace

}  // namespace web::layout

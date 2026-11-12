// ReplacedPainter (docs/design/paint.md §4; Blink's ImagePainter, ReplacedPainter, VideoPainter, EmbeddedObjectPainter):
// the content of replaced boxes in the Foreground phase of CSS 2.1 Appendix E. The box's own background and border are
// painted by BoxPainter before; child frames (<iframe>, <frame>) are drawn by the phase driver when the frame has a display
// list. What is drawn here is clipped to the content box rounded by the inner border radii (CSS Backgrounds 3 §5.3, CSS
// Images 3 §5.5 "the replaced element's content is clipped to its content box").
#include <algorithm>
#include <cmath>

#include "base/string.h"
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/html_embedded_object.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"
#include "layout/layout_object.h"
#include "layout/replaced/replaced_sizing.h"
#include "paint/box/box_geometry.h"
#include "paint/painters.h"
#include "paint/replaced/image_fallback.h"
#include "style/computed_style.h"
#include "style/types/backgrounds.h"
#include "style/types/image.h"

namespace web::paint {

namespace {

using layout::LayoutReplaced;

// CSS Images 4 §5.3 image-rendering: pixelated and crisp-edges sample the nearest texel; auto and smooth filter. Blink's
// "auto" draws with its medium quality, which the HighQuality sampling of gfx stands for (display_list.h).
gfx::ImageSampling samplingFor(const style::ComputedStyle& s) {
  switch (style::imageRenderingMode(s)) {
    case style::ImageRenderingMode::Pixelated:
    case style::ImageRenderingMode::CrispEdges: return gfx::ImageSampling::Nearest;
    default: return gfx::ImageSampling::HighQuality;
  }
}

// What a replaced box shows once its source is known.
struct Content {
  RefPtr<const gfx::Image> image;
  RefPtr<const gfx::Bitmap> bitmap;   // a <canvas>: drawn as a bitmap, scaled bilinearly
  RefPtr<const style::StyleImage> styleImage;  // `content: url()` and gradients: resolved at the destination size
  gfx::IntrinsicSize natural;
  bool isImageElement = false;
  bool isCanvas = false;
};

Content contentOf(const LayoutReplaced& box) {
  Content c;
  c.natural = box.intrinsicSize();
  if (const auto* generated = dynamic_cast<const layout::LayoutGeneratedImage*>(&box)) {
    c.styleImage = generated->image();
    return c;
  }
  const dom::Node* node = box.node();
  if (!node || box.isPseudoElement()) return c;
  switch (box.replacedKind()) {
    case LayoutReplaced::ReplacedKind::Image:
      if (const auto* img = dynamic_cast<const html::HTMLImageElement*>(node)) {
        c.image = img->image();
        c.isImageElement = true;
      }
      break;
    case LayoutReplaced::ReplacedKind::Canvas:
      if (const auto* canvas = dynamic_cast<const html::HTMLCanvasElement*>(node)) {
        c.bitmap = canvas->bitmap();
        c.isCanvas = true;
      }
      break;
    case LayoutReplaced::ReplacedKind::Video:
      // HTML §4.8.9: while no video frame is available the poster frame is what the element shows.
      if (const auto* video = dynamic_cast<const html::HTMLVideoElement*>(node)) {
        c.image = video->posterImage();
        if (c.image) c.natural = c.image->intrinsicSize();
      }
      break;
    case LayoutReplaced::ReplacedKind::Embed:
    case LayoutReplaced::ReplacedKind::Object:
      // HTML §4.8.6-§4.8.7: an embedded image resource is painted like an <img>; a document is a child frame and an
      // unsupported type paints nothing (object fallback content is ordinary box content).
      if (const auto* object = dynamic_cast<const html::HTMLEmbeddedObjectBase*>(node))
        if (object->contentType() == html::EmbeddedContent::Image)
          if (RefPtr<loader::ImageResource> resource = object->imageResource()) c.image = resource->image();
      break;
    default: break;
  }
  return c;
}

// CSS Images 3 §5.5 object-fit/object-position inside the content box, in the current space; snapped to device pixels as
// Blink's ToPixelSnappedRect(dest_rect).
gfx::Rect destinationRect(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const gfx::IntrinsicSize& natural) {
  const layout::PhysicalRect content = f.contentBoxRect();
  const layout::PhysicalRect fit = layout::objectFitRect(f.style(), content.size, natural);
  return box::snappedRect(offset + content.offset + fit.offset, fit.size);
}

}  // namespace

void ReplacedPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (phase != PaintPhase::Foreground) return;
  const layout::LayoutObject* o = f.layoutObject();
  if (!o || !o->isReplaced()) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  const auto& replaced = static_cast<const LayoutReplaced&>(*o);
  const box::BoxGeometry g = box::computeBoxGeometry(f, offset, s);
  if (g.contentBox.rect.isEmpty()) return;
  const gfx::Rect cull = ctx.cullRectInLocalSpace();
  if (!cull.isEmpty() && !g.contentBox.rect.intersects(cull)) return;

  DisplayListBuilder& b = ctx.builder();
  const Content content = contentOf(replaced);
  const bool hasFallback = content.isImageElement && !content.image && replaced::paintsImageFallback(replaced);

  // Everything below is clipped to the content box, rounded by the inner radii.
  b.save();
  if (g.contentBox.isRounded()) b.clipRoundedRect(g.contentBox);
  else b.clipRect(g.contentBox.rect);

  if (content.bitmap && content.bitmap->width() > 0 && content.bitmap->height() > 0) {
    DrawCanvasBitmapItem item;
    item.bitmap = content.bitmap;
    item.dest = destinationRect(f, offset, content.natural);
    item.sampling = samplingFor(s) == gfx::ImageSampling::Nearest ? gfx::ImageSampling::Nearest : gfx::ImageSampling::Bilinear;
    if (!item.dest.isEmpty()) b.drawCanvasBitmap(std::move(item));
  } else if (content.image) {
    DrawImageItem item;
    item.image = content.image;
    item.dest = destinationRect(f, offset, content.natural);
    item.sampling = samplingFor(s);
    item.animationTime = ctx.options().animationTime / 1000.0;   // PaintOptions is in ms, gfx::Image::draw in seconds
    if (!item.dest.isEmpty()) b.drawImage(std::move(item));
  } else if (content.styleImage && content.styleImage->isLoaded() && !content.styleImage->errorOccurred()) {
    const gfx::Rect dest = destinationRect(f, offset, content.natural);
    if (!dest.isEmpty())
      if (RefPtr<const gfx::Image> image = content.styleImage->imageForSize(gfx::Size(dest.width, dest.height), s)) {
        DrawImageItem item;
        item.image = std::move(image);
        item.dest = dest;
        item.sampling = samplingFor(s);
        item.animationTime = ctx.options().animationTime / 1000.0;   // PaintOptions is in ms, gfx::Image::draw in seconds
        b.drawImage(std::move(item));
      }
  } else if (hasFallback) {
    replaced::paintImageFallback(replaced, f, offset, g, ctx);
  }
  b.restore();
}

}  // namespace web::paint

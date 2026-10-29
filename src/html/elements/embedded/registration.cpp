// Element class registration: HTML §4.8 embedded content (img picture source iframe embed object video audio track
// canvas map area), plus the obsolete frame element.
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/html_embedded_object.h"
#include "html/elements/embedded/html_frame_elements.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_map_area.h"
#include "html/elements/embedded/html_media_element.h"
#include "html/elements/embedded/html_picture_source.h"
#include "html/elements/html_element.h"

namespace web::html {

void registerEmbeddedContentElements(ElementClassRegistry& registry) {
  registry.add<HTMLImageElement>(AtomicString("img"));
  registry.add<HTMLPictureElement>(AtomicString("picture"));
  registry.add<HTMLSourceElement>(AtomicString("source"));
  registry.add<HTMLIFrameElement>(AtomicString("iframe"));
  registry.add<HTMLFrameElement>(AtomicString("frame"));
  registry.add<HTMLEmbedElement>(AtomicString("embed"));
  registry.add<HTMLObjectElement>(AtomicString("object"));
  registry.add<HTMLVideoElement>(AtomicString("video"));
  registry.add<HTMLAudioElement>(AtomicString("audio"));
  registry.add<HTMLTrackElement>(AtomicString("track"));
  registry.add<HTMLCanvasElement>(AtomicString("canvas"));
  registry.add<HTMLMapElement>(AtomicString("map"));
  registry.add<HTMLAreaElement>(AtomicString("area"));
}

}  // namespace web::html

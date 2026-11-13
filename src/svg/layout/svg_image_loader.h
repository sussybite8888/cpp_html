// The image request of an SVG <image> element (SVG 2 §12.3): `href` (else xlink:href) is fetched like an HTML image
// (no srcset), delaying the document's load event while in flight. A data: URL decodes synchronously. Documents without
// a host (SVG used as an image) load nothing but data: URLs (docs/design/svg.md §7). When the image arrives the
// outermost svg is marked for layout and a rendering update is scheduled.
#pragma once

#include <optional>

#include "base/ref_counted.h"
#include "gfx/geometry.h"
#include "gfx/image.h"

namespace web::svg {

class SVGElement;

// The decoded image of an <image> element, starting or reusing its request; null while loading, failed or absent.
RefPtr<gfx::Image> svgImageFor(const SVGElement& image);
// Its natural size (CSS Images 3 §4), when the image has one.
std::optional<gfx::DoubleSize> svgImageNaturalSize(const SVGElement& image);
// Drops requests of elements nothing else references (called by the requests themselves; exposed for tests).
void purgeSVGImageRequests();
size_t svgImageRequestCount();

}  // namespace web::svg

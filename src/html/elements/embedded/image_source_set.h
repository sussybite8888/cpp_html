// Responsive image source selection (HTML §4.8.4.3 "Images", sections "Parsing a srcset attribute",
// "Parsing a sizes attribute", "Selecting an image source" and "Updating the source set"). Pure functions on strings
// and a css::MediaEnvironment so they can be tested without a document.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "base/string.h"
#include "css/conditional/media_query.h"

namespace web::dom {
class Document;
class Element;
}  // namespace web::dom

namespace web::html {

// One image candidate string of a srcset attribute (HTML "image source": URL plus width or density descriptor).
struct ImageCandidate {
  String url;                      // as written (not yet parsed against the base URL)
  std::optional<double> density;   // x descriptor
  std::optional<uint32_t> width;   // w descriptor (CSS px of the source image)
};

// HTML "parse a srcset attribute" (§4.8.4.3.? step-by-step tokenizer and descriptor parser). Invalid candidates are
// dropped; never fails.
std::vector<ImageCandidate> parseSrcsetAttribute(StringView input);

// HTML "parse a sizes attribute": the used source size in CSS px. Invalid entries are skipped; the default is
// 100vw. The media conditions are evaluated against `environment`.
double parseSizesAttribute(StringView sizes, const css::MediaEnvironment& environment);

// A CSS <length> or calc()/min()/max()/clamp() of lengths, resolved to px (viewport units against `environment`,
// font-relative units against the initial 16px font). nullopt when the text is not a valid non-percentage length.
std::optional<double> resolveSourceSizeLength(StringView text, const css::MediaEnvironment& environment);

struct SelectedImageSource {
  String url;       // as written
  double density;   // selected pixel density
};

// HTML "select an image source from a source set": normalises width descriptors with `sourceSize`, removes
// duplicate densities and picks the smallest density >= `devicePixelRatio`, else the largest (Chrome's
// BestFitSourceForImageAttributes). `defaultSource` is the img's src, appended with density 1 when the srcset has
// no 1x candidate and no width descriptors (HTML "update the source set" step 4.?). nullopt when nothing is left.
std::optional<SelectedImageSource> selectImageSource(std::vector<ImageCandidate> candidates, const String& defaultSource,
                                                     double sourceSize, double devicePixelRatio);

// Whether the user agent supports an image MIME type (a <source type> value, parameters ignored): the formats codec
// decodes plus SVG. AVIF is excluded because it cannot be decoded here, so a fallback source is chosen instead.
bool supportedImageType(const String& type);

// The media environment of a document (viewport size and device scale factor from its host; defaults without one).
css::MediaEnvironment mediaEnvironmentFor(const dom::Document& document);

}  // namespace web::html

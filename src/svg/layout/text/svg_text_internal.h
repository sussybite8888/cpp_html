// The stages of layoutSVGText (svg_text_layout.h), shared between its files (svg-text internal).
//   collect  (svg_text_content.cpp)  the characters after white-space processing, the text content elements, and the
//                                    resolved x/y/dx/dy/rotate of every character (SVG 2 §11.8.3 steps 1-2)
//   shape    (svg_text_shaping.cpp)  screen-size fonts and baseline tables, bidi levels, shaping into advances and
//                                    glyphs, and the CSS positions of each anchored chunk (step 3, CSS layout)
//   position (svg_text_layout.cpp)   dx/dy, textLength, x/y, text-anchor, textPath and baseline-shift (steps 4-8)
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "svg/dom_types/svg_values.h"
#include "svg/layout/text/svg_text_layout.h"

namespace web::svg {

// SVG 2 §11.8.3 "resolve character positioning": the values a character takes from the x, y, dx, dy and rotate lists.
struct SVGTextCharAttributes {
  std::optional<double> x, y, dx, dy, rotate;
  bool positioned() const { return x || y || dx || dy || rotate; }
};

// An element whose textLength applies (SVG 2 §11.8.3 step 5), in post-order (descendants first).
struct SVGTextLengthRequest {
  uint32_t element = 0;
  double length = 0;
  bool glyphs = false;   // lengthAdjust="spacingAndGlyphs"
};

struct SVGTextBuilder {
  explicit SVGTextBuilder(SVGTextLayout& l) : layout(l) {}
  SVGTextLayout& layout;
  std::u16string text;                      // the characters' UTF-16 units, in order
  std::vector<uint32_t> charStart;          // first unit of each character in `text`
  std::vector<SVGTextCharAttributes> attrs; // per character
  std::vector<SVGTextLengthRequest> textLengths;
  std::vector<double> css;                  // per character: CSS inline position of its start edge (step 3)
  std::vector<uint8_t> levels;              // bidi level per unit of `text`
};

// Characters beyond this many are not laid out (hostile documents stay bounded).
constexpr size_t kMaxSVGTextChars = 1u << 18;

void collectSVGText(const SVGElement& text, SVGTextBuilder&);
void shapeSVGText(SVGTextBuilder&);
void positionSVGText(SVGTextBuilder&);

// Shared helpers.
bool isTextContentChild(const dom::Element&);          // tspan, textPath, a (SVG 2 §11.1.1)
double userFontSize(const style::ComputedStyle&);      // computed font-size in user units (zoom removed)
// A <length> attribute value in user units (SVG 2 §4.5): absolute units, em/ex of `style`, percentages of the
// nearest viewport's `mode` dimension.
double resolveTextLength(const SVGElement& e, const style::ComputedStyle& style, const SVGLengthValue& value, SVGLengthMode mode);

}  // namespace web::svg

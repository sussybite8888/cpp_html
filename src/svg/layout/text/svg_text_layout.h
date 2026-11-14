// SVG text layout (docs/design/svg.md §3 "LayoutSVGText"): the SVG 2 text layout algorithm (SVG 2 §11.8.3) on top of
// the fonts module's shaping, for one <text> element and its text content child elements (tspan, textPath, a).
//
// The result is a list of addressable characters (SVG 2 §11.8.3 "addressable": a code point that white-space
// processing kept; a surrogate pair is one character of two UTF-16 units), each with its advance, its glyphs, the
// position of its start edge on the dominant baseline ("current text position") and its rotation, plus per-element
// records (fonts, baselines, textPath geometry). Painting (svg_text_painter.cpp), hit testing, bounding boxes, the
// SVGTextContentElement queries and the geometry provider's text quads are all answered from it, so what is drawn,
// hit and reported always agrees.
//
// Geometry model (Chrome 156, tests/probes/svg-text/queries.chrome.json):
//   * Every character has a "line space": x along the inline axis from the character's left edge, y across it with
//     0 on the position's baseline and the glyph tops towards -y (CSS Writing Modes 4 §7.1). charTransform() maps
//     it to the text element's user space: translate(position) * rotate(angle + frame) * scale(lengthAdjust, 1) *
//     translate(-startEdge, 0), where startEdge is the advance for a right-to-left character (whose position is its
//     right edge) and the frame is 90 degrees for vertical text that is not on a path.
//   * The character cell (getExtentOfChar, bounding boxes, hit testing, text quads) spans the advance along x and
//     the primary font's ascent + descent across, with the alphabetic baseline at `dominant` (the dominant-baseline
//     offset, Chrome keeps it out of the reported positions). baseline-shift and alignment-baseline move the position
//     itself (Chrome reports them in getStartPositionOfChar).
//   * Fonts are made at the screen size (Blink's LayoutSVGInlineText::ComputeNewScaledFontForStyle): the font size
//     times the scale of the user-to-device transform, so metrics round as on screen; every length is then divided
//     back into user units.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "base/ref_counted.h"
#include "fonts/font.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "style/computed_style.h"

namespace web::dom {
class Element;
class Text;
}

namespace web::svg {

class SVGElement;

constexpr uint32_t kNoIndex = 0xffffffffu;

// A text content element of the layout: index 0 is the <text> element, the others are its rendered tspan, textPath
// and a descendants in tree order.
struct SVGTextElementInfo {
  const SVGElement* element = nullptr;
  const style::ComputedStyle* style = nullptr;
  uint32_t parent = kNoIndex;
  uint32_t first = 0, end = 0;            // characters [first, end) of its subtree
  uint32_t textPath = kNoIndex;           // index into SVGTextLayout::paths when this is a textPath
  // Primary font metrics in user units (from the screen-size font, SVG 2 §11.10.2 baseline tables).
  double fontSize = 0;                    // user units
  double fontScale = 1;                   // screen-size font size / fontSize (the layout's scale, clamped)
  double ascent = 0, descent = 0, xHeight = 0, lineSpacing = 0;
  double underlinePosition = 0, underlineThickness = 0;
  double dominant = 0;                    // line-space y of the alphabetic baseline (dominant-baseline)
  double central = 0;                     // line-space y of the central baseline (upright glyphs hang from it)
  double shift = 0;                       // baseline-shift + alignment-baseline, accumulated, towards -y ("up")
  RefPtr<fonts::FontList> fonts;          // the screen-size font list
};

// One glyph of a character, in the character's line space (x from the left edge, y from the position's baseline).
struct SVGTextGlyph {
  uint32_t font = 0;                      // into SVGTextLayout::fonts
  fonts::GlyphId id = 0;
  float x = 0, y = 0;
  bool upright = false;                   // drawn upright in vertical text (CSS Writing Modes 4 §7.1)
};

struct SVGTextCharacter {
  const dom::Text* node = nullptr;
  uint32_t offset = 0;                    // first UTF-16 unit of the character in `node`
  uint8_t units = 1;                      // 1, or 2 for a surrogate pair
  uint32_t code = 0;                      // the code point after white-space processing
  uint32_t owner = 0;                     // element whose child `node` is
  uint32_t textPath = kNoIndex;           // the textPath (element index) the character is in
  // Shaping.
  double advance = 0;                     // user units along the inline axis, letter- and word-spacing included
  bool rtl = false;                       // bidi level is odd
  bool middle = false;                    // continues a grapheme cluster (SVG 2 "middle"): it has no own position
  bool upright = false;
  uint32_t firstGlyph = 0, glyphCount = 0;
  uint32_t item = 0;                      // inline item (characters of one item share LayoutUnit snapping)
  double cssLeft = 0;                     // left edge in the CSS layout of its chunk (snapped)
  double boxAscent = 0, boxDescent = 0;   // the cell's extent in the bounding box: the taller of the primary and
                                          // the glyphs' fonts (Chrome's fragment height includes fallback fonts)
  // Layout.
  gfx::DoublePoint position;              // start edge on the baseline (shifted by baseline-shift)
  double angle = 0;                       // degrees: rotate plus the path tangent
  double lengthAdjust = 1;                // textLength spacingAndGlyphs factor along the inline axis
  bool hidden = false;                    // off its path, or in a textPath that does not render
  bool offPath = false;                   // hidden because its middle is off the path
  bool anchored = false;                  // starts an anchored chunk
};

struct SVGTextPathInfo {
  bool valid = false;                     // references a usable <path>
  gfx::Path path;                         // in the text's user space (the path's own transform applied)
  double startOffset = 0;
};

class SVGTextLayout {
 public:
  std::vector<SVGTextElementInfo> elements;
  std::vector<SVGTextCharacter> chars;
  std::vector<SVGTextGlyph> glyphs;
  std::vector<RefPtr<fonts::Font>> fonts;  // screen-size fonts
  std::vector<SVGTextPathInfo> paths;
  bool vertical = false;
  double scale = 1;                        // screen size / user size of the fonts
  std::unordered_map<const SVGElement*, uint32_t> elementIndex;   // element -> index into `elements`

  bool empty() const { return chars.empty(); }
  // The element's index, or kNoIndex.
  uint32_t indexOf(const SVGElement&) const;
  // Line space of character i to the text element's user space (see the file comment).
  gfx::AffineTransform charTransform(uint32_t i) const;
  // The rotation the frame adds: 90 for vertical text off a path, else 0.
  double frameAngle(uint32_t i) const;
  // Whether the glyphs of character i are drawn sideways in vertical text (getRotationOfChar adds 90 for them).
  bool sideways(uint32_t i) const { return vertical && chars[i].textPath == kNoIndex && !chars[i].upright; }
  // The character cell in line space and in user space (a quad: the transform may rotate it).
  gfx::DoubleRect localCell(uint32_t i) const;
  gfx::DoubleQuad cell(uint32_t i) const;
  // Start and end edge points on the position's baseline, in user space (getStart/EndPositionOfChar).
  gfx::DoublePoint startPoint(uint32_t i) const;
  gfx::DoublePoint endPoint(uint32_t i) const;
  // SVG 2 §8.10 object bounding box of element `index`'s characters: the union of their cells; nullopt when none is
  // laid out.
  std::optional<gfx::DoubleRect> boundingBox(uint32_t index) const;
  // The advance of characters [first, end) the way Chrome sums text fragments (getComputedTextLength,
  // getSubStringLength): each run of one item spans from its first snapped left edge to its last snapped right edge.
  double rangeLength(uint32_t first, uint32_t end) const;
  // The element's characters' UTF-16 units: the index space of the SVGTextContentElement methods.
  uint32_t unitCount(uint32_t index) const;
  // The character holding unit `unit` of element `index` (kNoIndex when out of range).
  uint32_t charAtUnit(uint32_t index, uint32_t unit) const;
  // The unit index (within element `index`) where character `c` starts.
  uint32_t unitOfChar(uint32_t index, uint32_t c) const;
  // The topmost character whose cell contains `user` (kNoIndex when none).
  uint32_t charAtPoint(gfx::DoublePoint user) const;
};

// SVG 2 §11.8.3: lays out `text` (a rendered <text> element with an up-to-date computed style). `scale` is the
// user-to-device scale the fonts are made at (1 when unknown).
std::unique_ptr<SVGTextLayout> layoutSVGText(const SVGElement& text, double scale);

// The user-to-device scale of `text`'s user space (Blink's SVGLayoutSupport::CalculateScreenFontSizeScalingFactor:
// sqrt((a^2 + b^2 + c^2 + d^2) / 2) of the CTM to the outermost svg's content box times the device pixel ratio).
double screenScaleOf(const SVGElement& text);

// The cached layout of a rendered <text> element (recomputed when its subtree's DOM, computed styles, textPath
// targets or screen scale change); null when the element does not render.
std::shared_ptr<const SVGTextLayout> svgTextLayoutFor(const SVGElement& text);
// Drops every cached layout (tests).
void clearSVGTextLayoutCache();
size_t svgTextLayoutCacheSize();

}  // namespace web::svg

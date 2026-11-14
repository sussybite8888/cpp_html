// svg-text's side of the seams: SVGTextLayoutHooks (svg_text_hooks.h: bounding boxes, painting, hit testing, the
// geometry provider's text quads and clipPath outlines) and SVGTextBridge (svg_bridges.h: the SVG 2 §11.5
// SVGTextContentElement methods), both answered from the cached SVGTextLayout.
#include <algorithm>

#include "dom/document.h"
#include "dom/character_data.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/layout/text/svg_text_layout.h"
#include "svg/layout/text/svg_text_painter.h"
#include "svg/registration.h"

namespace web::svg {
namespace {

std::shared_ptr<const SVGTextLayout> layoutOf(const SVGElement& textContent) {
  const SVGElement* text = SVGTextLayoutHooks::textElementOf(textContent);
  return text ? svgTextLayoutFor(*text) : nullptr;
}

class TextHooks final : public SVGTextLayoutHooks {
 public:
  std::optional<gfx::DoubleRect> boundingBox(const SVGElement& e) override {
    std::shared_ptr<const SVGTextLayout> layout = layoutOf(e);
    if (!layout) return std::nullopt;
    return layout->boundingBox(layout->indexOf(e));
  }

  void paint(const SVGElement& text, SVGTextPaintContext& context) override {
    if (std::shared_ptr<const SVGTextLayout> layout = svgTextLayoutFor(text)) paintSVGText(*layout, context);
  }

  const SVGElement* hitTest(const SVGElement& text, gfx::DoublePoint user) override {
    std::shared_ptr<const SVGTextLayout> layout = svgTextLayoutFor(text);
    return layout ? hitTestSVGText(*layout, user) : nullptr;
  }

  std::vector<gfx::DoubleQuad> textQuads(const SVGElement& owner, const dom::Text& node, uint32_t start, uint32_t end) override {
    std::vector<gfx::DoubleQuad> out;
    std::shared_ptr<const SVGTextLayout> layout = layoutOf(owner);
    if (!layout) return out;
    const uint32_t index = layout->indexOf(owner);
    if (index == kNoIndex) return out;
    // One quad per text fragment (a run of characters of one inline item: they share their rotation, so the run's
    // cells form one rectangle in its line space), as Chrome's Range.getClientRects reports SVG text.
    const SVGTextLayout& L = *layout;
    auto wanted = [&](uint32_t i) {
      const SVGTextCharacter& c = L.chars[i];
      return c.node == &node && !c.hidden && c.offset + c.units > start && c.offset < end;
    };
    for (uint32_t i = L.elements[index].first; i < L.elements[index].end;) {
      if (!wanted(i)) {
        ++i;
        continue;
      }
      uint32_t j = i + 1;
      while (j < L.elements[index].end && wanted(j) && L.chars[j].item == L.chars[i].item) ++j;
      const gfx::AffineTransform first = L.charTransform(i);
      gfx::AffineTransform frame = first;
      frame.e = frame.f = 0;
      std::optional<gfx::AffineTransform> inverse = frame.inverse();
      if (!inverse) {
        i = j;
        continue;
      }
      std::optional<gfx::DoubleRect> run;
      for (uint32_t k = i; k < j; ++k) {
        const gfx::AffineTransform m = L.charTransform(k);
        const gfx::DoublePoint origin = inverse->map(gfx::DoublePoint(m.e, m.f));
        const gfx::DoubleRect cell = L.localCell(k);
        const gfx::DoubleRect r{origin.x + cell.x, origin.y + cell.y, cell.width, cell.height};
        run = run ? run->uniteEvenIfEmpty(r) : r;
      }
      const gfx::DoubleRect r = *run;
      out.push_back({frame.map(gfx::DoublePoint(r.x, r.y)), frame.map(gfx::DoublePoint(r.right(), r.y)),
                     frame.map(gfx::DoublePoint(r.right(), r.bottom())), frame.map(gfx::DoublePoint(r.x, r.bottom()))});
      i = j;
    }
    return out;
  }

  std::optional<gfx::Path> clipOutline(const SVGElement& text) override {
    std::shared_ptr<const SVGTextLayout> layout = svgTextLayoutFor(text);
    if (!layout) return std::nullopt;
    return svgTextOutline(*layout);
  }
};

// The layout and element index behind an SVGTextContentElement query; `layout` is null for an element that does
// not render (Chrome then answers 0 characters, zero lengths and -1).
struct Query {
  std::shared_ptr<const SVGTextLayout> layout;
  uint32_t index = kNoIndex;
  bool valid() const { return layout && index != kNoIndex; }
};

class TextBridge final : public SVGTextBridge {
 public:
  std::optional<int> numberOfChars(const SVGTextContentElement& e) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    return q->valid() ? static_cast<int>(q->layout->unitCount(q->index)) : 0;
  }

  // SVG 2 §11.5: the sum of the advances (after textLength's spacingAndGlyphs stretch, before its spacing).
  std::optional<double> computedTextLength(const SVGTextContentElement& e) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    if (!q->valid()) return 0.0;
    const SVGTextElementInfo& info = q->layout->elements[q->index];
    return q->layout->rangeLength(info.first, info.end);
  }

  std::optional<double> subStringLength(const SVGTextContentElement& e, unsigned charnum, unsigned nchars) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    if (!q->valid()) return 0.0;
    const uint32_t first = q->layout->charAtUnit(q->index, charnum);
    if (first == kNoIndex) return 0.0;
    const uint64_t endUnit = static_cast<uint64_t>(charnum) + nchars;
    uint32_t end = first;
    const SVGTextElementInfo& info = q->layout->elements[q->index];
    for (uint64_t unit = q->layout->unitOfChar(q->index, first); end < info.end && unit < endUnit; ++end) unit += q->layout->chars[end].units;
    return q->layout->rangeLength(first, end);
  }

  std::optional<gfx::DoublePoint> startPositionOfChar(const SVGTextContentElement& e, unsigned charnum) override {
    return pointOf(e, charnum, true);
  }
  std::optional<gfx::DoublePoint> endPositionOfChar(const SVGTextContentElement& e, unsigned charnum) override {
    return pointOf(e, charnum, false);
  }

  std::optional<gfx::DoubleRect> extentOfChar(const SVGTextContentElement& e, unsigned charnum) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    const uint32_t c = q->valid() ? q->layout->charAtUnit(q->index, charnum) : kNoIndex;
    if (c == kNoIndex || q->layout->chars[c].hidden) return gfx::DoubleRect();
    return q->layout->cell(c).boundingBox();
  }

  // The character's rotation: rotate, the path's tangent and, for a sideways glyph in vertical text, 90 degrees.
  std::optional<double> rotationOfChar(const SVGTextContentElement& e, unsigned charnum) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    const uint32_t c = q->valid() ? q->layout->charAtUnit(q->index, charnum) : kNoIndex;
    if (c == kNoIndex || q->layout->chars[c].hidden) return 0.0;
    double angle = q->layout->chars[c].angle + (q->layout->sideways(c) ? 90 : 0);
    angle = std::fmod(angle, 360);
    return angle;
  }

  std::optional<int> charNumAtPosition(const SVGTextContentElement& e, gfx::DoublePoint point) override {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    if (!q->valid()) return -1;
    const SVGTextLayout& L = *q->layout;
    const SVGTextElementInfo& info = L.elements[q->index];
    for (uint32_t i = info.end; i-- > info.first;) {
      if (L.chars[i].hidden) continue;
      std::optional<gfx::AffineTransform> inverse = L.charTransform(i).inverse();
      if (!inverse) continue;
      const gfx::DoublePoint local = inverse->map(point);
      const gfx::DoubleRect r = L.localCell(i);
      if (local.x >= r.x && local.x <= r.right() && local.y >= r.y && local.y <= r.bottom()) return static_cast<int>(L.unitOfChar(q->index, i));
    }
    return -1;
  }

 private:
  // nullopt: no rendering at all (the DOM's fallback answers); otherwise the layout after a style and layout update.
  static std::optional<Query> query(const SVGTextContentElement& e) {
    dom::Document& doc = e.document();
    if (!doc.renderingHost()) return std::nullopt;
    Query q;
    if (!e.isConnected()) return q;
    doc.updateStyleAndLayoutIfNeeded();
    q.layout = layoutOf(e);
    if (q.layout) q.index = q.layout->indexOf(e);
    return q;
  }

  static std::optional<gfx::DoublePoint> pointOf(const SVGTextContentElement& e, unsigned charnum, bool start) {
    std::optional<Query> q = query(e);
    if (!q) return std::nullopt;
    const uint32_t c = q->valid() ? q->layout->charAtUnit(q->index, charnum) : kNoIndex;
    if (c == kNoIndex || q->layout->chars[c].hidden) return gfx::DoublePoint();
    return start ? q->layout->startPoint(c) : q->layout->endPoint(c);
  }
};

}  // namespace

void registerSVGText() {
  static TextHooks* hooks = new TextHooks();
  static TextBridge* bridge = new TextBridge();
  setSVGTextLayoutHooks(hooks);
  setSVGTextBridge(bridge);
}

}  // namespace web::svg

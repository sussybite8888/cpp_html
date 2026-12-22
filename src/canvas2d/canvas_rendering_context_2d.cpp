#include "canvas2d/canvas_rendering_context_2d.h"

#include "css/om/property_value_set.h"
#include "dom/document.h"
#include "style/style_engine.h"

namespace web::canvas2d {

RefPtr<CanvasRenderingContext2D> CanvasRenderingContext2D::create(html::HTMLCanvasElement& canvas, const CanvasRenderingContext2DSettings& settings,
                                                                  gfx::IntSize size) {
  return adoptRef(new CanvasRenderingContext2D(canvas, settings, size));
}

void CanvasRenderingContext2D::resize(int width, int height) {
  resizeBacking(width, height);
  didDraw();
}

const dom::Node* CanvasRenderingContext2D::canvasNode() const { return &canvas_; }

const dom::Document* CanvasRenderingContext2D::hostDocument() const { return &canvas_.document(); }

// Blink resolves relative font units and `inherit` direction against the canvas element's computed style
// when it is in a document, updating it first (Blink's UpdateStyleAndLayoutTreeForElement); a detached canvas uses the
// defaults (10px sans-serif, ltr, black).
const style::ComputedStyle* CanvasRenderingContext2D::elementStyle() const {
  dom::Document& document = canvas_.document();
  if (document.renderingHost() && document.needsStyleRecalc()) document.updateStyleAndLayoutIfNeeded();
  return currentStyle();
}

const style::ComputedStyle* CanvasRenderingContext2D::currentStyle() const {
  if (!canvas_.isConnected()) return nullptr;
  style_ = canvas_.computedStyle();
  if (!style_) {
    dom::Document& document = canvas_.document();
    if (document.renderingHost()) style_ = style::StyleEngine::from(document).ensureComputedStyle(canvas_);
  }
  return style_.get();
}

fonts::WebFontProvider* CanvasRenderingContext2D::webFontProvider() const {
  const style::ComputedStyle* style = currentStyle();
  return style ? style->webFontProvider() : nullptr;
}

// Blink's GetCurrentColor reads the inline `color` declaration of a connected canvas, not the computed colour that HTML
// §4.12.5.1.5 names: a colour inherited or set by a sheet, var(), inherit, a system colour or color-mix() gives black
// (tests/probes/canvas2d/review3.chrome.json "currentColor"). A deliberate deviation for Chrome parity.
std::optional<ParsedCanvasColor> CanvasRenderingContext2D::currentColor() const {
  if (!canvas_.isConnected()) return std::nullopt;
  const css::CSSPropertyValueSet* declarations = style::StyleEngine::from(canvas_.document()).inlineStyle(canvas_);
  if (!declarations) return std::nullopt;
  return parseCanvasDeclaredColor(declarations->getPropertyValue(css::PropertyId::Color));
}

}  // namespace web::canvas2d

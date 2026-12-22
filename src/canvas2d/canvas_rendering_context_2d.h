// CanvasRenderingContext2D (HTML §4.12.5.1): the "2d" context of an HTMLCanvasElement.
#pragma once

#include "canvas2d/canvas_2d_base.h"
#include "html/canvas/canvas_context.h"
#include "html/canvas/html_canvas_element.h"

namespace web::canvas2d {

class CanvasRenderingContext2D final : public html::CanvasRenderingContext, public BaseRenderingContext2D {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `size` is the element's current width/height (default 300x150, HTML §4.12.5).
  static RefPtr<CanvasRenderingContext2D> create(html::HTMLCanvasElement&, const CanvasRenderingContext2DSettings&,
                                                 gfx::IntSize size = gfx::IntSize(300, 150));
  html::HTMLCanvasElement& canvas() const { return canvas_; }
  const CanvasRenderingContext2DSettings& settings() const { return getContextAttributes(); }

  // html::CanvasRenderingContext
  RefPtr<const gfx::Bitmap> bitmap() const override { return currentBitmap(); }  // straight alpha, cached until dirty
  void resize(int width, int height) override;  // canvas width/height change: reset state and pixels
  bool isOpaque() const override { return !hasAlpha(); }
  String contextType() const override { return "2d"; }
  // The context's wrapper keeps its canvas element alive (`ctx.canvas`), and the element's wrapper keeps the context's.
  const ScriptWrappable* wrapperOwner() const override { return &canvas_; }

  // The canvas element's `color` declaration (currentcolor), computed style and document, for relative font units.
  std::optional<ParsedCanvasColor> currentColor() const override;
  const style::ComputedStyle* elementStyle() const override;
  const dom::Document* hostDocument() const override;
  fonts::WebFontProvider* webFontProvider() const override;

 protected:
  const dom::Node* canvasNode() const override;
  void contentDidChange() override { didDraw(); canvas_.didDraw(); }
  void originTainted() override { canvas_.setOriginClean(false); }

 private:
  CanvasRenderingContext2D(html::HTMLCanvasElement& canvas, const CanvasRenderingContext2DSettings& settings, gfx::IntSize size)
      : BaseRenderingContext2D(size.width, size.height, settings), canvas_(canvas) {}
  // The element's computed style as it is (null when it is not connected).
  const style::ComputedStyle* currentStyle() const;
  html::HTMLCanvasElement& canvas_;
  mutable std::shared_ptr<const style::ComputedStyle> style_;  // keeps the style that elementStyle() hands out alive
};

}  // namespace web::canvas2d

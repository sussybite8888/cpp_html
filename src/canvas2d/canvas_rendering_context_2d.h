// CanvasRenderingContext2D (HTML §4.12.5.1): the "2d" context of an HTMLCanvasElement.
#pragma once

#include "canvas2d/canvas_2d_base.h"
#include "html/canvas/canvas_context.h"

namespace web::canvas2d {

class CanvasRenderingContext2D final : public html::CanvasRenderingContext, public BaseRenderingContext2D {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `size` is the element's current width/height (default 300x150, HTML §4.12.5). HTMLCanvasElement is created by
  // html-elements-embedded after wave 0; until then the registered factory uses the default and the element
  // reports changes through resize().
  static RefPtr<CanvasRenderingContext2D> create(html::HTMLCanvasElement&, const CanvasRenderingContext2DSettings&,
                                                 gfx::IntSize size = gfx::IntSize(300, 150));
  html::HTMLCanvasElement& canvas() const { return canvas_; }
  const CanvasRenderingContext2DSettings& settings() const { return settings_; }

  // html::CanvasRenderingContext
  RefPtr<const gfx::Bitmap> bitmap() const override { return currentBitmap(); }  // straight alpha, cached until dirty
  void resize(int width, int height) override;  // canvas width/height change: reset state and pixels
  bool isOpaque() const override { return !hasAlpha(); }
  String contextType() const override { return "2d"; }

 protected:
  void contentDidChange() override { didDraw(); }

 private:
  CanvasRenderingContext2D(html::HTMLCanvasElement& canvas, const CanvasRenderingContext2DSettings& settings, gfx::IntSize size)
      : BaseRenderingContext2D(size.width, size.height, settings.alpha), canvas_(canvas), settings_(settings) {}
  html::HTMLCanvasElement& canvas_;
  CanvasRenderingContext2DSettings settings_;
};

}  // namespace web::canvas2d

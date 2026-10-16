# canvas2d: CanvasRenderingContext2D (+ Path2D, ImageData, gradients, patterns,
# text) for <canvas>, mapped onto gfx::ExtCanvas and the fonts module.
cpp_html_add_module(canvas2d DEPENDS base dom html gfx fonts js)

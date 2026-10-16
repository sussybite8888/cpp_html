# canvas2d: CanvasRenderingContext2D (+ Path2D, ImageData, gradients, patterns,
# text) for <canvas>, mapped onto gfx::ExtCanvas and the fonts module.
# css and style are for the font shorthand and FontBuilder (canvas_text); codec encodes toBlob/convertToBlob.
cpp_html_add_module(canvas2d DEPENDS base dom html css style gfx fonts codec)

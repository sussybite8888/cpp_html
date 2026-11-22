# canvas2d: CanvasRenderingContext2D (+ Path2D, ImageData, gradients, patterns,
# text) for <canvas>, mapped onto gfx::ExtCanvas and the fonts module.
# css and style are for the font shorthand, filters and colours (canvas_text, canvas_filter, canvas_state); unicode is the
# bidi algorithm of canvas text; codec encodes toBlob/convertToBlob and decodes createImageBitmap(Blob); webapi supplies
# the Blob that convertToBlob resolves with.
cpp_html_add_module(canvas2d DEPENDS base dom html css style gfx fonts codec unicode webapi)

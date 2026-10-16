# gfx: geometry, LayoutUnit, colors, paths, bitmaps, and canvas_ext (the layer
# that provides what cpp_canvas lacks on top of its public API).
cpp_html_add_module(gfx DEPENDS base LINK cpp_canvas)

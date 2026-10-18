# gfx: geometry, LayoutUnit, colors, paths, bitmaps, and canvas_ext (the layer
# that provides what cpp_canvas lacks on top of its public API). The unit tests decode the Chrome reference PNGs with
# the codec module (a test-only link: codec itself depends on gfx).
cpp_html_add_module(gfx DEPENDS base LINK cpp_canvas TEST_LINK web_codec)

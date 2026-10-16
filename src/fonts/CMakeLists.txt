# fonts: sfnt/CFF/variable/color font parsing, WOFF/WOFF2, OpenType and AAT
# shaping, system font discovery, matching and fallback, glyph outlines.
cpp_html_add_module(fonts DEPENDS base unicode gfx codec)

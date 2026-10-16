# codec: inflate/deflate, PNG, JPEG, GIF, WebP, BMP/ICO decoders, brotli wrapper.
cpp_html_add_module(codec DEPENDS base gfx LINK brotlidec)

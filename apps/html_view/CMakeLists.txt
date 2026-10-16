# Native interactive window (docs/design/browser.md section 8): SDL2 window painted
# through cpp_canvas, which links SDL2 (pkg-config) publicly.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_view ${_sources})
target_link_libraries(html_view PRIVATE web_browser web_codec)
if(TARGET web_bindings)
  target_link_libraries(html_view PRIVATE web_bindings)
endif()

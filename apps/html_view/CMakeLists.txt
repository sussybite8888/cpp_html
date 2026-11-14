# Native interactive window (docs/design/browser.md section 8): SDL2 window painted
# through cpp_canvas, which links SDL2 (pkg-config) publicly.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_view ${_sources})
target_link_libraries(html_view PRIVATE web_browser web_codec)
if(TARGET web_bindings)
  target_link_libraries(html_view PRIVATE web_bindings)
endif()
# SDL's window and event loop must run on the main thread on macOS, so the main thread itself gets the engine's 64 MB stack
# (ARCHITECTURE.md section 2.4); other platforms run on a 64 MB thread (main.cpp).
if(APPLE)
  target_link_options(html_view PRIVATE "LINKER:-stack_size,0x4000000")
endif()

# Scripted checks that need no display: --smoke runs the window on an offscreen surface (the first loads one page for a frame,
# the second clicks, types, scrolls and navigates through built-in pages); the third drives the real SDL presenter on SDL's
# dummy video driver for a few frames.
if(CPP_HTML_BUILD_TESTS)
  set(_hello "${CMAKE_SOURCE_DIR}/tests/pages/basic/hello.html")
  add_test(NAME html_view_smoke_hello COMMAND html_view --smoke "${_hello}")
  add_test(NAME html_view_smoke COMMAND html_view --smoke)
  add_test(NAME html_view_sdl_dummy COMMAND html_view --sdl-dummy --exit-after-frames 3 "${_hello}")
  set_tests_properties(html_view_smoke_hello html_view_smoke html_view_sdl_dummy PROPERTIES LABELS "smoke" TIMEOUT 120)
  # The frame benchmark on a generated long page: the damage-tracked surface must equal a full repaint after the hovers,
  # scrolls, jump and resize, and the idle page must render no frame (no timing assertions).
  add_test(NAME html_view_bench COMMAND html_view --bench generated:long --bench-expect-idle)
  set_tests_properties(html_view_bench PROPERTIES LABELS "smoke" TIMEOUT 180)
endif()

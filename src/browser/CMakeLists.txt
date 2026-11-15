# browser: Page, Frame/BrowsingContext, Window, event loop integration,
# navigation and document loading, viewport, scrolling, input dispatch,
# focus/selection/editing, headless rendering, interactive window.
# browser_unit runs real pages, so with JavaScript on its test binary links the generated bindings.
set(_browser_test_link "")
if(CPP_HTML_ENABLE_JS)
  list(APPEND _browser_test_link web_bindings)
endif()
cpp_html_add_module(browser DEPENDS base dom html css style layout paint js webapi canvas2d svg loader fonts gfx codec
                    TEST_LINK ${_browser_test_link})
if(CPP_HTML_ENABLE_JS AND TARGET test_browser)
  target_compile_definitions(test_browser PRIVATE CPP_HTML_HAVE_BINDINGS=1)
endif()
# html_web (emscripten) has its own host, src/browser/web: html_view's SDL window, its presenters and the compositor that
# draws through them are native only (the damage tracker, interactive/damage.cpp, is shared).
if(EMSCRIPTEN)
  file(GLOB _native_window_sources "${CMAKE_CURRENT_SOURCE_DIR}/interactive/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/compositor/*.cpp")
  list(FILTER _native_window_sources EXCLUDE REGEX "/(damage|address_strip)\\.cpp$")
  set_source_files_properties(${_native_window_sources} PROPERTIES HEADER_FILE_ONLY ON)
endif()

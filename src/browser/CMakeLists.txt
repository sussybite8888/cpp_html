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

# browser: Page, Frame/BrowsingContext, Window, event loop integration,
# navigation and document loading, viewport, scrolling, input dispatch,
# focus/selection/editing, headless rendering, interactive window.
cpp_html_add_module(browser DEPENDS base dom html css style layout paint js webapi canvas2d svg loader fonts gfx codec)

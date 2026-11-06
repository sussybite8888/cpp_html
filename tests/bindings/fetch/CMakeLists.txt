# tests/bindings/fetch: the Fetch and XMLHttpRequest JS tests (WORKPLAN webapi-fetch-xhr). They need an HTTP server, so
# one CTest, bindings_fetch, runs run_tests.py: it starts tools/http_test_server.py (routes in
# tests/http_routes/webapi-fetch-xhr.py), then `html_render <server>/fx/page.html --script-test <file>` over every
# *.js here, so the page's origin is the server's. Without libcurl the whole test is skipped (exit 0).
if(NOT TARGET html_render)
  return()
endif()
add_test(NAME bindings_fetch
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py"
          --html-render $<TARGET_FILE:html_render> --source-dir "${CMAKE_SOURCE_DIR}"
          --curl=${CPP_HTML_ENABLE_CURL})
set_tests_properties(bindings_fetch PROPERTIES LABELS "bindings" TIMEOUT 600)

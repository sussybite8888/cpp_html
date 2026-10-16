# Test infrastructure: the in-tree unit-test framework (linked into every
# module's test_<module> binary by cpp_html_add_module) and the conformance
# runners for vendored suites.

add_library(web_testing STATIC framework/test.cpp framework/test_main.cpp)
target_include_directories(web_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(web_testing PUBLIC cpp_html_options web_base)

# Conformance runners. Each exits 0 unless --min-pass is given and unmet, and
# prints a one-line summary "<suite>: <pass>/<total> (<percent>%)". Packages
# raise the thresholds in these add_test lines as their implementation lands.
set(TEST_DATA "${CMAKE_SOURCE_DIR}/tests/data")

add_executable(html5lib_runner conformance/html5lib/html5lib_runner.cpp)
target_link_libraries(html5lib_runner PRIVATE web_html web_testing)
add_test(NAME html5lib_tokenizer COMMAND html5lib_runner tokenizer "${TEST_DATA}/html5lib-tests/tokenizer" --min-pass 0)
add_test(NAME html5lib_tree_construction COMMAND html5lib_runner tree "${TEST_DATA}/html5lib-tests/tree-construction" --min-pass 0)
set_tests_properties(html5lib_tokenizer html5lib_tree_construction PROPERTIES LABELS "conformance;html")

add_executable(css_parsing_runner conformance/css_parsing/css_parsing_runner.cpp)
target_link_libraries(css_parsing_runner PRIVATE web_css web_testing)
add_test(NAME css_parsing_tests COMMAND css_parsing_runner "${TEST_DATA}/css-parsing-tests" --min-pass 0)
set_tests_properties(css_parsing_tests PROPERTIES LABELS "conformance;css")

add_executable(url_runner conformance/url/url_runner.cpp)
target_link_libraries(url_runner PRIVATE web_url web_testing)
add_test(NAME url_tests COMMAND url_runner "${CMAKE_SOURCE_DIR}/third_party/whatwg" --min-pass 0)
set_tests_properties(url_tests PROPERTIES LABELS "conformance;url")

# Reference-page regression: renders tests/pages/**/*.html with html_render and
# compares against checked-in Chrome references when present.
if(CPP_HTML_BUILD_APPS AND NOT EMSCRIPTEN)
  add_test(NAME reference_pages
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/run_pages.py"
            --render "$<TARGET_FILE:html_render>" --compare "$<TARGET_FILE:html_compare>"
            --pages "${CMAKE_SOURCE_DIR}/tests/pages" --min-pass 0)
  set_tests_properties(reference_pages PROPERTIES LABELS "pages" TIMEOUT 1200)
endif()

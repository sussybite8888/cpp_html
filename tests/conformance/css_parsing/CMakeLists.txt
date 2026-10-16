# css-parsing-tests (tests/data/css-parsing-tests): CSS Syntax 3 tokenizer and
# parser, An+B and <color> suites. Floors live in threshold.txt, one line per
# suite plus "syntax", "color" and "overall"; css-cssom-conditional and
# css-color raise them.
add_executable(css_parsing_runner css_parsing_runner.cpp)
target_link_libraries(css_parsing_runner PRIVATE web_css web_testing)

add_test(NAME css_parsing_tests
  COMMAND css_parsing_runner "${TEST_DATA}/css-parsing-tests" --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(css_parsing_tests PROPERTIES LABELS "conformance;css" TIMEOUT 300)

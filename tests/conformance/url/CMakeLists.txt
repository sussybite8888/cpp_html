# WHATWG URL (urltestdata, setters_tests, toascii) and IDNA (IdnaTestV2) over
# third_party/whatwg. Floors live in threshold.txt, one line per suite
# ("urltestdata >= pct", "setters", "toascii", "idna"); url-idna raises them.
add_executable(url_runner url_runner.cpp)
target_link_libraries(url_runner PRIVATE web_url web_testing)

add_test(NAME url_tests
  COMMAND url_runner "${WHATWG_DATA}" --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(url_tests PROPERTIES LABELS "conformance;url" TIMEOUT 300)

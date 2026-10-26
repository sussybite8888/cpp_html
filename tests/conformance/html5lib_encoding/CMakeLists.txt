# html5lib-tests encoding sniffing (tests/data/html5lib-tests/encoding): the
# document's character encoding after parsing the test bytes (BOM, <meta>
# prescan, Chrome's detector approximation, "change the encoding" from a late
# <meta>). The floor is "encoding >= pct" in threshold.txt (html-parser).
add_executable(html5lib_encoding_runner encoding_runner.cpp)
target_link_libraries(html5lib_encoding_runner PRIVATE web_html web_testing)
add_test(NAME html5lib_encoding
  COMMAND html5lib_encoding_runner "${TEST_DATA}/html5lib-tests/encoding"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(html5lib_encoding PROPERTIES LABELS "conformance;html" TIMEOUT 300)

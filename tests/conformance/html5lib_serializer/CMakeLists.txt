# html5lib-tests serializer suite (tests/data/html5lib-tests/serializer) replayed against the DOM serializer.
# The floor lives in threshold.txt ("serializer >= pct"); html-serializer raises it to its achieved floor.
# optionaltags, whitespace and injectmeta tests are skipped by design (see html5lib_serializer_runner.cpp).
add_executable(html5lib_serializer_runner html5lib_serializer_runner.cpp)
target_link_libraries(html5lib_serializer_runner PRIVATE web_html web_testing)

add_test(NAME html5lib_serializer
  COMMAND html5lib_serializer_runner "${TEST_DATA}/html5lib-tests/serializer"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(html5lib_serializer PROPERTIES LABELS "conformance;html" TIMEOUT 300)

# UAX #14 (LineBreakTest.txt) and UAX #29 (GraphemeBreakTest, WordBreakTest, SentenceBreakTest) conformance.
# The full files are not vendored (line budget): tools/fetch_test_data.py downloads them into
# ${build}/testdata/unicode. Without them the runner falls back to the curated sample checked in under
# src/unicode/test/data/break, which always runs. Floors live in threshold.txt ("line_break", "grapheme", "word",
# "sentence").
add_executable(unicode_break_runner unicode_break_runner.cpp)
target_link_libraries(unicode_break_runner PRIVATE web_unicode web_testing)

add_test(NAME unicode_break
  COMMAND unicode_break_runner "${CMAKE_BINARY_DIR}/testdata/unicode"
          "${CMAKE_SOURCE_DIR}/src/unicode/test/data/break"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(unicode_break PROPERTIES LABELS "conformance;unicode" TIMEOUT 600)

# UAX #9 (BidiCharacterTest.txt, BidiTest.txt) and UAX #15 (NormalizationTest.txt) conformance.
# The full files are not vendored (line budget): tools/fetch_test_data.py downloads them into
# ${build}/testdata/unicode. Without them the runner falls back to the curated sample checked in under
# src/unicode/test/data/bidi_norm. Floors live in threshold.txt ("bidi_character", "bidi", "normalization").
add_executable(unicode_bidi_norm_runner unicode_bidi_norm_runner.cpp)
target_link_libraries(unicode_bidi_norm_runner PRIVATE web_unicode web_testing)

add_test(NAME unicode_bidi_norm
  COMMAND unicode_bidi_norm_runner "${CMAKE_BINARY_DIR}/testdata/unicode"
          "${CMAKE_SOURCE_DIR}/src/unicode/test/data/bidi_norm"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
set_tests_properties(unicode_bidi_norm PROPERTIES LABELS "conformance;unicode" TIMEOUT 600)

# html5lib-tests: tokenizer and tree construction (tests/data/html5lib-tests).
# Floors live in threshold.txt ("tokenizer >= pct", "tree >= pct"); the owning
# package (html-parser) raises them to its achieved floor, rounded down.
# The tree run compares the tests whose html5lib expectation differs from
# Chrome with the Chrome captures of tests/probes/html-parser/parser.chrome.json
# and adds the robustness sweep (--fuzz: truncations, mutations, streaming).
add_executable(html5lib_runner html5lib_runner.cpp)
target_link_libraries(html5lib_runner PRIVATE web_html web_testing)

add_test(NAME html5lib_tokenizer
  COMMAND html5lib_runner tokenizer "${TEST_DATA}/html5lib-tests/tokenizer"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt")
add_test(NAME html5lib_tree_construction
  COMMAND html5lib_runner tree "${TEST_DATA}/html5lib-tests/tree-construction"
          --min-pass-file "${CMAKE_CURRENT_SOURCE_DIR}/threshold.txt"
          --chrome-overrides "${CMAKE_SOURCE_DIR}/tests/probes/html-parser/parser.chrome.json" --fuzz)
set_tests_properties(html5lib_tokenizer html5lib_tree_construction PROPERTIES LABELS "conformance;html" TIMEOUT 600)

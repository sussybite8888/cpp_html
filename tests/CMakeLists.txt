# Test infrastructure: the in-tree unit-test framework (linked into every
# module's test_<module> binary by cpp_html_add_module), the conformance
# suites for vendored corpora, the JS binding tests and the reference pages.
#
# Everything registers itself, so packages add tests without editing this file:
#   * src/<module>/test/*.cpp                -> test_<module>, CTest <module>_unit
#   * tests/conformance/<suite>/CMakeLists.txt -> added below (html5lib and url are
#     here; css_parsing is added by w0-css; later suites by their owners)
#   * tests/bindings/<area>/*.js             -> CTest bindings_<area>
#   * tests/pages/<area>/                    -> run by CTest reference_pages

add_library(web_testing STATIC framework/test.cpp framework/test_main.cpp)
target_include_directories(web_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(web_testing PUBLIC cpp_html_options web_base)

# Vendored-corpus locations shared by the suite CMakeLists.
set(TEST_DATA "${CMAKE_SOURCE_DIR}/tests/data")
set(WHATWG_DATA "${CMAKE_SOURCE_DIR}/third_party/whatwg")

# Generator self-test: the CSS property registry must not give legacyAliasOf
# names a PropertyId (-webkit-flex-basis resolves to FlexBasis).
add_test(NAME gen_css_properties_selftest
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/gen/gen_css_properties.py"
          --source-dir "${CMAKE_SOURCE_DIR}" --out-dir "${CMAKE_BINARY_DIR}/gen_selftest" --self-test)
set_tests_properties(gen_css_properties_selftest PROPERTIES LABELS "gen")

# Conformance suites: every tests/conformance/*/CMakeLists.txt registers its own
# runner and CTest entries (thresholds come from the suite's threshold.txt).
file(GLOB _conformance_suites CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/conformance/*/CMakeLists.txt")
list(SORT _conformance_suites)
foreach(_suite_cmake ${_conformance_suites})
  get_filename_component(_suite_dir "${_suite_cmake}" DIRECTORY)
  add_subdirectory("${_suite_dir}")
endforeach()

# JS-level binding tests (html_render --script-test).
if(CPP_HTML_ENABLE_JS AND CPP_HTML_BUILD_APPS AND NOT EMSCRIPTEN
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/bindings/CMakeLists.txt")
  add_subdirectory(bindings)
endif()

# Reference-page regression: renders tests/pages/**/*.html with html_render and
# compares with the checked-in Chrome references (per-area threshold files).
if(CPP_HTML_BUILD_APPS AND NOT EMSCRIPTEN AND TARGET html_render AND TARGET html_compare)
  add_test(NAME reference_pages
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/run_pages.py"
            --render "$<TARGET_FILE:html_render>" --compare "$<TARGET_FILE:html_compare>"
            --pages "${CMAKE_SOURCE_DIR}/tests/pages")
  set_tests_properties(reference_pages PROPERTIES LABELS "pages" TIMEOUT 1200)
endif()

# Load-performance regression (tests/perf): synthetic pages rendered with html_render --perf-stats; the check reads
# the style engine's work counts (restyled elements per forced recalc, rule index builds per inserted sheet), never
# timings. tools/bench_load.py measures the same pages and recorded sites.
if(CPP_HTML_ENABLE_JS AND CPP_HTML_BUILD_APPS AND NOT EMSCRIPTEN AND TARGET html_render)
  add_test(NAME perf_load_counts
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/perf/check_counts.py" "$<TARGET_FILE:html_render>")
  set_tests_properties(perf_load_counts PROPERTIES LABELS "perf" TIMEOUT 300)
  # The incremental style work must give what a full restyle gives (tests/perf/restyle: mutations after the first
  # frame, every computed style and box compared with those after every sheet was disabled and enabled again).
  add_test(NAME restyle_equivalence
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/perf/restyle_equivalence.py" "$<TARGET_FILE:html_render>")
  set_tests_properties(restyle_equivalence PROPERTIES LABELS "perf" TIMEOUT 300)
endif()

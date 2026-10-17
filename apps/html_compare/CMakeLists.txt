# Layout-JSON and image comparison (ARCHITECTURE.md 14.4); needs only base JSON and the PNG codec.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_compare ${_sources})
target_link_libraries(html_compare PRIVATE web_codec web_base)
if(CPP_HTML_BUILD_TESTS)
  add_test(NAME html_compare_selftest COMMAND html_compare selftest)
  set_tests_properties(html_compare_selftest PROPERTIES LABELS "tools")
endif()

# Layout-JSON and image comparison (ARCHITECTURE.md 14.4); needs only base JSON and the PNG codec.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_compare ${_sources})
target_link_libraries(html_compare PRIVATE web_codec web_base)

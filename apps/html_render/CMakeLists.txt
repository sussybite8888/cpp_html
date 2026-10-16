# Headless CLI (ARCHITECTURE.md 14.3). Sources are globbed so an owner can add files next to main.cpp.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_render ${_sources})
target_link_libraries(html_render PRIVATE web_browser web_codec)
# The generated WebIDL bindings exist only with JS on and once src/bindings has landed.
if(TARGET web_bindings)
  target_link_libraries(html_render PRIVATE web_bindings)
endif()

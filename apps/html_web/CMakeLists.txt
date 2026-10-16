# Emscripten target: the engine runs in the browser and paints into a <canvas>
# through cpp_canvas's Canvas-2D passthrough backend (docs/design/browser.md section 8).
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_web ${_sources})
target_link_libraries(html_web PRIVATE web_browser)
if(TARGET web_bindings)
  target_link_libraries(html_web PRIVATE web_bindings)
endif()
target_link_options(html_web PRIVATE
  "-sWASM=1" "-sALLOW_MEMORY_GROWTH=1" "-sSTACK_SIZE=4MB"
  "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap']"
  "-sEXPORTED_FUNCTIONS=['_main','_cpp_html_load_html']"
  "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
# Fonts the page can use are preloaded into the virtual file system under /fonts.
set(CPP_HTML_WEB_FONTS_DIR "" CACHE PATH "Directory of font files preloaded under /fonts in html_web")
if(CPP_HTML_WEB_FONTS_DIR AND IS_DIRECTORY "${CPP_HTML_WEB_FONTS_DIR}")
  target_link_options(html_web PRIVATE "--preload-file" "${CPP_HTML_WEB_FONTS_DIR}@/fonts")
endif()
set_target_properties(html_web PROPERTIES SUFFIX ".html")

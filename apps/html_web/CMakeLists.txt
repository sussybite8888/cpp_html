# Emscripten target: the engine runs in the browser and paints into a <canvas>
# through cpp_canvas's Canvas-2D passthrough backend.
add_executable(html_web main.cpp)
target_link_libraries(html_web PRIVATE web_browser)
target_link_options(html_web PRIVATE
  "-sWASM=1" "-sALLOW_MEMORY_GROWTH=1" "-sSTACK_SIZE=4MB"
  "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap']"
  "-sEXPORTED_FUNCTIONS=['_main','_cpp_html_load_html']"
  "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
set_target_properties(html_web PROPERTIES SUFFIX ".html")

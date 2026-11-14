# CMake glue for vendored third-party code and the read-only cpp_canvas
# checkout. Vendored sources are never modified; everything here compiles
# them into this build tree.

set(TP "${CMAKE_SOURCE_DIR}/third_party")

# --- cpp_canvas --------------------------------------------------------------
# The library target comes from cpp_canvas's own CMakeLists.txt, so a newer
# upstream that adds or renames sources builds without changes here. Only the
# library is built: no demo, no upstream tests.
set(CPP_CANVAS_BUILD_DEMO OFF)
set(CPP_CANVAS_BUILD_TESTS OFF)
add_subdirectory("${CPP_CANVAS_DIR}" "${CMAKE_BINARY_DIR}/cpp_canvas")
# Upstream compiles its own tree without -Wall; silence its warnings here.
target_compile_options(cpp_canvas PRIVATE -w)
target_compile_features(cpp_canvas PUBLIC cxx_std_17)

# --- QuickJS-ng --------------------------------------------------------------
if(CPP_HTML_ENABLE_JS)
  add_library(quickjs STATIC
    "${TP}/quickjs/quickjs.c"
    "${TP}/quickjs/libregexp.c"
    "${TP}/quickjs/libunicode.c"
    "${TP}/quickjs/dtoa.c")
  target_include_directories(quickjs PUBLIC "${TP}/quickjs")
  target_compile_definitions(quickjs PRIVATE _GNU_SOURCE)
  set_target_properties(quickjs PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
  target_compile_options(quickjs PRIVATE -w -funsigned-char)
  if(NOT EMSCRIPTEN AND NOT WIN32)
    target_link_libraries(quickjs PUBLIC m)
  endif()
endif()

# --- brotli decoder ----------------------------------------------------------
file(GLOB _brotli_common "${TP}/brotli/c/common/*.c")
file(GLOB _brotli_dec "${TP}/brotli/c/dec/*.c")
add_library(brotlidec STATIC ${_brotli_common} ${_brotli_dec})
target_include_directories(brotlidec PUBLIC "${TP}/brotli/c/include")
target_compile_options(brotlidec PRIVATE -w)

# CMake glue for vendored third-party code and the read-only cpp_canvas
# checkout. Vendored sources are never modified; everything here compiles
# them into this build tree.

set(TP "${CMAKE_SOURCE_DIR}/third_party")

# --- cpp_canvas --------------------------------------------------------------
# canvas.cpp/font.cpp/svg.cpp/window.cpp from the user's checkout (not main.cpp).
add_library(cpp_canvas STATIC
  "${CPP_CANVAS_DIR}/canvas.cpp"
  "${CPP_CANVAS_DIR}/font.cpp"
  "${CPP_CANVAS_DIR}/svg.cpp"
  "${CPP_CANVAS_DIR}/window.cpp")
target_include_directories(cpp_canvas PUBLIC "${CPP_CANVAS_DIR}")
target_compile_features(cpp_canvas PUBLIC cxx_std_17)
# Upstream compiles its own tree without -Wall; silence its warnings here.
target_compile_options(cpp_canvas PRIVATE -w)
if(NOT EMSCRIPTEN)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
  target_link_libraries(cpp_canvas PUBLIC PkgConfig::SDL2)
endif()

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

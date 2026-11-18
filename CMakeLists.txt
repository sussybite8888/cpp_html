cmake_minimum_required(VERSION 3.20)
project(cpp_html LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# cpp_html: a from-scratch HTML5 rendering engine that paints through the
# cpp_canvas Canvas-2D-style library. See ARCHITECTURE.md for the design and
# WORKPLAN.md for the implementation packages.
#
# Layout of this build:
#   third_party/      vendored QuickJS-ng, brotli (glue in third_party/cmake)
#   cmake/            module helper + build-time code generators
#   src/<module>/     one static library per module (sources are globbed)
#   apps/             html_render, html_compare, html_web (emscripten)
#   tests/            unit-test framework, conformance runners, reference pages
# ---------------------------------------------------------------------------

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# The machine this is developed on has little RAM and disk and several
# agents build at once: never emit debug info by default.
option(CPP_HTML_DEBUG_INFO "Emit debug info (-g)" OFF)
if(NOT CPP_HTML_DEBUG_INFO)
  foreach(lang C CXX)
    foreach(cfg "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
      string(REGEX REPLACE "-g[0-9]?( |$)" "" CMAKE_${lang}_FLAGS${cfg} "${CMAKE_${lang}_FLAGS${cfg}}")
    endforeach()
    set(CMAKE_${lang}_FLAGS "${CMAKE_${lang}_FLAGS} -g0")
  endforeach()
endif()

option(CPP_HTML_ENABLE_JS "Build the QuickJS JavaScript engine and DOM bindings" ON)
option(CPP_HTML_BUILD_TESTS "Build unit tests and conformance runners" ON)
option(CPP_HTML_BUILD_APPS "Build html_render / html_compare" ON)
option(CPP_HTML_WARNINGS_AS_ERRORS "Treat selected warnings as errors" OFF)

# libcurl: default ON when found. On emscripten (html_web) curl and mbedTLS are fetched and built for wasm
# (cmake/WebDependencies.cmake) and reach the network through Emscripten's socket proxy.
if(EMSCRIPTEN)
  set(_curl_default ON)
else()
  find_package(CURL QUIET)
  if(CURL_FOUND)
    set(_curl_default ON)
  else()
    set(_curl_default OFF)
  endif()
endif()
option(CPP_HTML_ENABLE_CURL "Enable http(s) loading through system libcurl" ${_curl_default})
# html_web's single-threaded build (html_web_st, docs/design/browser.md section 8.1): apps/html_web configures this
# source tree once more in <build>/st with this option, which drops -pthread everywhere.
if(EMSCRIPTEN)
  option(CPP_HTML_WEB_SINGLE_THREAD "Build html_web without threads (html_web_st; set by its sub-build of apps/html_web)" OFF)
endif()
if(CPP_HTML_ENABLE_CURL AND EMSCRIPTEN)
  include(WebDependencies)
elseif(CPP_HTML_ENABLE_CURL AND NOT CURL_FOUND)
  find_package(CURL REQUIRED)
endif()

# cpp_canvas is the git submodule third_party/cpp_canvas, which tracks the
# upstream main branch; tools/update_canvas.py moves it to the newest upstream
# commit and runs the checks. Nothing is ever written there; its sources are
# compiled into this build tree. -DCPP_CANVAS_DIR=<path> builds against another
# checkout instead.
set(CPP_CANVAS_SUBMODULE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cpp_canvas")
set(CPP_CANVAS_DIR "${CPP_CANVAS_SUBMODULE}" CACHE PATH "Path to the cpp_canvas sources")
get_filename_component(CPP_CANVAS_DIR "${CPP_CANVAS_DIR}" ABSOLUTE)
if(NOT EXISTS "${CPP_CANVAS_DIR}/canvas.h" AND CPP_CANVAS_DIR STREQUAL CPP_CANVAS_SUBMODULE)
  # A fresh clone or worktree: check out the commit this tree pins.
  find_package(Git QUIET)
  if(GIT_FOUND)
    message(STATUS "cpp_canvas: git submodule update --init third_party/cpp_canvas")
    execute_process(COMMAND "${GIT_EXECUTABLE}" submodule update --init third_party/cpp_canvas
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
endif()
if(NOT EXISTS "${CPP_CANVAS_DIR}/canvas.h")
  message(FATAL_ERROR "cpp_canvas not found at ${CPP_CANVAS_DIR}: run git submodule update --init third_party/cpp_canvas (or set -DCPP_CANVAS_DIR=...)")
endif()

find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)

# Generated sources live in the build tree, never in the source tree.
set(CPP_HTML_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${CPP_HTML_GENERATED_DIR}")

# Global compile options shared by every module.
add_library(cpp_html_options INTERFACE)
target_compile_features(cpp_html_options INTERFACE cxx_std_20)
target_include_directories(cpp_html_options INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CPP_HTML_GENERATED_DIR}")
target_compile_options(cpp_html_options INTERFACE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Werror=return-type -Werror=switch>)
if(CPP_HTML_WARNINGS_AS_ERRORS)
  target_compile_options(cpp_html_options INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Werror>)
endif()
# Apple's linker: drop unreferenced functions and data from every executable
# (the static module libraries are large and most binaries use a slice).
if(APPLE)
  target_link_options(cpp_html_options INTERFACE "LINKER:-dead_strip")
endif()
target_compile_definitions(cpp_html_options INTERFACE
  $<$<BOOL:${CPP_HTML_ENABLE_JS}>:CPP_HTML_ENABLE_JS=1>
  $<$<BOOL:${CPP_HTML_ENABLE_CURL}>:CPP_HTML_ENABLE_CURL=1>
  CPP_HTML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(EMSCRIPTEN)
  target_compile_definitions(cpp_html_options INTERFACE CPP_HTML_WEB=1)
endif()

# html_web (docs/design/browser.md section 8): every object of the wasm module is built for shared memory (pthreads: the
# network threads and the worker pool) and native wasm exceptions (the engine catches a few of its own), at -O2 without
# LTO. Directory scope, so cpp_canvas, QuickJS and brotli get the same flags. html_web_st's objects have no -pthread.
if(EMSCRIPTEN)
  if(CPP_HTML_WEB_SINGLE_THREAD)
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions)
  else()
    add_compile_options(-pthread -fwasm-exceptions)
    add_link_options(-pthread -fwasm-exceptions)
  endif()
  foreach(lang C CXX)
    string(REPLACE "-O3" "-O2" CMAKE_${lang}_FLAGS_RELEASE "${CMAKE_${lang}_FLAGS_RELEASE}")
  endforeach()
endif()

# enable_testing() must run BEFORE the module loop: cpp_html_add_module calls
# add_test, and tests added before enable_testing() in the same directory tree
# are not registered (every <module>_unit would silently not exist).
# On emscripten the browser test of html_web (tools/web/test_web.mjs) is registered even without the unit tests.
if(CPP_HTML_BUILD_TESTS OR EMSCRIPTEN)
  enable_testing()
endif()

include(CppHtmlModule)
include(Generators)

add_subdirectory(third_party/cmake)

# Modules, lowest layer first (html depends on css). Each directory's
# CMakeLists.txt is a one-liner naming its dependencies; sources are globbed so
# packages add files freely, and a module without sources gets an empty TU.
set(CPP_HTML_MODULES
  base unicode encoding url gfx codec fonts loader
  dom css html style layout paint
  js webapi canvas2d svg browser)
foreach(mod ${CPP_HTML_MODULES})
  add_subdirectory(src/${mod})
endforeach()

# src/bindings (generated + hand-written QuickJS bindings) exists once
# w0-js-bindings has merged; before that the tree builds without it.
if(CPP_HTML_ENABLE_JS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/bindings/CMakeLists.txt")
  add_subdirectory(src/bindings)
endif()

# Apps before tests: tests/CMakeLists.txt checks `if(TARGET html_render)`.
if(CPP_HTML_BUILD_APPS)
  add_subdirectory(apps)
endif()

if(CPP_HTML_BUILD_TESTS)
  add_subdirectory(tests)
endif()

# Line-count guard: `cmake --build build --target loc` prints the engine,
# vendored and generated line counts against the 1,000,000 budget and exits
# non-zero when the budget is exceeded (see tools/loc.py, ARCHITECTURE.md 18).
add_custom_target(loc
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/loc.py"
          --root "${CMAKE_CURRENT_SOURCE_DIR}" --generated "${CPP_HTML_GENERATED_DIR}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  USES_TERMINAL)

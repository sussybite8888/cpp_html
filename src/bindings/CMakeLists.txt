# bindings: the code generated from WebIDL by tools/gen/gen_bindings.py plus
# hand-written custom bindings (custom/<module>/, owners in WORKPLAN §1.3).
# Only built with CPP_HTML_ENABLE_JS (the top-level CMakeLists.txt adds this
# directory only then); nothing depends on it except executables and JS
# tests, which call web::bindings::initialize() once (ARCHITECTURE.md §2.2).
#
# The generated file names depend on the manifests, so they are listed at
# configure time: gen_bindings.py --emit-source-list writes sources.cmake
# (setting CPP_HTML_BINDINGS_GENERATED_SOURCES, paths relative to the
# generated root) and every manifest and IDL file is a configure dependency,
# so adding or editing one re-runs configure. File contents are generated at
# build time (docs/design/js.md §6).

set(_bindings_gen_dir "${CPP_HTML_GENERATED_DIR}/generated/bindings")
file(GLOB _bindings_idl CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/webref/idl/*.idl")
file(GLOB _bindings_manifests CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/*/manifests/*.json")
file(GLOB _bindings_py CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen/webidl/*.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${_bindings_idl} ${_bindings_manifests} ${_bindings_py} "${CMAKE_SOURCE_DIR}/tools/gen/gen_bindings.py")

execute_process(
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/gen/gen_bindings.py"
          --source-dir "${CMAKE_SOURCE_DIR}" --out-dir "${CPP_HTML_GENERATED_DIR}/generated"
          --emit-source-list "${_bindings_gen_dir}/sources.cmake"
  RESULT_VARIABLE _bindings_rc
  ERROR_VARIABLE _bindings_err)
if(NOT _bindings_rc EQUAL 0)
  message(FATAL_ERROR "gen_bindings.py --emit-source-list failed:\n${_bindings_err}")
endif()
set(CPP_HTML_BINDINGS_GENERATED_SOURCES "")
include("${_bindings_gen_dir}/sources.cmake")

cpp_html_add_generator(gen_bindings gen_bindings.py
  INPUTS ${_bindings_idl} ${_bindings_manifests} ${_bindings_py}
  OUTPUTS bindings/registry.h bindings/registry.cpp bindings/wrapper_types.h bindings/unclaimed.txt
          ${CPP_HTML_BINDINGS_GENERATED_SOURCES})

set(_bindings_sources "${CPP_HTML_GENERATED_DIR}/generated/bindings/registry.cpp")
foreach(_f ${CPP_HTML_BINDINGS_GENERATED_SOURCES})
  if(_f MATCHES "\\.cpp$")
    list(APPEND _bindings_sources "${CPP_HTML_GENERATED_DIR}/generated/${_f}")
  endif()
endforeach()

cpp_html_add_module(bindings
  DEPENDS base unicode encoding url gfx codec fonts loader dom css html style layout paint js webapi canvas2d svg
          browser
  LINK "$<LINK_ONLY:quickjs>"  # quickjs.h comes from web_js's -idirafter (src/js/CMakeLists.txt)
  EXTRA_SOURCES ${_bindings_sources})
add_dependencies(web_bindings gen_bindings)

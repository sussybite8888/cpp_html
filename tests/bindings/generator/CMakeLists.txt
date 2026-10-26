# tests/bindings/generator: the generator test set (WORKPLAN bindings-generator). gen_bindings.py turns
# idl/*.idl and manifests/*.json into bindings under ${build}/.../gen/generated/bindings_test/, which compile
# (with -Werror: the generated code must be warning-free) with the C++ classes of test_classes.h into
# bindings_generator_test. CTest bindings_generator runs the IDL parser fuzz sweep and then every
# js/*.js file through the testharness.js subset (tests/bindings/harness.js).

set(_gentest_out "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(_gentest_gen "${_gentest_out}/generated")
set(_gentest_script "${CMAKE_SOURCE_DIR}/tools/gen/gen_bindings.py")
file(GLOB _gentest_idl CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/idl/*.idl")
file(GLOB _gentest_manifests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/manifests/*.json")
file(GLOB _gentest_py CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen/webidl/*.py")
set(_gentest_args --source-dir "${CMAKE_SOURCE_DIR}" --idl-dir tests/bindings/generator/idl
                  --manifests "tests/bindings/generator/manifests/*.json" --subdir bindings_test)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_gentest_idl} ${_gentest_manifests} ${_gentest_script})

execute_process(
  COMMAND ${Python3_EXECUTABLE} -I "${_gentest_script}" ${_gentest_args}
          --emit-source-list "${_gentest_out}/sources.cmake"
  RESULT_VARIABLE _gentest_rc ERROR_VARIABLE _gentest_err)
if(NOT _gentest_rc EQUAL 0)
  message(FATAL_ERROR "gen_bindings.py --emit-source-list (generator test set) failed:\n${_gentest_err}")
endif()
set(CPP_HTML_BINDINGS_GENERATED_SOURCES "")
include("${_gentest_out}/sources.cmake")

set(_gentest_outputs "${_gentest_gen}/bindings_test/registry.h" "${_gentest_gen}/bindings_test/registry.cpp"
                     "${_gentest_gen}/bindings_test/wrapper_types.h" "${_gentest_gen}/bindings_test/unclaimed.txt")
set(_gentest_sources "${_gentest_gen}/bindings_test/registry.cpp")
foreach(_f ${CPP_HTML_BINDINGS_GENERATED_SOURCES})
  list(APPEND _gentest_outputs "${_gentest_gen}/${_f}")
  if(_f MATCHES "\\.cpp$")
    list(APPEND _gentest_sources "${_gentest_gen}/${_f}")
  endif()
endforeach()
add_custom_command(
  OUTPUT ${_gentest_outputs}
  COMMAND ${Python3_EXECUTABLE} -I "${_gentest_script}" ${_gentest_args} --out-dir "${_gentest_gen}"
  DEPENDS "${_gentest_script}" ${_gentest_py} ${_gentest_idl} ${_gentest_manifests}
  COMMENT "Generating the bindings generator test set"
  VERBATIM)
set_source_files_properties(${_gentest_sources} PROPERTIES GENERATED TRUE)

add_executable(bindings_generator_test runner.cpp test_classes.cpp custom.cpp
               "${CMAKE_SOURCE_DIR}/src/bindings/support/support.cpp" ${_gentest_sources})
target_include_directories(bindings_generator_test BEFORE PRIVATE "${_gentest_out}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(bindings_generator_test PRIVATE web_js "$<LINK_ONLY:quickjs>")
target_compile_options(bindings_generator_test PRIVATE -Werror)
add_dependencies(bindings_generator_test cpp_html_generated)

add_test(NAME bindings_generator
  COMMAND ${CMAKE_COMMAND} -DPYTHON=${Python3_EXECUTABLE} -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
          -DRUNNER=$<TARGET_FILE:bindings_generator_test> -P "${CMAKE_CURRENT_SOURCE_DIR}/run.cmake")
set_tests_properties(bindings_generator PROPERTIES LABELS "bindings" TIMEOUT 600)

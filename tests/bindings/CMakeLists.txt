# JS-level binding tests (docs/design/js.md section 10). Added by tests/CMakeLists.txt
# when JS and the apps are enabled.
#
# Every immediate subdirectory of tests/bindings that contains *.js files gets one
# CTest, bindings_<dir>, running `html_render --script-test <file>` over each file
# (cmake/RunScriptTests.cmake; the files are found when the test runs). A directory
# whose files print zero tests fails. A subdirectory with its own CMakeLists.txt is
# added with add_subdirectory instead and registers its own tests (for example
# smoke/, whose fail.js and empty.js must fail).
#
# tests/bindings/harness.js (testharness.js subset) is injected by html_render itself.

if(NOT TARGET html_render)
  return()
endif()

file(GLOB _entries CONFIGURE_DEPENDS LIST_DIRECTORIES true RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
     "${CMAKE_CURRENT_SOURCE_DIR}/*")
list(SORT _entries)
foreach(_dir ${_entries})
  if(NOT IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}")
    continue()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/CMakeLists.txt")
    add_subdirectory("${_dir}")
    continue()
  endif()
  file(GLOB_RECURSE _js CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.js")
  if(NOT _js)
    continue()
  endif()
  add_test(NAME bindings_${_dir}
    COMMAND ${CMAKE_COMMAND} -DHTML_RENDER=$<TARGET_FILE:html_render>
            -DTEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}/${_dir}
            -P "${CMAKE_SOURCE_DIR}/cmake/RunScriptTests.cmake")
  set_tests_properties(bindings_${_dir} PROPERTIES LABELS "bindings" TIMEOUT 600)
endforeach()

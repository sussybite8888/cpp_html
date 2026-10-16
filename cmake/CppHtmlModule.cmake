# cpp_html_add_module(<name> [DEPENDS <module>...] [LINK <target>...] [NO_TESTS])
#
# Defines the static library `web_<name>` from every .cpp/.c under
# src/<name>/ except src/<name>/test/. Sources are globbed with
# CONFIGURE_DEPENDS so a package may add files inside the directories it owns
# without editing any CMake file. Headers are included as "<name>/file.h"
# (the include root is src/) and generated headers as "generated/...".
#
# Unit tests: every src/<name>/test/*.cpp is compiled into `test_<name>`
# (linked against the test framework) and registered with CTest, unless
# NO_TESTS is given or tests are disabled.
#
# Module dependencies are expressed as DEPENDS <other module>; link order and
# include paths follow. Every module depends on the generated sources target
# so build-time generators run first.

function(cpp_html_add_module name)
  cmake_parse_arguments(ARG "NO_TESTS" "" "DEPENDS;LINK;TEST_LINK" ${ARGN})

  set(src_dir "${CMAKE_CURRENT_SOURCE_DIR}")
  file(GLOB_RECURSE sources CONFIGURE_DEPENDS
    "${src_dir}/*.cpp" "${src_dir}/*.c" "${src_dir}/*.cc")
  list(FILTER sources EXCLUDE REGEX "/test/")
  file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${src_dir}/*.h")
  list(FILTER headers EXCLUDE REGEX "/test/")

  set(target web_${name})
  add_library(${target} STATIC ${sources} ${headers})
  target_link_libraries(${target} PUBLIC cpp_html_options)
  foreach(dep ${ARG_DEPENDS})
    target_link_libraries(${target} PUBLIC web_${dep})
  endforeach()
  if(ARG_LINK)
    target_link_libraries(${target} PUBLIC ${ARG_LINK})
  endif()
  add_dependencies(${target} cpp_html_generated)
  set_target_properties(${target} PROPERTIES FOLDER "modules")

  if(CPP_HTML_BUILD_TESTS AND NOT ARG_NO_TESTS)
    file(GLOB_RECURSE test_sources CONFIGURE_DEPENDS "${src_dir}/test/*.cpp")
    if(test_sources)
      add_executable(test_${name} ${test_sources})
      target_link_libraries(test_${name} PRIVATE ${target} web_testing ${ARG_TEST_LINK})
      add_test(NAME ${name}_unit COMMAND test_${name})
      set_tests_properties(${name}_unit PROPERTIES LABELS "unit;${name}" TIMEOUT 300)
    endif()
  endif()
endfunction()

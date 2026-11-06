# cmake -DHTML_RENDER=<exe> -DTEST_DIR=<dir> [-DEXTRA_ARGS=a;b] -P RunScriptTests.cmake
#
# Runs `html_render --script-test <file>` over every *.js below TEST_DIR (found at
# test time, so a new file needs no reconfigure; files in a subdirectory that has its
# own CMakeLists.txt belong to that subdirectory's own tests and are skipped).
# Fails when any file exits non-zero, when a file prints no PASS line (zero tests
# ran), or when the directory has no test files at all. Per-file output is echoed.

if(NOT HTML_RENDER OR NOT TEST_DIR)
  message(FATAL_ERROR "usage: cmake -DHTML_RENDER=<exe> -DTEST_DIR=<dir> -P RunScriptTests.cmake")
endif()

file(GLOB_RECURSE _files "${TEST_DIR}/*.js")
list(SORT _files)
set(_selected "")
foreach(_f ${_files})
  get_filename_component(_d "${_f}" DIRECTORY)
  set(_owned FALSE)
  # A prefix test by string(FIND), not a regex: a checkout path may contain + ( ) [ ] and other regex metacharacters.
  string(FIND "${_d}/" "${TEST_DIR}/" _prefix)
  while(NOT "${_d}" STREQUAL "${TEST_DIR}" AND _prefix EQUAL 0)
    if(EXISTS "${_d}/CMakeLists.txt")
      set(_owned TRUE)
      break()
    endif()
    get_filename_component(_d "${_d}" DIRECTORY)
    string(FIND "${_d}/" "${TEST_DIR}/" _prefix)
  endwhile()
  if(NOT _owned)
    list(APPEND _selected "${_f}")
  endif()
endforeach()

if(NOT _selected)
  message(FATAL_ERROR "no *.js test files under ${TEST_DIR}")
endif()

set(_failed "")
foreach(_f ${_selected})
  execute_process(COMMAND "${HTML_RENDER}" --script-test "${_f}" ${EXTRA_ARGS}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err TIMEOUT 120)
  message("=== ${_f} (exit ${_rc})\n${_out}${_err}")
  if(NOT _rc EQUAL 0)
    list(APPEND _failed "${_f}: exit ${_rc}")
  elseif(NOT _out MATCHES "PASS")
    list(APPEND _failed "${_f}: printed no PASS line (zero tests ran)")
  endif()
endforeach()

if(_failed)
  list(JOIN _failed "\n  " _msg)
  message(FATAL_ERROR "script tests failed:\n  ${_msg}")
endif()
list(LENGTH _selected _n)
message("${_n} script test file(s) passed")

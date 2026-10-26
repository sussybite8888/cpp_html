# cmake -DPYTHON=<python3> -DSOURCE_DIR=<repo> -DRUNNER=<bindings_generator_test> -P run.cmake
# CTest bindings_generator: the IDL parser robustness sweep, then the JS tests of js/.
set(_dir "${SOURCE_DIR}/tests/bindings/generator")
execute_process(COMMAND "${PYTHON}" -I "${_dir}/parser_fuzz.py" --source-dir "${SOURCE_DIR}"
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err TIMEOUT 300)
message("${_out}${_err}")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "parser_fuzz.py failed (exit ${_rc})")
endif()
execute_process(COMMAND "${RUNNER}" "${SOURCE_DIR}/tests/bindings/harness.js" "${_dir}/js"
  RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err TIMEOUT 300)
message("${_out}${_err}")
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "bindings_generator_test failed (exit ${_rc})")
endif()

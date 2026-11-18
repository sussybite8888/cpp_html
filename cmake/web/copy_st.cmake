# Copies html_web_st.{js,wasm} from its sub-build (apps/html_web/CMakeLists.txt) next to html_web's: cmake -P with
#   ST   the sub-build's apps/html_web (html_web_st.{js,wasm,data})
#   APP  html_web's directory (html_web.{html,js,wasm,data})
# The page loads html_web.data for both builds (shell.html's locateFile), so the sub-build's package must be the same
# file: both link the same --preload-file options and file_packager orders the files by their path in the package.
file(SHA256 "${ST}/html_web_st.data" _st_data)
file(SHA256 "${APP}/html_web.data" _data)
if(NOT _st_data STREQUAL _data)
  message(FATAL_ERROR "html_web_st: ${ST}/html_web_st.data differs from ${APP}/html_web.data, which the page loads for both "
                      "builds: they must preload the same files (fonts, CA bundle). Build both from one configuration.")
endif()
foreach(_f html_web_st.js html_web_st.wasm)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${ST}/${_f}" "${APP}/${_f}" RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "html_web_st: could not copy ${_f}")
  endif()
endforeach()

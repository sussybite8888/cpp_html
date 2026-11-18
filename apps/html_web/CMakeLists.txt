# html_web: the browser compiled to WebAssembly (docs/design/browser.md section 8). The engine runs on the page's main
# thread and paints into its <canvas> through cpp_canvas's browser backend; libcurl and mbedTLS (cmake/WebDependencies.cmake)
# reach the network through Emscripten's WebSocket-to-POSIX socket proxy. tools/web/server.mjs serves it with the headers
# SharedArrayBuffer needs and is that proxy (in Node); tools/web/test_web.mjs tests it in headless Chrome. html_web_dist
# writes <build>/dist, a folder to copy to a server and run with `node server.mjs`.
#
# html_web_st is the same engine without threads, for pages that are not cross-origin isolated (no SharedArrayBuffer:
# plain HTTP from another machine); shell.html picks it there. Every object differs (no -pthread), so it is a second
# configuration of this source tree in <build>/st (CPP_HTML_WEB_SINGLE_THREAD=ON, an ExternalProject below), whose
# html_web_st.{js,wasm} are copied next to html_web's; it preloads the same files, so its package is html_web.data.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_web ${_sources})
target_link_libraries(html_web PRIVATE web_browser)
if(TARGET web_bindings)
  target_link_libraries(html_web PRIVATE web_bindings)
endif()

if(CPP_HTML_WEB_SINGLE_THREAD)
  # html_web_st: no threads, no socket proxy client. The network (src/loader/http/network_thread_web_st.cpp) runs libcurl
  # non-blocking on the main thread over the relay of tools/web/server.mjs, through shims of connect, send, recv, poll and
  # getsockopt (--wrap); Emscripten's socket emulation only provides the descriptors. Plain ArrayBuffer memory growth, so
  # browsers without resizable buffers run it too.
  target_link_options(html_web PRIVATE
    "-sALLOW_MEMORY_GROWTH=1" "-sINITIAL_MEMORY=256MB" "-sMAXIMUM_MEMORY=2GB" "-sSTACK_SIZE=64MB"
    "-Wl,--wrap=connect" "-Wl,--wrap=send" "-Wl,--wrap=recv" "-Wl,--wrap=poll" "-Wl,--wrap=getsockopt"
    "-sENVIRONMENT=web"
    "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','UTF8ToString','stringToNewUTF8']"
    "-sEXPORTED_FUNCTIONS=['_main','_malloc','_free']")
  set(_link_depends "")
else()
# Threads: 9 network threads (src/loader/http/network_thread_web.cpp: the network thread and 8 transfer threads) and up to
# 4 worker-pool threads (src/base/worker_pool.cpp) are Web Workers started with the module, so none has to wait for the
# main thread to return to the browser before it runs. The engine's main-thread stack matches its native 64 MB thread.
# The socket shims of the network thread replace poll, recv, fcntl, getsockname and getpeername for proxied sockets (--wrap).
target_link_options(html_web PRIVATE
  "-sALLOW_MEMORY_GROWTH=1" "-sGROWABLE_ARRAYBUFFERS=1" "-sINITIAL_MEMORY=256MB" "-sMAXIMUM_MEMORY=2GB"
  "-sSTACK_SIZE=64MB" "-sDEFAULT_PTHREAD_STACK_SIZE=2MB" "-sPTHREAD_POOL_SIZE=14"
  # src/browser/web/web_bridge.cpp wraps the WebSocket calls of Emscripten's bridge client, whose WebSocket then lives
  # on a 14th thread of its own instead of the main thread.
  "-Wl,--wrap=emscripten_websocket_new" "-Wl,--wrap=emscripten_websocket_set_onmessage_callback_on_thread"
  "-Wl,--wrap=emscripten_websocket_send_binary"
  "-sPROXY_POSIX_SOCKETS=1" "-lwebsocket.js"
  "-Wl,--wrap=poll" "-Wl,--wrap=recv" "-Wl,--wrap=fcntl" "-Wl,--wrap=getsockname" "-Wl,--wrap=getpeername"
  "-sENVIRONMENT=web,worker"
  "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','UTF8ToString','stringToNewUTF8']"
  "-sEXPORTED_FUNCTIONS=['_main','_malloc','_free']"
  "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
set(_link_depends "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
endif()

# TLS trust: a PEM bundle of CA certificates, preloaded as /etc/ssl/cert.pem (curl's CAINFO).
set(CPP_HTML_WEB_CA_BUNDLE "/etc/ssl/cert.pem" CACHE FILEPATH "PEM bundle of the CA certificates html_web trusts for https")
if(EXISTS "${CPP_HTML_WEB_CA_BUNDLE}")
  target_link_options(html_web PRIVATE "SHELL:--preload-file \"${CPP_HTML_WEB_CA_BUNDLE}@/etc/ssl/cert.pem\"")
  list(APPEND _link_depends "${CPP_HTML_WEB_CA_BUNDLE}")
else()
  message(WARNING "html_web: no CA bundle at ${CPP_HTML_WEB_CA_BUNDLE}: https will fail (set CPP_HTML_WEB_CA_BUNDLE)")
endif()

# Fonts (cmake/WebFonts.cmake): CPP_HTML_WEB_FONTS=system preloads the build machine's own font files (never to be
# redistributed), =open fetched openly licensed ones (the set html_web_dist requires). A directory given as
# CPP_HTML_WEB_FONTS_DIR is preloaded under /fonts as well.
include("${CMAKE_SOURCE_DIR}/cmake/WebFonts.cmake")
foreach(_preload ${CPP_HTML_WEB_FONT_PRELOADS})
  target_link_options(html_web PRIVATE "${_preload}")
endforeach()
list(APPEND _link_depends ${CPP_HTML_WEB_FONT_DEPENDS})
set(CPP_HTML_WEB_FONTS_DIR "" CACHE PATH "Directory of font files preloaded under /fonts in html_web")
if(CPP_HTML_WEB_FONTS_DIR AND IS_DIRECTORY "${CPP_HTML_WEB_FONTS_DIR}")
  if(CPP_HTML_WEB_FONTS STREQUAL "open")
    message(FATAL_ERROR "CPP_HTML_WEB_FONTS_DIR and CPP_HTML_WEB_FONTS=open both preload /fonts; put the files beside the open set instead")
  endif()
  target_link_options(html_web PRIVATE "SHELL:--preload-file \"${CPP_HTML_WEB_FONTS_DIR}@/fonts\"")
endif()
if(CPP_HTML_WEB_SINGLE_THREAD)
  # html_web_st.{js,wasm,data}; the outer build copies the first two (the data is html_web.data's twin) and stops here.
  set_target_properties(html_web PROPERTIES OUTPUT_NAME html_web_st SUFFIX ".js" LINK_DEPENDS "${_link_depends}")
  return()
endif()
set_target_properties(html_web PROPERTIES SUFFIX ".html" LINK_DEPENDS "${_link_depends}")

# html_web_st: this source tree configured again in <build>/st without threads, built after html_web (one compile at a
# time), then html_web_st.js and .wasm are copied next to html_web's. cmake/web/copy_st.cmake checks that its
# html_web_st.data equals html_web.data, which the page loads for both. CPP_HTML_WEB_BUILD_ST=OFF leaves it out.
option(CPP_HTML_WEB_BUILD_ST "Also build html_web_st, html_web without threads for pages that are not cross-origin isolated" ON)
set(CPP_HTML_WEB_ST_JOBS 2 CACHE STRING "Parallel compile jobs of the html_web_st sub-build")
set(_st_targets "")
if(CPP_HTML_WEB_BUILD_ST)
  include(ExternalProject)
  set(_st_dir "${CMAKE_BINARY_DIR}/st")
  set(_st_app "${_st_dir}/apps/html_web")
  set(_st_args "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}" "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
               "-DCPP_HTML_WEB_SINGLE_THREAD=ON" "-DCPP_HTML_BUILD_TESTS=OFF")
  foreach(_v CMAKE_CROSSCOMPILING_EMULATOR CPP_CANVAS_DIR CPP_HTML_ENABLE_JS CPP_HTML_ENABLE_CURL CPP_HTML_DEBUG_INFO
             CPP_HTML_WARNINGS_AS_ERRORS CPP_HTML_WEB_DEPS_CACHE CPP_HTML_WEB_CA_BUNDLE CPP_HTML_WEB_FONTS
             CPP_HTML_WEB_FONTS_CACHE CPP_HTML_WEB_FONTS_LIST CPP_HTML_WEB_FONTS_DIR)
    if(DEFINED ${_v})
      list(APPEND _st_args "-D${_v}=${${_v}}")
    endif()
  endforeach()
  ExternalProject_Add(html_web_st_build
    SOURCE_DIR "${CMAKE_SOURCE_DIR}"
    BINARY_DIR "${_st_dir}"
    PREFIX "${_st_dir}/ep"
    CMAKE_ARGS ${_st_args}
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --target html_web -- -j${CPP_HTML_WEB_ST_JOBS}
    BUILD_ALWAYS ON
    BUILD_BYPRODUCTS "${_st_app}/html_web_st.js" "${_st_app}/html_web_st.wasm" "${_st_app}/html_web_st.data"
    INSTALL_COMMAND ""
    DEPENDS html_web
    USES_TERMINAL_CONFIGURE ON
    USES_TERMINAL_BUILD ON)
  add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/html_web_st.js" "${CMAKE_CURRENT_BINARY_DIR}/html_web_st.wasm"
    COMMAND "${CMAKE_COMMAND}" "-DST=${_st_app}" "-DAPP=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_SOURCE_DIR}/cmake/web/copy_st.cmake"
    DEPENDS "${_st_app}/html_web_st.js" "${_st_app}/html_web_st.wasm" "${_st_app}/html_web_st.data" html_web_st_build
            "${CMAKE_SOURCE_DIR}/cmake/web/copy_st.cmake"
    COMMENT "html_web_st: copying html_web_st.{js,wasm} next to html_web"
    VERBATIM)
  add_custom_target(html_web_st ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/html_web_st.js" "${CMAKE_CURRENT_BINARY_DIR}/html_web_st.wasm")
  set(_st_targets html_web_st)
endif()

# dist: everything a server needs, to copy anywhere and run with `node server.mjs` (Node 20 or later, no npm install):
# index.html (the shell), html_web.{js,wasm,data} with .gz copies, the server and its modules, README.txt and the
# licences of what the files contain. The .data file is redistributed with it, so html_web_dist requires the open font
# set; CPP_HTML_WEB_DIST_WITH_SYSTEM_FONTS_NOT_FOR_REDISTRIBUTION=ON makes a dist with this machine's fonts anyway, for
# this machine only.
option(CPP_HTML_WEB_DIST_WITH_SYSTEM_FONTS_NOT_FOR_REDISTRIBUTION
       "Let html_web_dist package the build machine's fonts (CPP_HTML_WEB_FONTS=system); such a dist must never be copied elsewhere" OFF)
find_program(CPP_HTML_NODE node)
set(_licenses
  "curl-COPYING.txt=${CMAKE_BINARY_DIR}/web-deps/curl/src/web_curl/COPYING"
  "mbedTLS-LICENSE.txt=${CMAKE_BINARY_DIR}/web-deps/mbedtls/src/web_mbedtls/LICENSE"
  "QuickJS-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/quickjs/LICENSE"
  "brotli-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/brotli/LICENSE"
  "Chromium-user-agent-stylesheet-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/chromium-ua/LICENSE"
  "Unicode-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/unicode/LICENSE"
  "WHATWG-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/whatwg/LICENSE"
  "webref-LICENSE.txt=${CMAKE_SOURCE_DIR}/third_party/webref/LICENSE")
string(REPLACE ";" "|" _licenses "${_licenses}")
add_custom_target(html_web_dist
  COMMAND "${CMAKE_COMMAND}" "-DOUT=${CMAKE_BINARY_DIR}/dist" "-DAPP=$<TARGET_FILE_DIR:html_web>" "-DSRC=${CMAKE_SOURCE_DIR}"
          "-DFONTS=${CPP_HTML_WEB_FONTS}" "-DFONT_LICENSES=${CPP_HTML_WEB_FONT_LICENSES}" "-DLICENSES=${_licenses}"
          "-DSYSTEM_FONTS_OK=${CPP_HTML_WEB_DIST_WITH_SYSTEM_FONTS_NOT_FOR_REDISTRIBUTION}" "-DNODE=${CPP_HTML_NODE}"
          "-DST=${CPP_HTML_WEB_BUILD_ST}"
          -P "${CMAKE_SOURCE_DIR}/cmake/web/make_dist.cmake"
  DEPENDS html_web ${_st_targets}
  COMMENT "html_web: writing ${CMAKE_BINARY_DIR}/dist"
  VERBATIM)

# Tests, registered only in an emscripten configuration (with or without the unit tests), so the native suite never
# needs emcc: html_web_server (tools/web/test_server.mjs: the server, the proxy protocol and its security checks on
# loopback, no build needed, a few seconds) and html_web_browser (tools/web/test_web.mjs: starts tools/web/server.mjs
# and drives headless Chrome; example.com and Wikipedia need the internet).
if(CPP_HTML_NODE)
  add_test(NAME html_web_server COMMAND "${CPP_HTML_NODE}" "${CMAKE_SOURCE_DIR}/tools/web/test_server.mjs")
  set_tests_properties(html_web_server PROPERTIES LABELS "web" TIMEOUT 120)
  add_test(NAME html_web_browser
           COMMAND "${CPP_HTML_NODE}" "${CMAKE_SOURCE_DIR}/tools/web/test_web.mjs" --build "${CMAKE_BINARY_DIR}")
  set_tests_properties(html_web_browser PROPERTIES LABELS "web" TIMEOUT 900)
endif()

# html_web: the browser compiled to WebAssembly (docs/design/browser.md section 8). The engine runs on the page's main
# thread and paints into its <canvas> through cpp_canvas's browser backend; libcurl and mbedTLS (cmake/WebDependencies.cmake)
# reach the network through Emscripten's WebSocket-to-POSIX socket proxy. tools/web/serve.py serves it with the headers
# SharedArrayBuffer needs and starts the patched proxy; tools/web/test_web.mjs tests it in headless Chrome.
file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(html_web ${_sources})
target_link_libraries(html_web PRIVATE web_browser)
if(TARGET web_bindings)
  target_link_libraries(html_web PRIVATE web_bindings)
endif()

# Threads: 9 network threads (src/loader/http/network_thread_web.cpp: the network thread and 8 transfer threads) and up to
# 4 worker-pool threads (src/base/worker_pool.cpp) are Web Workers started with the module, so none has to wait for the
# main thread to return to the browser before it runs. The engine's main-thread stack matches its native 64 MB thread.
# The socket shims of the network thread replace poll, recv, fcntl, getsockname and getpeername for proxied sockets (--wrap),
# and web_bridge.cpp the WebSocket calls of Emscripten's bridge client, whose WebSocket then lives on a 14th thread of its
# own instead of the main thread (replies no longer wait for the engine's tasks and frames).
target_link_options(html_web PRIVATE
  "-sALLOW_MEMORY_GROWTH=1" "-sGROWABLE_ARRAYBUFFERS=1" "-sINITIAL_MEMORY=256MB" "-sMAXIMUM_MEMORY=2GB"
  "-sSTACK_SIZE=64MB" "-sDEFAULT_PTHREAD_STACK_SIZE=2MB" "-sPTHREAD_POOL_SIZE=14"
  "-sPROXY_POSIX_SOCKETS=1" "-lwebsocket.js"
  "-Wl,--wrap=poll" "-Wl,--wrap=recv" "-Wl,--wrap=fcntl" "-Wl,--wrap=getsockname" "-Wl,--wrap=getpeername"
  "-Wl,--wrap=emscripten_websocket_new" "-Wl,--wrap=emscripten_websocket_set_onmessage_callback_on_thread"
  "-Wl,--wrap=emscripten_websocket_send_binary"
  "-sENVIRONMENT=web,worker"
  "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','UTF8ToString','stringToNewUTF8']"
  "-sEXPORTED_FUNCTIONS=['_main','_malloc','_free']"
  "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
set(_link_depends "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")

# TLS trust: a PEM bundle of CA certificates, preloaded as /etc/ssl/cert.pem (curl's CAINFO).
set(CPP_HTML_WEB_CA_BUNDLE "/etc/ssl/cert.pem" CACHE FILEPATH "PEM bundle of the CA certificates html_web trusts for https")
if(EXISTS "${CPP_HTML_WEB_CA_BUNDLE}")
  target_link_options(html_web PRIVATE "SHELL:--preload-file \"${CPP_HTML_WEB_CA_BUNDLE}@/etc/ssl/cert.pem\"")
  list(APPEND _link_depends "${CPP_HTML_WEB_CA_BUNDLE}")
else()
  message(WARNING "html_web: no CA bundle at ${CPP_HTML_WEB_CA_BUNDLE}: https will fail (set CPP_HTML_WEB_CA_BUNDLE)")
endif()

# Fonts: the module has no system fonts. The build machine's font files named in CPP_HTML_WEB_FONTS_LIST are preloaded at
# their own paths (FontDatabase finds them where it looks natively), and a directory given as CPP_HTML_WEB_FONTS_DIR under
# /fonts. The generated html_web.data therefore holds the build machine's fonts: never commit or redistribute it.
# ("SHELL:" keeps CMake from merging the repeated --preload-file options into one.)
set(CPP_HTML_WEB_FONTS_LIST "${CMAKE_SOURCE_DIR}/tools/web/fonts.txt" CACHE FILEPATH
    "Font files of the build machine preloaded into html_web, one absolute path per line")
set(CPP_HTML_WEB_FONTS_DIR "" CACHE PATH "Directory of font files preloaded under /fonts in html_web")
if(EXISTS "${CPP_HTML_WEB_FONTS_LIST}")
  file(STRINGS "${CPP_HTML_WEB_FONTS_LIST}" _font_lines ENCODING UTF-8)
  list(APPEND _link_depends "${CPP_HTML_WEB_FONTS_LIST}")
  set(_fonts_missing "")
  foreach(_line ${_font_lines})
    string(STRIP "${_line}" _font)
    if(_font STREQUAL "" OR _font MATCHES "^#")
      continue()
    endif()
    if(EXISTS "${_font}")
      string(REPLACE "@" "@@" _escaped "${_font}")
      target_link_options(html_web PRIVATE "SHELL:--preload-file \"${_escaped}@${_escaped}\"")
    else()
      list(APPEND _fonts_missing "${_font}")
    endif()
  endforeach()
  if(_fonts_missing)
    message(STATUS "html_web: fonts not on this machine, left out: ${_fonts_missing}")
  endif()
endif()
if(CPP_HTML_WEB_FONTS_DIR AND IS_DIRECTORY "${CPP_HTML_WEB_FONTS_DIR}")
  target_link_options(html_web PRIVATE "SHELL:--preload-file \"${CPP_HTML_WEB_FONTS_DIR}@/fonts\"")
endif()
set_target_properties(html_web PROPERTIES SUFFIX ".html" LINK_DEPENDS "${_link_depends}")

# The browser test (tools/web/test_web.mjs): registered only in an emscripten configuration (with or without the unit
# tests), so the native suite never needs emcc. It starts tools/web/serve.py and drives headless Chrome; example.com and
# Wikipedia need the internet.
find_program(CPP_HTML_NODE node)
if(CPP_HTML_NODE)
  add_test(NAME html_web_browser
           COMMAND "${CPP_HTML_NODE}" "${CMAKE_SOURCE_DIR}/tools/web/test_web.mjs" --build "${CMAKE_BINARY_DIR}")
  set_tests_properties(html_web_browser PROPERTIES LABELS "web" TIMEOUT 900)
endif()

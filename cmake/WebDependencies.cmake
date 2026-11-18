# html_web's network stack (docs/design/browser.md section 8): libcurl and mbedTLS built for wasm32-emscripten, so the
# engine's own HTTP code (src/loader/http) runs in the browser and reaches the network through Emscripten's
# WebSocket-to-POSIX socket proxy. Included by the top-level CMakeLists.txt on emscripten only; native builds keep the
# system libcurl.
#
# Neither library is vendored (vendored code counts toward the line budget): the release archives are downloaded once at
# configure time into CPP_HTML_WEB_DEPS_CACHE, outside the repository, and checked against the SHA256 pinned here; the
# build compiles them into the build tree with the engine's toolchain and thread flags.
#
# Result: the target CURL::libcurl (curl, mbedTLS, their headers), as find_package(CURL) gives natively.
include(ExternalProject)

set(CPP_HTML_WEB_DEPS_CACHE "$ENV{HOME}/.cache/cpp_html/web-deps" CACHE PATH
    "Download cache for html_web's fetched dependencies (curl, mbedTLS); outside the repository")

# name | version | URL | SHA256 (the sums the projects publish)
set(_web_deps
  "mbedtls|3.6.7|https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.7/mbedtls-3.6.7.tar.bz2|a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6"
  "curl|8.23.0|https://curl.se/download/curl-8.23.0.tar.gz|e3de77cfa6367083c776a26647fc9f633b538c06c3baa73d931a252ac8f72b49")

foreach(_dep ${_web_deps})
  string(REPLACE "|" ";" _fields "${_dep}")
  list(GET _fields 0 _name)
  list(GET _fields 1 _version)
  list(GET _fields 2 _url)
  list(GET _fields 3 _sha)
  get_filename_component(_file "${_url}" NAME)
  set(_archive "${CPP_HTML_WEB_DEPS_CACHE}/${_file}")
  set(_have "")
  if(EXISTS "${_archive}")
    file(SHA256 "${_archive}" _have)
  endif()
  if(NOT _have STREQUAL _sha)
    message(STATUS "html_web: fetching ${_name} ${_version} into ${CPP_HTML_WEB_DEPS_CACHE}")
    file(MAKE_DIRECTORY "${CPP_HTML_WEB_DEPS_CACHE}")
    file(DOWNLOAD "${_url}" "${_archive}.part" EXPECTED_HASH SHA256=${_sha} TLS_VERIFY ON STATUS _status)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
      file(REMOVE "${_archive}.part")
      message(FATAL_ERROR "html_web: could not fetch ${_url}: ${_status}")
    endif()
    file(RENAME "${_archive}.part" "${_archive}")
  endif()
  set(_web_${_name}_archive "${_archive}")
  set(_web_${_name}_sha "${_sha}")
endforeach()

set(_web_prefix "${CMAKE_BINARY_DIR}/web-deps")
set(_web_install "${_web_prefix}/install")
set(_web_lib "${_web_install}/lib")
# What every dependency is compiled with: the same toolchain, shared memory (-pthread; none in html_web_st's sub-build)
# and -O2 as the engine.
if(CPP_HTML_WEB_SINGLE_THREAD)
  set(_web_c_flags "")
  set(_web_mbedtls_patch "")
else()
  set(_web_c_flags "-pthread")
  # Several transfer threads run TLS at once and share PSA's key store: MBEDTLS_THREADING_C.
  set(_web_mbedtls_patch PATCH_COMMAND "${CMAKE_COMMAND}" -DCONFIG=<SOURCE_DIR>/include/mbedtls/mbedtls_config.h
                         -P "${CMAKE_CURRENT_LIST_DIR}/web/mbedtls_threading.cmake")
endif()
set(_web_cmake_args
  "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
  "-DCMAKE_CROSSCOMPILING_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
  "-DCMAKE_BUILD_TYPE=Release"
  "-DCMAKE_C_FLAGS=${_web_c_flags}"
  "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG"
  "-DCMAKE_INSTALL_PREFIX=${_web_install}"
  "-DCMAKE_INSTALL_LIBDIR=lib"
  "-DCMAKE_POSITION_INDEPENDENT_CODE=OFF")

# mbedTLS: the library only. Its default configuration gains MBEDTLS_THREADING_C in the threaded build (several transfer
# threads run TLS at once and share PSA's key store); the installed mbedtls_config.h carries it, so curl and the engine
# see the same structures. html_web_st runs TLS on the main thread only and keeps the default configuration.
ExternalProject_Add(web_mbedtls
  URL "${_web_mbedtls_archive}"
  URL_HASH SHA256=${_web_mbedtls_sha}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  PREFIX "${_web_prefix}/mbedtls"
  ${_web_mbedtls_patch}
  CMAKE_ARGS ${_web_cmake_args}
    -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DGEN_FILES=OFF -DMBEDTLS_FATAL_WARNINGS=OFF
    -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON
  BUILD_BYPRODUCTS "${_web_lib}/libmbedtls.a" "${_web_lib}/libmbedx509.a" "${_web_lib}/libmbedcrypto.a"
  LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON LOG_OUTPUT_ON_FAILURE ON)

# curl: libcurl for http and https over mbedTLS, nothing else. Redirects, cookies, content decoding, caching and proxies
# are the engine's (src/loader), as natively; name resolution is the synchronous getaddrinfo the socket proxy carries.
ExternalProject_Add(web_curl
  DEPENDS web_mbedtls
  URL "${_web_curl_archive}"
  URL_HASH SHA256=${_web_curl_sha}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  PREFIX "${_web_prefix}/curl"
  CMAKE_ARGS ${_web_cmake_args}
    -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF
    -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DCURL_USE_PKGCONFIG=OFF -DPICKY_COMPILER=OFF
    -DCURL_ENABLE_SSL=ON -DCURL_USE_MBEDTLS=ON -DCURL_USE_OPENSSL=OFF -DMBEDTLS_INCLUDE_DIR=${_web_install}/include
    "-DMBEDTLS_LIBRARY=${_web_lib}/libmbedtls.a" "-DMBEDX509_LIBRARY=${_web_lib}/libmbedx509.a"
    "-DMBEDCRYPTO_LIBRARY=${_web_lib}/libmbedcrypto.a"
    -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=OFF
    -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF -DCURL_USE_LIBPSL=OFF
    -DCURL_USE_LIBSSH2=OFF -DCURL_USE_LIBSSH=OFF -DCURL_USE_GSSAPI=OFF -DENABLE_ARES=OFF
    -DENABLE_THREADED_RESOLVER=OFF -DENABLE_UNIX_SOCKETS=OFF -DCURL_DISABLE_SOCKETPAIR=ON -DENABLE_IPV6=ON
    -DHAVE_ALARM=OFF -DHAVE_SIGSETJMP=OFF  # no SIGALRM resolver timeout (its longjmp is not wasm's; NOSIGNAL is set anyway)
    -DCURL_DISABLE_COOKIES=ON -DCURL_DISABLE_ALTSVC=ON -DCURL_DISABLE_HSTS=ON -DCURL_DISABLE_NETRC=ON
    -DCURL_DISABLE_PROXY=ON -DCURL_DISABLE_DOH=ON -DCURL_DISABLE_WEBSOCKETS=ON -DCURL_DISABLE_PROGRESS_METER=ON
    -DCURL_DISABLE_DICT=ON -DCURL_DISABLE_FILE=ON -DCURL_DISABLE_FTP=ON -DCURL_DISABLE_GOPHER=ON -DCURL_DISABLE_IMAP=ON
    -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON -DCURL_DISABLE_MQTT=ON -DCURL_DISABLE_POP3=ON -DCURL_DISABLE_RTSP=ON
    -DCURL_DISABLE_SMB=ON -DCURL_DISABLE_SMTP=ON -DCURL_DISABLE_TELNET=ON -DCURL_DISABLE_TFTP=ON -DCURL_DISABLE_IPFS=ON
    -DCURL_DISABLE_INSTALL=OFF
  BUILD_BYPRODUCTS "${_web_lib}/libcurl.a"
  LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON LOG_OUTPUT_ON_FAILURE ON)

file(MAKE_DIRECTORY "${_web_install}/include")  # imported include paths must exist at generate time
add_library(cpp_html_web_curl INTERFACE)
target_include_directories(cpp_html_web_curl SYSTEM INTERFACE "${_web_install}/include")
target_compile_definitions(cpp_html_web_curl INTERFACE CURL_STATICLIB)
target_link_libraries(cpp_html_web_curl INTERFACE
  "${_web_lib}/libcurl.a" "${_web_lib}/libmbedtls.a" "${_web_lib}/libmbedx509.a" "${_web_lib}/libmbedcrypto.a")
add_dependencies(cpp_html_web_curl web_curl)
add_library(CURL::libcurl ALIAS cpp_html_web_curl)

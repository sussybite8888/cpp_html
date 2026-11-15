# PATCH_COMMAND of html_web's mbedTLS build (cmake/WebDependencies.cmake): turns on MBEDTLS_THREADING_C with pthread mutexes
# in the default configuration, once. Several transfer threads run TLS handshakes at the same time.
file(READ "${CONFIG}" _config)
if(NOT _config MATCHES "cpp_html: threading")
  file(APPEND "${CONFIG}" "\n/* cpp_html: threading (html_web runs TLS on several pthreads) */\n#define MBEDTLS_THREADING_C\n#define MBEDTLS_THREADING_PTHREAD\n")
endif()

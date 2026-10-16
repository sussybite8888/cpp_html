# js: QuickJS integration (runtime, realms, wrappers, GC rooting), the binding
# support library, script execution, microtasks, structured serialization
# (docs/design/js.md). With CPP_HTML_ENABLE_JS=OFF the same sources build the
# inert variant: every QuickJS-using file is wrapped in #if CPP_HTML_ENABLE_JS
# and no_js.cpp implements the public headers. The generated bindings live in
# web_bindings (src/bindings), never here.
if(CPP_HTML_ENABLE_JS)
  # quickjs is linked without its usage requirements: its include directory
  # holds a file named VERSION, which on a case-insensitive file system
  # shadows the C++ <version> header when it is on the -I path. The directory
  # is searched after the system headers instead (-idirafter), PUBLIC so
  # web_bindings and test_js see quickjs.h too.
  cpp_html_add_module(js DEPENDS base dom html loader url encoding LINK "$<LINK_ONLY:quickjs>")
  target_compile_options(web_js PUBLIC "-idirafter${CMAKE_SOURCE_DIR}/third_party/quickjs")
else()
  cpp_html_add_module(js DEPENDS base dom html loader url encoding)
endif()

# Public-header check (js.md §1 "header split"): one translation unit that
# includes every public js header, compiled with only the engine's include
# roots (no quickjs include directory), so a QuickJS type leaking into a
# public header fails the build. Built with test_js.
if(CPP_HTML_BUILD_TESTS)
  add_library(js_public_headers_check OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/test/public_headers_check.cxx")
  target_link_libraries(js_public_headers_check PRIVATE cpp_html_options)
  add_dependencies(js_public_headers_check cpp_html_generated)
  if(TARGET test_js)
    add_dependencies(test_js js_public_headers_check)
  endif()
endif()

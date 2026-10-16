# js: QuickJS integration (runtime, realms, wrappers, GC rooting), binding
# support library, generated WebIDL bindings, script execution, modules.
if(CPP_HTML_ENABLE_JS)
  file(GLOB _generated_bindings CONFIGURE_DEPENDS "${CPP_HTML_GENERATED_DIR}/generated/bindings/*.cpp")
  cpp_html_add_module(js DEPENDS base dom html css style layout paint loader LINK quickjs)
  # Generated binding sources are compiled into the js library. The registry
  # is always produced; per-interface files appear once the generator runs.
  target_sources(web_js PRIVATE "${CPP_HTML_GENERATED_DIR}/generated/bindings/registry.cpp" ${_generated_bindings})
  set_source_files_properties("${CPP_HTML_GENERATED_DIR}/generated/bindings/registry.cpp" PROPERTIES GENERATED TRUE)
else()
  cpp_html_add_module(js DEPENDS base dom html css style layout paint loader)
endif()

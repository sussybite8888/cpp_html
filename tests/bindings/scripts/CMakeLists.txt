# bindings_scripts (js-script-execution): every *.js here runs through `html_render --script-test`, on the
# page <name>.html next to it when one exists (pages carry the import maps and the inline scripts the tests
# inspect). resources/ holds the modules the tests import (.mjs, .json, .css: never run as tests).
add_test(NAME bindings_scripts
  COMMAND ${CMAKE_COMMAND} -DHTML_RENDER=$<TARGET_FILE:html_render> -DTEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -P "${CMAKE_CURRENT_SOURCE_DIR}/run_scripts.cmake")
set_tests_properties(bindings_scripts PROPERTIES LABELS "bindings" TIMEOUT 600)

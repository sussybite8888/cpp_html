# tests/bindings/smoke: the harness and html_render --script-test themselves (docs/design/js.md §10).
# pass.js must exit 0 and print PASS lines; fail.js (one failing assertion) and empty.js (zero tests) must exit 1.
add_test(NAME bindings_smoke
  COMMAND ${CMAKE_COMMAND} -DHTML_RENDER=$<TARGET_FILE:html_render> -DSMOKE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -P "${CMAKE_CURRENT_SOURCE_DIR}/check_smoke.cmake")
set_tests_properties(bindings_smoke PROPERTIES LABELS "bindings" TIMEOUT 300)

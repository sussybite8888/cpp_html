# bindings_interactive (html-interactive-scripting): every *.js here runs through `html_render --script-test`, on
# the page <name>.html next to it when one exists (the script ordering pages carry the scripts whose order the
# tests check). resources/ holds the classic and module scripts the pages load (never run as tests).
add_test(NAME bindings_interactive
  COMMAND ${CMAKE_COMMAND} -DHTML_RENDER=$<TARGET_FILE:html_render> -DTEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -P "${CMAKE_CURRENT_SOURCE_DIR}/run_interactive.cmake")
set_tests_properties(bindings_interactive PROPERTIES LABELS "bindings" TIMEOUT 600)

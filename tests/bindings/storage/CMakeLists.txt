# tests/bindings/storage: Web Storage, StorageManager and IndexedDB from script (WORKPLAN webapi-storage-idb).
# One CTest, bindings_storage, runs every *.js here with `html_render pages/main.html --script-test <file>`: the test
# page is a file: document (localStorage and indexedDB are denied on about:blank, whose origin is opaque), and
# pages/child.html is a second file: document of the same Page for the storage-event and cross-page tests.
if(NOT TARGET html_render)
  return()
endif()
add_test(NAME bindings_storage
  COMMAND ${CMAKE_COMMAND} -DHTML_RENDER=$<TARGET_FILE:html_render>
          -DTEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          "-DEXTRA_ARGS=${CMAKE_CURRENT_SOURCE_DIR}/pages/main.html"
          -P "${CMAKE_SOURCE_DIR}/cmake/RunScriptTests.cmake")
set_tests_properties(bindings_storage PROPERTIES LABELS "bindings" TIMEOUT 600)

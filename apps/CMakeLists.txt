# Applications. An app is added only when its main.cpp exists, so the tree
# configures before every wave-0 package has landed.
#   html_render   headless CLI: page -> PNG / layout JSON / script tests / probes
#   html_compare  layout-JSON and image comparison
#   html_view     native interactive window (SDL2), docs/design/browser.md section 8
#   html_web      emscripten target (canvas), docs/design/browser.md section 8
if(EMSCRIPTEN)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/html_web/main.cpp")
    add_subdirectory(html_web)
  endif()
else()
  foreach(_app html_render html_compare html_view)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_app}/main.cpp")
      add_subdirectory(${_app})
    endif()
  endforeach()
endif()

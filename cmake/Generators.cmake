# Build-time code generators (python3 standard library only).
#
# Every generator reads vendored data under third_party/ and writes into
# ${CPP_HTML_GENERATED_DIR}/generated/<module>/...; generated output is never
# checked in. Modules include the results as "generated/<module>/<file>".
#
# To add a generator, call cpp_html_add_generator with the script, its
# inputs and its outputs. Packages that add a generator put the script in
# tools/gen/ and register it here only if it is shared; a module-private
# generator may be registered from the module's own CMakeLists.txt.

set(CPP_HTML_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen")
set(CPP_HTML_GENERATED_OUTPUTS "" CACHE INTERNAL "all generated files")

function(cpp_html_add_generator target script)
  cmake_parse_arguments(ARG "" "" "INPUTS;OUTPUTS;ARGS;DEPENDS" ${ARGN})
  set(outs "")
  foreach(o ${ARG_OUTPUTS})
    list(APPEND outs "${CPP_HTML_GENERATED_DIR}/generated/${o}")
  endforeach()
  set(ins "")
  foreach(i ${ARG_INPUTS})
    if(IS_ABSOLUTE "${i}")
      list(APPEND ins "${i}")
    else()
      list(APPEND ins "${CMAKE_SOURCE_DIR}/${i}")
    endif()
  endforeach()
  add_custom_command(
    OUTPUT ${outs}
    COMMAND ${Python3_EXECUTABLE} -I "${CPP_HTML_GEN_DIR}/${script}"
            --source-dir "${CMAKE_SOURCE_DIR}"
            --out-dir "${CPP_HTML_GENERATED_DIR}/generated" ${ARG_ARGS}
    DEPENDS "${CPP_HTML_GEN_DIR}/${script}" "${CPP_HTML_GEN_DIR}/genlib.py" ${ins} ${ARG_DEPENDS}
    COMMENT "Generating ${target}"
    VERBATIM)
  add_custom_target(${target} DEPENDS ${outs})
  add_dependencies(cpp_html_generated ${target})
  set(CPP_HTML_GENERATED_OUTPUTS "${CPP_HTML_GENERATED_OUTPUTS};${outs}" CACHE INTERNAL "all generated files")
endfunction()

add_custom_target(cpp_html_generated)

# --- CSS property registry (webref css/*.json) -----------------------------
file(GLOB _webref_css CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/webref/css/*.json")
cpp_html_add_generator(gen_css_properties gen_css_properties.py
  INPUTS ${_webref_css} "${CPP_HTML_GEN_DIR}/css_property_overrides.json"
  OUTPUTS css/property_ids.h css/property_table.inc css/keyword_ids.h css/keyword_table.inc)

# --- HTML/SVG/MathML element and attribute name tables ---------------------
cpp_html_add_generator(gen_element_tables gen_element_tables.py
  INPUTS third_party/webref/elements/html.json third_party/webref/elements/SVG2.json
         third_party/webref/elements/mathml-core.json "${CPP_HTML_GEN_DIR}/attribute_names.txt"
  OUTPUTS dom/element_names.h dom/element_names.inc dom/attribute_names.h dom/attribute_names.inc)

# --- Named character references ---------------------------------------------
cpp_html_add_generator(gen_entities gen_entities.py
  INPUTS third_party/whatwg/entities.json
  OUTPUTS html/entity_table.inc)

# --- WHATWG encodings: labels and single/multi-byte indexes -----------------
cpp_html_add_generator(gen_encodings gen_encodings.py
  INPUTS third_party/whatwg/encodings.json third_party/whatwg/indexes.json
  OUTPUTS encoding/encoding_labels.inc encoding/single_byte_indexes.inc encoding/multi_byte_indexes.inc)

# --- Unicode Character Database tables --------------------------------------
file(GLOB_RECURSE _ucd CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/unicode/*.txt")
cpp_html_add_generator(gen_unicode gen_unicode.py
  INPUTS ${_ucd}
  OUTPUTS unicode/ucd_tables.h unicode/ucd_tables.inc unicode/idna_table.inc)

# --- Blink UA stylesheets embedded as string literals -----------------------
file(GLOB _ua_css CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/chromium-ua/*.css")
cpp_html_add_generator(gen_ua_stylesheets gen_ua_stylesheets.py
  INPUTS ${_ua_css}
  OUTPUTS style/ua_stylesheets.inc)

# --- WebIDL -> QuickJS bindings ---------------------------------------------
# The generator reads every src/*/manifests/*.json (interfaces a module
# implements) plus the webref IDL and emits one .cpp per interface under
# generated/bindings/. Until the generator package lands it emits only the
# registry stub; see tools/gen/gen_bindings.py.
if(CPP_HTML_ENABLE_JS)
  file(GLOB _idl CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/webref/idl/*.idl")
  file(GLOB _manifests CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/*/manifests/*.json")
  cpp_html_add_generator(gen_bindings gen_bindings.py
    INPUTS ${_idl} ${_manifests}
    OUTPUTS bindings/registry.cpp bindings/registry.h bindings/dictionaries.h bindings/enums.h)
endif()

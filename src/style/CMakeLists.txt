# style: cascade and inheritance, ComputedStyle, selector matching engine,
# style invalidation, animations/transitions model, UA stylesheets.
#
# gen_style_fields (docs/design/style.md §2) turns src/style/fields/*.json into
# the ComputedStyle field groups, accessors, builder dispatch and computed-value
# defaults. It reads the generated css registry, so it runs after
# gen_css_properties.
file(GLOB _style_fields CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/style/fields/*.json")
set(_css_registry
  "${CPP_HTML_GENERATED_DIR}/generated/css/property_ids.h"
  "${CPP_HTML_GENERATED_DIR}/generated/css/property_table.inc"
  "${CPP_HTML_GENERATED_DIR}/generated/css/keyword_ids.h")
cpp_html_add_generator(gen_style_fields gen_style_fields.py
  INPUTS ${_style_fields}
  DEPENDS gen_css_properties ${_css_registry}
  OUTPUTS style/computed_style_base.h style/computed_style_base.cpp
          style/style_builder_generated.inc style/computed_value_generated.inc)

cpp_html_add_module(style DEPENDS base css dom html fonts gfx
  EXTRA_SOURCES "${CPP_HTML_GENERATED_DIR}/generated/style/computed_style_base.cpp")

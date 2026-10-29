# html: WHATWG HTML parser (tokenizer, tree builder, fragment parsing,
# serialization, encoding sniffing), the XML parser, every HTML element
# interface and the MathML DOM.
# test_html also drives the style engine (hints are only observable through computed style).
cpp_html_add_module(html DEPENDS base unicode encoding url dom css TEST_LINK web_style)

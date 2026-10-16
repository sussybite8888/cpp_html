# html: WHATWG HTML parser (tokenizer, tree builder, fragment parsing,
# serialization, encoding sniffing), the XML parser, every HTML element
# interface and the MathML DOM.
cpp_html_add_module(html DEPENDS base unicode encoding url dom css)

# html: WHATWG HTML parser (tokenizer, tree builder, fragment parsing,
# serialization, encoding sniffing) and every HTML element interface.
cpp_html_add_module(html DEPENDS base unicode encoding url dom)

# loader: resource fetching (file/data/blob/about/http(s)), MIME sniffing,
# cookies, HTTP cache, content decoding.
if(CPP_HTML_ENABLE_CURL)
  cpp_html_add_module(loader DEPENDS base url encoding codec LINK CURL::libcurl)
else()
  cpp_html_add_module(loader DEPENDS base url encoding codec)
endif()

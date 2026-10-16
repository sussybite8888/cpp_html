# webapi: web platform APIs that are not DOM/CSSOM core: fetch/XHR/streams,
# Blob/File/FormData, storage, TextEncoder/Decoder, URL objects, observers,
# structuredClone, performance, console.
cpp_html_add_module(webapi DEPENDS base dom html css style layout loader js encoding url)

# cpp_html

A from-scratch HTML5, CSS and DOM rendering engine in C++ that paints through cpp_canvas. ARCHITECTURE.md describes the
design and the build (section 2.6); docs/design/ has the per-module designs.

## Web build

`apps/html_web` is the whole browser compiled to WebAssembly with Emscripten (6.0.13). It loads real http(s) sites with
the engine's own network stack, which reaches the network through Emscripten's WebSocket-to-POSIX socket proxy
(docs/design/browser.md section 8.1).

```
emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DCPP_HTML_BUILD_TESTS=OFF \
      -DCPP_CANVAS_DIR=$PWD/third_party/cpp_canvas
ninja -C build-web html_web
python3 tools/web/serve.py build-web       # prints the URL to open; Ctrl-C stops the server and the proxy
node tools/web/test_web.mjs --build build-web
```

- Configure downloads curl 8.23.0 and mbedTLS 3.6.7 once (checked against pinned SHA256 sums) into
  `CPP_HTML_WEB_DEPS_CACHE` (default `~/.cache/cpp_html/web-deps`); nothing is vendored.
- serve.py listens on 127.0.0.1 only and starts a patched copy of Emscripten's proxy that accepts only this session's
  token and page origin. The printed URL carries the token: keep it to yourself. Add `&url=<address>` to open a page.
- test_web.mjs drives headless Chrome (`--headless=new`) and needs the internet for example.com and Wikipedia (`--offline`
  skips them). It compares a sample of reference pages with html_render's `<name>.actual.png` files, which
  `python3 tools/run_pages.py` writes next to the pages; `--native-pages <dir>` reads them from another checkout.
- `html_web.data` holds font files of the build machine (`tools/web/fonts.txt`, `CPP_HTML_WEB_FONTS_LIST`) and the CA
  bundle (`CPP_HTML_WEB_CA_BUNDLE`, default `/etc/ssl/cert.pem`). It is for that machine only: never commit or
  redistribute it.

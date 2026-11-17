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
node tools/web/server.mjs build-web        # prints the address to open; Ctrl-C stops it
node tools/web/test_server.mjs             # the server and its proxy, no browser (a few seconds)
node tools/web/test_web.mjs --build build-web
```

- Configure downloads curl 8.23.0 and mbedTLS 3.6.7 once (checked against pinned SHA256 sums) into
  `CPP_HTML_WEB_DEPS_CACHE` (default `~/.cache/cpp_html/web-deps`); nothing is vendored.
- `tools/web/server.mjs` needs Node 20 or later and nothing else. It serves the page and is the socket proxy, on one port,
  on 127.0.0.1 only; it never opens a browser. Add `?url=<address>` to the printed address to open a page. The proxy
  connects only to ports 80 and 443 of public addresses; for pages on this machine or your LAN (a local dev server, say)
  add `--allow-private` and, for other ports, `--allow-ports 80,443,3000` (or `all`). `--help` lists every option.
- test_web.mjs drives headless Chrome (`--headless=new`) and needs the internet for example.com and Wikipedia (`--offline`
  skips them). It compares a sample of reference pages with html_render's `<name>.actual.png` files, which
  `python3 tools/run_pages.py` writes next to the pages; `--native-pages <dir>` reads them from another checkout.
- Fonts: `-DCPP_HTML_WEB_FONTS=system` (the default) preloads font files of the build machine (`tools/web/fonts.txt`)
  into `html_web.data`, which is then for that machine only: never commit or redistribute it. `-DCPP_HTML_WEB_FONTS=open`
  fetches openly licensed fonts instead (Liberation, DejaVu, Inter, Noto Sans JP, Noto Color Emoji; pinned by SHA256,
  cached outside the repository in `CPP_HTML_WEB_FONTS_CACHE`). `html_web.data` also holds the CA bundle
  (`CPP_HTML_WEB_CA_BUNDLE`, default `/etc/ssl/cert.pem`).

### Deploying: the dist folder

```
emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DCPP_HTML_BUILD_TESTS=OFF \
      -DCPP_CANVAS_DIR=$PWD/third_party/cpp_canvas -DCPP_HTML_WEB_FONTS=open
ninja -C build-web html_web_dist           # writes build-web/dist (about 58 MB with .gz copies)
scp -rp build-web/dist host:html_web
ssh host 'cd html_web && CPP_HTML_ACCESS_KEY=... node server.mjs --host 0.0.0.0 --port 8443 \
          --cert fullchain.pem --key privkey.pem --allowed-host browser.example.com'
```

`build-web/dist` holds the page (`index.html`), `html_web.{js,wasm,data}` with `.gz` copies, `server.mjs` and its modules,
a `README.txt` and `licenses/`. html_web_dist refuses the system font set (those fonts must not be redistributed).
Everything is built on the development machine; the server builds nothing. `dist` is copied as is and holds no native
binaries: plain `.mjs` files that use only Node's built-in modules, and the prebuilt `html_web.{js,wasm,data}` (with
`.gz` copies). It needs no build step, no `npm install` and no download on the server, and runs unchanged on Linux
(x64 and arm64) and macOS with Node 20 or later.
The server is safe by default; on a server keep these in mind (the dist README has the details and nginx/Caddy examples):
- Any address but loopback needs an access key (`CPP_HTML_ACCESS_KEY`, `--access-key-file`; the page asks for it once)
  or an explicit `--public` (anyone may then use it; it prints a warning).
- Browsers give html_web SharedArrayBuffer only in a secure context: other machines need HTTPS, with `--cert`/`--key`
  (the WebSocket is wss on the same port) or a TLS reverse proxy (`--trust-proxy`; pass the WebSocket upgrade and the
  Host header, keep the COOP/COEP headers).
- Host names other than localhost and IP addresses must be named with `--allowed-host` (this stops DNS rebinding).
- The egress filter is always on: ports 80/443 (`--allow-ports`), never loopback, private, link-local (cloud metadata),
  CGNAT, multicast or reserved addresses (`--allow-private` lifts that), checked on the address actually connected to.
- Limits on connections (32 per client address), sockets (64 per page, 128 per client, 1024 in all), sessions, message
  size (4 MB) and idle time (300 s) are flags too. `--trust-proxy` needs an access key or `--public`.

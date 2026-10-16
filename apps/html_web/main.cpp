// html_web: the engine in WebAssembly (docs/design/browser.md §8, ARCHITECTURE.md §13 "Emscripten"). Compiled only
// by emscripten (apps/CMakeLists.txt adds this target only then). The host page (shell.html) calls
// cpp_html_load_html(markup); emscripten_set_main_loop drives the EventLoop and rendering at the browser's
// requestAnimationFrame, painting into <canvas id=canvas> through cpp_canvas's browser backend.
#ifndef __EMSCRIPTEN__
#error "apps/html_web is built with emscripten only (emcmake cmake -S . -B build-web)"
#endif

#include <emscripten/emscripten.h>

#include <memory>

#include "browser/engine.h"
#include "browser/web/web_host.h"
#include "canvas.h"

#if CPP_HTML_ENABLE_JS && __has_include("bindings/bindings.h")
#include "bindings/bindings.h"
#endif

namespace {

constexpr int kWidth = 1024, kHeight = 640;  // the shell's <canvas width=1024 height=640>
std::unique_ptr<web::browser::WebHost> g_host;
std::unique_ptr<Canvas> g_canvas;

void frame() {
  if (g_host && g_canvas) g_host->tick(8.0, *g_canvas);
}

}  // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void cpp_html_load_html(const char* markup) {
  if (!g_host || !markup) return;
  g_host->loadHTML(web::String::fromUtf8(markup));
}

int main() {
  web::browser::initializeEngine();
#if CPP_HTML_ENABLE_JS && __has_include("bindings/bindings.h")
  web::bindings::initialize();
#endif
  g_canvas = std::make_unique<Canvas>(kWidth, kHeight, std::string("canvas"));
  g_host = std::make_unique<web::browser::WebHost>(kWidth, kHeight, 1.0f);
  g_host->loadHTML(web::String::fromUtf8(
      "<!doctype html><h1 style=\"color:#1a73e8\">cpp_html</h1><p>Rendered by the engine running in WebAssembly.</p>"));
  emscripten_set_main_loop(frame, 0, 1);
  return 0;
}

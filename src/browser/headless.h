// HeadlessRenderer (docs/design/browser.md §6): the engine behind html_render. Loads a page, applies the settle
// rule shared with tools/chrome/chrome_ref.mjs (ARCHITECTURE.md §8.5), rasterizes the viewport (or the full page),
// writes PNGs and the layout JSON (§14), runs JS binding tests (--script-test) and Chrome-comparable probes
// (--probe). Owner after wave 0: browser-core; dispatchInput's body (input/headless_input.cpp) is
// browser-input-focus's.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "base/json.h"
#include "base/ref_counted.h"
#include "browser/page.h"
#include "layout/layout_json.h"

namespace web::gfx {
class Bitmap;
}

namespace web::browser {

class Frame;

struct HeadlessOptions : PageSettings {
  bool fullPage = false;
  layout::LayoutJsonOptions layoutJson;
};

class HeadlessRenderer final : public PageClient {
 public:
  explicit HeadlessRenderer(const HeadlessOptions&);
  ~HeadlessRenderer() override;

  // Resolves relative file paths against the cwd, navigates and runs the loop until the load event (or failure,
  // or the global timeout). False with `error` when the URL is invalid or the load failed.
  bool load(const std::string& urlOrPath, std::string* error);
  bool waitUntilSettled();  // ARCHITECTURE.md §8.5; false on timeout
  RefPtr<gfx::Bitmap> renderBitmap();  // viewport (or full page) x DSF
  bool writePNG(const std::string& path);
  JsonValue layoutJson();  // layout::dumpLayoutJson for the main frame (child frames nested)
  // Real in wave 0: load the page (default about:blank), inject tests/bindings/harness.js, run the file after the
  // load event, drain microtasks and virtual timers, collect PASS/FAIL lines; false on any FAIL or zero tests.
  bool runScriptTest(const std::string& jsPath, std::string& output);
  // --probe: evaluate a function body after settle (awaiting a returned Promise) and return its JSON result.
  std::optional<JsonValue> runProbe(const std::string& jsPath, std::string* error);
  // --input: dispatch synthetic pointer/key events (the JSON format chrome_ref.mjs uses), before the probe or dump.
  bool dispatchInput(const JsonValue& events, std::string* error);
  Page& page() { return *page_; }

  // Additions (w0-webapi-browser).
  bool timedOut() const { return timedOut_; }
  bool isLoaded() const { return loaded_; }
  const HeadlessOptions& options() const { return options_; }
  std::string dumpDOM();  // --dump-dom: the serialized document
  // A URL, or a path made absolute against the cwd (file: URL); nullopt when neither parses.
  static std::optional<url::URL> resolveURLOrPath(const std::string& urlOrPath);
  // Evaluates `source` as a classic script in the main frame's realm; the completion value as a string (String()
  // when not a string), nullopt when scripting is unavailable or the script threw.
  std::optional<String> evaluate(const String& source, const std::string& name);
  // Runs tasks until `done()` (true), the loop has nothing left to do (done()), or the global deadline (false).
  bool runUntil(const std::function<bool()>& done);
  // tests/bindings/harness.js: $CPP_HTML_HARNESS, an ancestor of `testPath` holding tests/bindings/harness.js (or
  // a bindings/ directory holding harness.js), else the source tree's copy.
  static std::string locateHarness(const std::string& testPath);

  // PageClient
  void consoleMessage(int level, const String& text) override;

 private:
  JsonValue dumpFrame(Frame& frame);
  HeadlessOptions options_;
  std::unique_ptr<Page> page_;
  double deadline_ = 0;  // monotonic seconds
  bool timedOut_ = false, loaded_ = false, settled_ = false;
};

}  // namespace web::browser

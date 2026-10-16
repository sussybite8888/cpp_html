// HeadlessRenderer::runScriptTest (docs/design/browser.md §6, docs/design/js.md §10): html_render --script-test.
// Owner after wave 0: browser-core.
#include <cstdlib>

#include "base/file.h"
#include "base/time.h"
#include "browser/headless.h"

namespace web::browser {

std::string HeadlessRenderer::locateHarness(const std::string& testPath) {
  if (const char* env = std::getenv("CPP_HTML_HARNESS"); env && fileExists(env)) return env;
  std::string dir = pathDirectory(absolutePath(testPath));
  for (int depth = 0; depth < 32 && !dir.empty(); ++depth) {
    std::string candidate = joinPath(dir, "tests/bindings/harness.js");
    if (fileExists(candidate)) return candidate;
    if (pathBasename(dir) == "bindings" && fileExists(joinPath(dir, "harness.js"))) return joinPath(dir, "harness.js");
    std::string parent = pathDirectory(dir);
    if (parent == dir) break;
    dir = parent;
  }
  std::string fallback = joinPath(CPP_HTML_SOURCE_DIR, "tests/bindings/harness.js");
  return fileExists(fallback) ? fallback : std::string();
}

// js.md §10: load the page (about:blank unless one was loaded), inject the harness, run the file after the load
// event, then drain microtasks and (virtual) timers until the harness reports completion. PASS/FAIL lines go to
// `output`; false on any FAIL or when zero tests ran.
bool HeadlessRenderer::runScriptTest(const std::string& jsPath, std::string& output) {
  output.clear();
  std::optional<std::string> source = readTextFile(jsPath);
  if (!source) {
    output = "FAIL cannot read " + jsPath + "\n";
    return false;
  }
  std::string harnessPath = locateHarness(jsPath);
  std::optional<std::string> harness = harnessPath.empty() ? std::nullopt : readTextFile(harnessPath);
  if (!harness) {
    output = "FAIL cannot find tests/bindings/harness.js (set CPP_HTML_HARNESS)\n";
    return false;
  }
  if (!loaded_) {
    std::string error;
    if (!load("about:blank", &error)) {
      output = "FAIL cannot load the test page: " + error + "\n";
      return false;
    }
  }
  deadline_ = monotonicNow() + options_.timeoutSeconds;
  std::string harnessURL = url::URL::fromFilePath(absolutePath(harnessPath)).serialize();
  std::string testURL = url::URL::fromFilePath(absolutePath(jsPath)).serialize();
  if (!evaluate(String::fromUtf8(*harness), harnessURL)) {
    output = "FAIL the harness did not run (JavaScript disabled or a harness error)\n";
    return false;
  }
  // An exception escaping the file's top level is reported by the realm and counted as a failure.
  if (!evaluate(String::fromUtf8(*source), testURL))
    evaluate(u"__cppHtmlHarness.uncaughtException('the test file threw at the top level');", harnessURL);
  evaluate(u"__cppHtmlHarness.fileLoaded();", harnessURL);
  auto complete = [&] {
    std::optional<String> r = evaluate(u"String(__cppHtmlHarness.isComplete())", harnessURL);
    return !r || *r == "true";
  };
  runUntil(complete);
  if (!complete()) evaluate(u"__cppHtmlHarness.timeoutRemaining();", harnessURL);
  std::optional<String> report = evaluate(u"JSON.stringify(__cppHtmlHarness.report())", harnessURL);
  std::optional<JsonValue> json = report ? JsonValue::parse(report->toUtf8()) : std::nullopt;
  if (!json || !json->isObject()) {
    output = "FAIL the harness produced no report\n";
    return false;
  }
  for (const JsonValue& line : (*json)["lines"].asArray()) output += line.asString() + "\n";
  int passed = (*json)["passed"].asInt();
  int failed = (*json)["failed"].asInt();
  output += std::to_string(passed) + " passed, " + std::to_string(failed) + " failed\n";
  if (passed + failed == 0) output += "FAIL no tests ran\n";
  return failed == 0 && passed > 0;
}

}  // namespace web::browser

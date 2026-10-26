// bindings_generator: runs the JS tests of tests/bindings/generator/js/ against the bindings generated
// from idl/*.idl and manifests/*.json (docs/design/js.md section 10 harness, WORKPLAN bindings-generator).
//
//   bindings_generator_test <harness.js> <test dir or file>...
//
// Every file gets a fresh document, runtime and realm (the [Global] TestGlobal), runs on a 64 MB engine
// thread (ARCHITECTURE.md section 6.8), drives the virtual-time event loop until the harness reports
// completion, and ends with Runtime::shutdown(), whose Release-mode CHECK requires zero live wrappers and
// zero QuickJS objects. Prints PASS/FAIL lines; exits 1 on any failure or when no test ran.
#include <pthread.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/json.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "generated/bindings_test/registry.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "test_classes.h"
#include "url/url.h"

using namespace web;

namespace {

void runOnEngineThread(const std::function<void()>& fn) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 64u << 20);
  pthread_t thread;
  auto body = [](void* p) -> void* {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
  };
  pthread_create(&thread, &attr, body, const_cast<std::function<void()>*>(&fn));
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
}

bool readFile(const std::string& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::stringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

void observeException(const js::ExceptionDetails&, void*) { ++gentest::TestGlobal::reportedErrors; }

struct FileResult {
  std::vector<std::string> lines;
  int passed = 0;
  int failed = 0;
};

FileResult runFile(const std::string& harness, const std::string& path) {
  FileResult result;
  std::string source;
  if (!readFile(path, source)) {
    result.lines.push_back("FAIL cannot read " + path);
    result.failed = 1;
    return result;
  }
  gentest::TestGlobal::reportedErrors = 0;
  // A file named *.insecure.js runs in a non-secure http: document ([SecureContext] tests).
  bool insecure = path.find(".insecure.") != std::string::npos;
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(
      std::string_view(insecure ? "http://insecure.test/page.html" : "file:///gentest/page.html")));
  doc->setCustomElementRegistry(makeRef<dom::CustomElementRegistry>());
  EventLoop& loop = doc->eventLoop();
  loop.setVirtualTime(true);
  RefPtr<gentest::TestGlobal> global = makeRef<gentest::TestGlobal>();
  bindings::registerWrapperTypes();
  js::setInterfaceInstaller(&bindings::installAll);
  {
    js::Runtime runtime(loop);
    auto realm = std::make_unique<js::Realm>(runtime, js::Realm::GlobalKind::Window, *global,
                                             static_cast<dom::ExecutionContext&>(*doc));
    js::setExceptionObserver(observeException, nullptr);
    url::URL harnessURL = url::URL::parse(std::string_view("file:///gentest/harness.js"));
    url::URL testURL = url::URL::parse(std::string_view("file:///gentest/test.js"));
    auto eval = [&](const std::string& text, const url::URL& u) {
      return js::evaluateClassicScript(*realm, String::fromUtf8(text), u, 1);
    };
    if (!eval(harness, harnessURL).ok) {
      result.lines.push_back("FAIL the harness did not run");
      result.failed = 1;
    } else {
      unsigned before = gentest::TestGlobal::reportedErrors;
      if (!eval(source, testURL).ok) {
        gentest::TestGlobal::reportedErrors = before;  // reported by the realm; counted as a harness failure
        eval("__cppHtmlHarness.uncaughtException('the test file threw at the top level');", harnessURL);
      }
      eval("__cppHtmlHarness.fileLoaded();", harnessURL);
      auto complete = [&] {
        js::ClassicScriptResult r = eval("__cppHtmlHarness.isComplete()", harnessURL);
        return !r.ok || r.value.asBoolean().value_or(false);
      };
      for (int guard = 0; guard < 200000 && !complete(); ++guard) {
        if (!loop.hasPendingWork()) break;
        if (!loop.runOneTask()) loop.waitForWork(1.0);
      }
      if (!complete()) eval("__cppHtmlHarness.timeoutRemaining();", harnessURL);
      js::ClassicScriptResult report = eval("JSON.stringify(__cppHtmlHarness.report())", harnessURL);
      std::optional<String> text = report.ok ? report.value.asString() : std::nullopt;
      std::optional<JsonValue> json = text ? JsonValue::parse(text->toUtf8()) : std::nullopt;
      if (!json || !json->isObject()) {
        result.lines.push_back("FAIL the harness produced no report");
        result.failed = 1;
      } else {
        for (const JsonValue& line : (*json)["lines"].asArray()) result.lines.push_back(line.asString());
        result.passed = (*json)["passed"].asInt();
        result.failed = (*json)["failed"].asInt();
      }
      if (gentest::TestGlobal::reportedErrors) {
        result.lines.push_back("FAIL (runner) " + std::to_string(gentest::TestGlobal::reportedErrors) +
                               " reported exception(s) the test did not take with takeReportedErrors()");
        ++result.failed;
      }
    }
    js::setExceptionObserver(nullptr, nullptr);
    realm.reset();
    runtime.shutdown();  // CHECKs zero live wrappers and zero QuickJS objects
  }
  doc->setCustomElementRegistry(nullptr);
  return result;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <harness.js> <test dir or file>...\n", argv[0]);
    return 2;
  }
  std::string harness;
  if (!readFile(argv[1], harness)) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  std::vector<std::string> files;
  for (int i = 2; i < argc; ++i) {
    std::filesystem::path p(argv[i]);
    if (std::filesystem::is_directory(p)) {
      for (const auto& e : std::filesystem::directory_iterator(p))
        if (e.path().extension() == ".js") files.push_back(e.path().string());
    } else {
      files.push_back(p.string());
    }
  }
  std::sort(files.begin(), files.end());
  int passed = 0, failed = 0;
  runOnEngineThread([&] {
    for (const std::string& f : files) {
      FileResult r = runFile(harness, f);
      std::printf("=== %s\n", f.c_str());
      for (const std::string& line : r.lines) std::printf("%s\n", line.c_str());
      passed += r.passed;
      failed += r.failed;
    }
  });
  std::printf("%d passed, %d failed\n", passed, failed);
  if (passed + failed == 0) std::printf("FAIL no tests ran\n");
  return failed == 0 && passed > 0 ? 0 : 1;
}

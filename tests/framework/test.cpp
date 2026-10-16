#include "framework/test.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <unistd.h>
#endif

namespace web::testing {

namespace {

std::vector<TestCase>& registry() {
  static std::vector<TestCase>* r = new std::vector<TestCase>();
  return *r;
}

struct State {
  bool failed = false;
  bool fatal = false;
  bool color = true;
  bool runSkipped = false;
  bool skipped = false;       // the running test hit TEST_SKIP_UNTIL
  std::string skipOwner;      // owning package of the running test's skip
  std::vector<std::string> failures;
} g_state;

bool globMatch(const char* pattern, const char* text) {
  if (*pattern == 0) return *text == 0;
  if (*pattern == '*') {
    for (const char* t = text;; ++t) {
      if (globMatch(pattern + 1, t)) return true;
      if (*t == 0) return false;
    }
  }
  if (*text == 0) return false;
  if (*pattern == '?' || *pattern == *text) return globMatch(pattern + 1, text + 1);
  return false;
}

const char* green() { return g_state.color ? "\x1b[32m" : ""; }
const char* red() { return g_state.color ? "\x1b[31m" : ""; }
const char* yellow() { return g_state.color ? "\x1b[33m" : ""; }
const char* reset() { return g_state.color ? "\x1b[0m" : ""; }

}  // namespace

void registerTest(TestCase test) { registry().push_back(std::move(test)); }

void reportFailure(const char* file, int line, const std::string& message, bool fatal) {
  g_state.failed = true;
  if (fatal) g_state.fatal = true;
  const char* base = file;
  for (const char* p = file; *p; ++p)
    if (*p == '/') base = p + 1;
  std::string text = std::string(base) + ":" + std::to_string(line) + ": " + message;
  g_state.failures.push_back(text);
  std::printf("  %s%s%s\n", red(), text.c_str(), reset());
}

bool currentTestFailed() { return g_state.failed; }

bool skipUntil(const char* ownerPackage, const char*, int) {
  if (g_state.runSkipped) return false;
  g_state.skipped = true;
  g_state.skipOwner = ownerPackage ? ownerPackage : "";
  return true;
}

int runAllTests(int argc, char** argv) {
  std::string filter = "*";
  int repeat = 1;
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--list") list = true;
    else if (arg.rfind("--filter=", 0) == 0) filter = arg.substr(9);
    else if (arg.rfind("--repeat=", 0) == 0) repeat = std::atoi(arg.c_str() + 9);
    else if (arg == "--run-skipped") g_state.runSkipped = true;
    else if (arg == "--no-color") g_state.color = false;
    else if (arg == "--help" || arg == "-h") {
      std::printf("usage: %s [--list] [--filter=GLOB] [--repeat=N] [--run-skipped] [--no-color]\n", argv[0]);
      return 0;
    }
  }
  if (!isatty(fileno(stdout))) g_state.color = false;

  std::vector<const TestCase*> selected;
  for (const TestCase& t : registry()) {
    std::string full = std::string(t.suite) + "." + t.name;
    if (globMatch(filter.c_str(), full.c_str())) selected.push_back(&t);
  }
  if (list) {
    for (const TestCase* t : selected) std::printf("%s.%s\n", t->suite, t->name);
    return 0;
  }

  int passed = 0, failed = 0;
  std::vector<std::string> failedNames;
  std::vector<std::string> skippedNames;  // "Suite.Name (until <package>)"; each test once, not per repeat
  auto start = std::chrono::steady_clock::now();
  for (int r = 0; r < repeat; ++r) {
    for (const TestCase* t : selected) {
      g_state.failed = false;
      g_state.fatal = false;
      g_state.skipped = false;
      g_state.skipOwner.clear();
      g_state.failures.clear();
      std::printf("[ RUN      ] %s.%s\n", t->suite, t->name);
      std::fflush(stdout);
      auto t0 = std::chrono::steady_clock::now();
      t->body();
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (g_state.skipped && !g_state.failed) {
        ++passed;  // a skip counts as a pass
        std::string entry = std::string(t->suite) + "." + t->name + " (until " + g_state.skipOwner + ")";
        std::printf("[  %sSKIP%s    ] %s\n", yellow(), reset(), entry.c_str());
        if (r == 0) skippedNames.push_back(entry);
      } else if (g_state.failed) {
        ++failed;
        failedNames.push_back(std::string(t->suite) + "." + t->name);
        std::printf("[  %sFAILED%s  ] %s.%s (%.0f ms)\n", red(), reset(), t->suite, t->name, ms);
      } else {
        ++passed;
        std::printf("[       %sOK%s ] %s.%s (%.0f ms)\n", green(), reset(), t->suite, t->name, ms);
      }
    }
  }
  double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf("\n%d test(s) ran (%.0f ms). %s%d passed%s", passed + failed, total, green(), passed, reset());
  if (!skippedNames.empty()) std::printf(" (%zu of them skipped)", skippedNames.size());
  if (failed) {
    std::printf(", %s%d failed%s:\n", red(), failed, reset());
    for (const auto& n : failedNames) std::printf("  %s\n", n.c_str());
  } else {
    std::printf(".\n");
  }
  if (!skippedNames.empty()) {
    std::printf("%zu test(s) skipped until their owning package lands:\n", skippedNames.size());
    for (const auto& n : skippedNames) std::printf("  SKIP %s\n", n.c_str());
  }
  if (selected.empty()) {
    std::printf("No tests matched filter '%s'.\n", filter.c_str());
    return registry().empty() ? 0 : 1;
  }
  return failed ? 1 : 0;
}

}  // namespace web::testing

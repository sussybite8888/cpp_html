// html_view: the native browser window (docs/design/browser.md §8, ARCHITECTURE.md §13 "Interactive window").
//
//   html_view [url|path] [--width N] [--height N] [--no-js] [--color-scheme light|dark|system] [--user-agent UA]
//             [--log-level error|warn|info] [--smoke [url|path] [--smoke-png out.png] [--verbose]]
//             [--bench url|path|generated:long|generated:busy [--bench-json out.json] [--bench-scenarios list]
//              [--bench-repeat N] [--bench-expect-idle] [--bench-paced] [--verbose]]
//
// Without an argument it opens about:blank with the address field focused. Keys: Cmd+L focus the address field (Enter
// loads it, a bare host gets https://, Esc cancels), Cmd+[ / Cmd+] or Alt+Left / Alt+Right back and forward, Cmd+R reload,
// Cmd+Q quit; Cmd+C / X / V / A / Z edit. The window follows the system appearance (prefers-color-scheme). `--smoke` runs
// the scripted check on an offscreen surface (no display): with a URL it renders that page for one frame and checks it is
// not blank, without one it loads, clicks, types, scrolls and navigates through built-in pages. Exit codes: 0 ok, 1 a
// failure, 2 usage. `--bench` measures frame times on the same offscreen surface (browser/interactive/bench.h): load, idle,
// hover, scroll, jump and resize, at --width x --height points (1280x800 by default) and a device scale factor of 2.
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "base/log.h"
#include "browser/engine.h"
#include "browser/interactive/bench.h"
#include "browser/interactive/interactive_window.h"
#include "browser/interactive/smoke.h"

#if CPP_HTML_ENABLE_JS
#include "js/bootstrap/bootstrap.h"
#if __has_include("bindings/bindings.h")
#include "bindings/bindings.h"
#define CPP_HTML_HAVE_BINDINGS 1
#endif
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace {

const char kUsage[] =
    "usage: html_view [url|path] [--width N] [--height N] [--no-js] [--color-scheme light|dark|system]\n"
    "                 [--user-agent UA] [--log-level error|warn|info]\n"
    "                 [--smoke [url|path] [--smoke-png out.png] [--verbose]]\n"
    "                 [--bench url|path|generated:long|generated:busy [--bench-json out.json]\n"
    "                  [--bench-scenarios load,idle,hover,scroll,jump,resize] [--bench-repeat N] [--bench-expect-idle] [--bench-paced]\n"
    "                  [--verbose]]\n";

struct Options {
  std::string url, userAgent, smokePng;
  bool bench = false, benchExpectIdle = false, benchPaced = false;
  std::string benchJson, benchScenarios;
  int benchRepeat = 1;
  int width = 1280, height = 800;
  bool noJs = false, smoke = false, verbose = false, dummyDriver = false;
  int exitAfterFrames = 0;
  std::string scheme = "system";
  int logLevel = 1;
};

struct UsageError {
  std::string message;
};

Options parseArgs(int argc, char** argv) {
  Options o;
  auto need = [&](int& i, const char* name) -> const char* {
    if (i + 1 >= argc) throw UsageError{std::string(name) + " needs a value"};
    return argv[++i];
  };
  auto number = [&](const char* text, const char* name) {
    char* end = nullptr;
    long v = std::strtol(text, &end, 10);
    if (!end || *end || v < 200 || v > 16384) throw UsageError{std::string(name) + " is a size between 200 and 16384"};
    return static_cast<int>(v);
  };
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--width") o.width = number(need(i, "--width"), "--width");
    else if (a == "--height") o.height = number(need(i, "--height"), "--height");
    else if (a == "--no-js") o.noJs = true;
    else if (a == "--user-agent") o.userAgent = need(i, "--user-agent");
    else if (a == "--color-scheme") {
      o.scheme = need(i, "--color-scheme");
      if (o.scheme != "light" && o.scheme != "dark" && o.scheme != "system") throw UsageError{"--color-scheme is light, dark or system"};
    } else if (a == "--log-level") {
      std::string v = need(i, "--log-level");
      if (v == "info") o.logLevel = 0;
      else if (v == "warn") o.logLevel = 1;
      else if (v == "error") o.logLevel = 2;
      else throw UsageError{"--log-level is error, warn or info"};
    } else if (a == "--smoke") o.smoke = true;
    else if (a == "--smoke-png") o.smokePng = need(i, "--smoke-png");
    else if (a == "--bench") {
      o.bench = true;
      o.url = need(i, "--bench");
    } else if (a == "--bench-json") o.benchJson = need(i, "--bench-json");
    else if (a == "--bench-scenarios") o.benchScenarios = need(i, "--bench-scenarios");
    else if (a == "--bench-repeat") o.benchRepeat = std::max(1, std::atoi(need(i, "--bench-repeat")));
    else if (a == "--bench-expect-idle") o.benchExpectIdle = true;
    else if (a == "--bench-paced") o.benchPaced = true;
    else if (a == "--verbose") o.verbose = true;
    else if (a == "--sdl-dummy") o.dummyDriver = true;  // the real SDL path on SDL's dummy video driver (tests, no display)
    else if (a == "--exit-after-frames") o.exitAfterFrames = std::atoi(need(i, "--exit-after-frames"));
    else if (a == "-h" || a == "--help") throw UsageError{""};
    else if (a.size() > 1 && a[0] == '-') throw UsageError{"unknown option " + a};
    else if (!o.url.empty()) throw UsageError{"unexpected extra argument " + a};
    else o.url = a;
  }
  if (!o.smoke && !o.smokePng.empty()) throw UsageError{"--smoke-png belongs to --smoke"};
  if (!o.smoke && !o.bench && o.verbose) throw UsageError{"--verbose belongs to --smoke or --bench"};
  if (o.smoke && o.bench) throw UsageError{"--smoke and --bench are separate runs"};
  if (!o.bench && (!o.benchJson.empty() || !o.benchScenarios.empty() || o.benchExpectIdle || o.benchPaced))
    throw UsageError{"the --bench-* options belong to --bench"};
  return o;
}

// The system appearance, as Chrome follows it for prefers-color-scheme: macOS keeps "Dark" in AppleInterfaceStyle and removes
// the key for light mode.
bool systemPrefersDark() {
#ifdef __APPLE__
  FILE* p = popen("defaults read -g AppleInterfaceStyle 2>/dev/null", "r");
  if (!p) return false;
  char buffer[32] = {0};
  const bool dark = std::fgets(buffer, sizeof buffer, p) && std::strncmp(buffer, "Dark", 4) == 0;
  pclose(p);
  return dark;
#else
  const char* theme = std::getenv("GTK_THEME");
  return theme && std::strstr(theme, "dark");
#endif
}

std::string executablePath(const char* argv0) {
#ifdef __APPLE__
  char buffer[4096];
  uint32_t size = sizeof buffer;
  if (_NSGetExecutablePath(buffer, &size) == 0) {
    char* real = realpath(buffer, nullptr);
    std::string out = real ? real : buffer;
    std::free(real);
    return out;
  }
#else
  char buffer[4096];
  ssize_t n = readlink("/proc/self/exe", buffer, sizeof buffer - 1);
  if (n > 0) return std::string(buffer, static_cast<size_t>(n));
#endif
  char* real = realpath(argv0, nullptr);
  std::string out = real ? real : "";
  std::free(real);
  return out;
}

#if CPP_HTML_ENABLE_JS
int gConsoleThreshold = 1;
void consoleSink(int level, const std::string& text, void*) {
  if (level >= gConsoleThreshold) std::fprintf(stderr, "%s\n", text.c_str());
}
#endif

int run(int argc, char** argv) {
  Options o;
  try {
    o = parseArgs(argc, argv);
  } catch (const UsageError& e) {
    if (!e.message.empty()) std::fprintf(stderr, "html_view: %s\n", e.message.c_str());
    std::fputs(kUsage, stderr);
    return 2;
  }
  web::setLogThreshold(o.logLevel == 0 ? web::LogLevel::Info : o.logLevel == 1 ? web::LogLevel::Warning : web::LogLevel::Error);
  web::browser::initializeEngine();
#if CPP_HTML_ENABLE_JS
  gConsoleThreshold = o.logLevel;
  web::js::bootstrap::setConsoleSink(&consoleSink, nullptr);
#if CPP_HTML_HAVE_BINDINGS
  web::bindings::initialize();
#endif
#endif

  web::browser::InteractiveOptions options;
  options.windowWidth = o.width;
  options.windowHeight = o.height;
  options.scriptingEnabled = !o.noJs;
  options.userAgent = o.userAgent;
  options.logLevel = o.logLevel;
  options.smoke = o.smoke || o.bench;
  options.dummyVideoDriver = o.dummyDriver;
  options.executablePath = options.smoke ? std::string() : executablePath(argv[0]);
  const bool dark = o.scheme == "dark" || (o.scheme == "system" && !options.smoke && systemPrefersDark());
  options.colorScheme = dark ? web::css::MediaEnvironment::ColorScheme::Dark : web::css::MediaEnvironment::ColorScheme::Light;

  if (o.scheme == "system" && !options.smoke) options.appearanceProbe = systemPrefersDark;
  web::browser::InteractiveWindow window(options);
  if (o.bench) {
    // The interactive window on an in-memory surface at 2x (a Retina display), driven through its own event loop.
    window.attachPresenter(web::browser::createOffscreenPresenter(web::gfx::IntSize(o.width, o.height), 2.0f));
    web::browser::BenchOptions bench;
    bench.url = o.url;
    bench.jsonPath = o.benchJson;
    if (!o.benchScenarios.empty()) bench.scenarios = o.benchScenarios;
    bench.repeat = o.benchRepeat;
    bench.expectIdle = o.benchExpectIdle;
    bench.paced = o.benchPaced;
    bench.verbose = o.verbose;
    return web::browser::runBench(window, bench);
  }
  if (o.smoke) {
    // The scripted check runs on an in-memory surface at 2x, as a Retina display: no window, no display needed.
    window.attachPresenter(web::browser::createOffscreenPresenter(web::gfx::IntSize(o.width > 1280 ? 1280 : o.width, o.height > 800 ? 800 : o.height), 2.0f));
    web::browser::SmokeOptions smoke;
    smoke.url = o.url;
    smoke.pngPath = o.smokePng;
    smoke.verbose = o.verbose;
    return web::browser::runSmoke(window, smoke);
  }
  std::string error;
  if (!window.createWindow(&error)) {
    std::fprintf(stderr, "html_view: %s\n", error.c_str());
    return 1;
  }
  if (!window.open(o.url, &error)) {
    std::fprintf(stderr, "html_view: %s\n", error.c_str());
    return 1;
  }
  if (o.exitAfterFrames > 0) {
    window.pumpUntil([&] { return window.stats().frames >= static_cast<uint64_t>(o.exitAfterFrames) && window.page().isLoadComplete(); }, 30);
    window.renderNow();
    std::fprintf(stderr, "html_view: %llu frames, %llu presents, dsf %.1f\n", static_cast<unsigned long long>(window.stats().frames),
                 static_cast<unsigned long long>(window.stats().presents), static_cast<double>(window.deviceScaleFactor()));
    return window.stats().presents > 0 ? 0 : 1;
  }
  return window.run();
}

struct ThreadArgs {
  int argc;
  char** argv;
  int result;
};

#ifndef __APPLE__
void* threadMain(void* p) {
  auto* args = static_cast<ThreadArgs*>(p);
  args->result = run(args->argc, args->argv);
  return nullptr;
}
#endif

}  // namespace

// ARCHITECTURE.md §2.4 / §6.8: the engine needs a 64 MB stack (js::Runtime allows 32 MB of JS stack). SDL's window and event
// loop must stay on the main thread on macOS, so there the main thread is given the stack at link time (-stack_size, see
// CMakeLists.txt); elsewhere everything runs on a 64 MB thread.
int main(int argc, char** argv) {
#ifdef __APPLE__
  return run(argc, argv);
#else
  ThreadArgs args{argc, argv, 1};
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 64u * 1024u * 1024u);
  pthread_t thread;
  if (pthread_create(&thread, &attr, &threadMain, &args) != 0) {
    pthread_attr_destroy(&attr);
    return run(argc, argv);
  }
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
  return args.result;
#endif
}

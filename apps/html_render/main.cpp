// html_render: the headless CLI (ARCHITECTURE.md §14.3, docs/design/browser.md §6). Mirrors
// tools/chrome/chrome_ref.mjs option for option so both tools dump comparable states.
//
//   html_render <url|path> [-o out.png] [--layout out.json] [--width 1280] [--height 720] [--dpr 1] [--full-page]
//               [--no-js] [--timeout 10] [--settle-ms 500] [--freeze-animations] [--color-scheme light|dark]
//               [--reduced-motion] [--style-props a,b,c] [--no-style] [--no-text] [--shadow] [--fonts] [--real-time]
//               [--user-agent UA] [--script-test test.js] [--probe probe.js --out result.json] [--input events.json]
//               [--deterministic] [--dump-dom] [--log-level error|warn|info]
//   Test-only (tools/bench_load.py): [--replay-server http://127.0.0.1:PORT] sends every http(s) request to a local
//   record/replay server; [--perf-stats out.json] writes the load's wall/CPU time and style::PerfStats.
//
// Exit codes: 0 ok, 1 load failure or failing script test, 2 usage (unknown or unimplemented option), 3 timeout
// (outputs still written). The engine runs on a thread with a 64 MB stack (ARCHITECTURE.md §2.4).
#include <pthread.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/log.h"
#include "browser/engine.h"
#include "browser/headless.h"
#include "generated/css/property_ids.h"
#include "layout/layout_json.h"
#include "loader/http/network_thread.h"
#include "style/perf_stats.h"

#if CPP_HTML_ENABLE_JS
#include "js/bootstrap/bootstrap.h"
#if __has_include("bindings/bindings.h")
#include "bindings/bindings.h"
#define CPP_HTML_HAVE_BINDINGS 1
#endif
#endif

namespace {

const char kUsage[] =
    "usage: html_render <url|path> [-o out.png] [--layout out.json] [--width N] [--height N] [--dpr N]\n"
    "       [--full-page] [--no-js] [--timeout S] [--settle-ms N] [--freeze-animations]\n"
    "       [--color-scheme light|dark] [--reduced-motion] [--style-props a,b,c] [--no-style] [--no-text]\n"
    "       [--shadow] [--fonts] [--real-time] [--user-agent UA] [--script-test test.js]\n"
    "       [--probe probe.js --out result.json] [--input events.json] [--deterministic] [--dump-dom]\n"
    "       [--log-level error|warn|info] [--replay-server URL] [--perf-stats out.json]\n";

struct Options {
  std::optional<std::string> src, png, layout, scriptTest, probe, out, input, userAgent, replayServer, perfStats;
  int width = 1280, height = 720;
  double dpr = 1, timeout = 10, settleMs = 500;
  bool fullPage = false, noJs = false, freeze = false, dark = false, reducedMotion = false, noStyle = false;
  bool noText = false, shadow = false, fonts = false, realTime = false, deterministic = false, dumpDom = false;
  std::vector<std::string> styleProps;
  int logLevel = 1;  // 0 info, 1 warn, 2 error (chrome_ref.mjs default: warn)
};

constexpr int kMaxViewportSide = 16384;
constexpr double kMaxDpr = 16;

struct UsageError {
  std::string message;
};

double parseNumber(const char* value, const char* name) {
  char* end = nullptr;
  double v = std::strtod(value, &end);
  if (!end || *end || !(v >= 0) || v > 1e9)
    throw UsageError{std::string(name) + " needs a non-negative number, got \"" + value + "\""};
  return v;
}

Options parseArgs(int argc, char** argv) {
  Options o;
  auto need = [&](int& i, const char* name) -> const char* {
    if (i + 1 >= argc) throw UsageError{std::string(name) + " needs a value"};
    return argv[++i];
  };
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "-o") o.png = need(i, "-o");
    else if (a == "--layout") o.layout = need(i, "--layout");
    else if (a == "--width") o.width = static_cast<int>(parseNumber(need(i, "--width"), "--width") + 0.5);
    else if (a == "--height") o.height = static_cast<int>(parseNumber(need(i, "--height"), "--height") + 0.5);
    else if (a == "--dpr") o.dpr = parseNumber(need(i, "--dpr"), "--dpr");
    else if (a == "--full-page") o.fullPage = true;
    else if (a == "--no-js") o.noJs = true;
    else if (a == "--timeout") o.timeout = parseNumber(need(i, "--timeout"), "--timeout");
    else if (a == "--settle-ms") o.settleMs = parseNumber(need(i, "--settle-ms"), "--settle-ms");
    else if (a == "--freeze-animations") o.freeze = true;
    else if (a == "--color-scheme") {
      std::string v = need(i, "--color-scheme");
      if (v != "light" && v != "dark") throw UsageError{"--color-scheme is light or dark"};
      o.dark = v == "dark";
    } else if (a == "--reduced-motion") o.reducedMotion = true;
    else if (a == "--style-props") {
      std::string list = need(i, "--style-props");
      size_t start = 0;
      while (start <= list.size()) {
        size_t comma = list.find(',', start);
        std::string name = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        size_t b = name.find_first_not_of(' '), e = name.find_last_not_of(' ');
        if (b != std::string::npos) o.styleProps.push_back(name.substr(b, e - b + 1));
        if (comma == std::string::npos) break;
        start = comma + 1;
      }
    } else if (a == "--no-style") o.noStyle = true;
    else if (a == "--no-text") o.noText = true;
    else if (a == "--shadow") o.shadow = true;
    else if (a == "--fonts") o.fonts = true;
    else if (a == "--real-time") o.realTime = true;
    else if (a == "--user-agent") o.userAgent = need(i, "--user-agent");
    else if (a == "--script-test") o.scriptTest = need(i, "--script-test");
    else if (a == "--probe") o.probe = need(i, "--probe");
    else if (a == "--out") o.out = need(i, "--out");
    else if (a == "--input") o.input = need(i, "--input");
    else if (a == "--deterministic") o.deterministic = true;
    else if (a == "--dump-dom") o.dumpDom = true;
    else if (a == "--replay-server") o.replayServer = need(i, "--replay-server");
    else if (a == "--perf-stats") o.perfStats = need(i, "--perf-stats");
    else if (a == "--log-level") {
      std::string v = need(i, "--log-level");
      if (v == "info") o.logLevel = 0;
      else if (v == "warn") o.logLevel = 1;
      else if (v == "error") o.logLevel = 2;
      else throw UsageError{"--log-level is error, warn or info"};
    } else if (a == "-h" || a == "--help") throw UsageError{""};
    else if (a.size() > 1 && a[0] == '-') throw UsageError{"unknown option " + a};
    else if (o.src) throw UsageError{"unexpected extra argument " + a};
    else o.src = a;
  }
  // browser.md §6: an option is never silently ignored. --script-test prints PASS/FAIL lines and nothing else.
  if (o.scriptTest && (o.probe || o.out || o.png || o.layout || o.dumpDom || o.input))
    throw UsageError{"--script-test cannot be combined with --probe, --out, -o, --layout, --dump-dom or --input"};
  if (o.probe && !o.out) throw UsageError{"--probe needs --out <result.json>"};
  if (o.out && !o.probe) throw UsageError{"--out is only used with --probe"};
  if (!o.src && !o.probe && !o.scriptTest) throw UsageError{"missing <url|path>"};
  if (o.dpr <= 0) o.dpr = 1;
  // Output bounds (Chrome's headless screenshot limit is 16384 device pixels per side); larger values would only
  // exhaust memory.
  if (o.width > kMaxViewportSide || o.height > kMaxViewportSide)
    throw UsageError{"--width and --height are at most " + std::to_string(kMaxViewportSide)};
  if (o.dpr > kMaxDpr) throw UsageError{"--dpr is at most " + std::to_string(static_cast<int>(kMaxDpr))};
  return o;
}

#if CPP_HTML_ENABLE_JS
// The bootstrap console's sink, filtered by --log-level (0 log/info/debug, 1 warn, 2 error).
void consoleSink(int level, const std::string& text, void* data) {
  int threshold = *static_cast<int*>(data);
  if (level >= threshold) std::fprintf(stderr, "%s\n", text.c_str());
}
#endif

double threadCpuMs() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

double processCpuMs() {
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
  auto ms = [](const timeval& t) { return t.tv_sec * 1000.0 + t.tv_usec / 1000.0; };
  return ms(u.ru_utime) + ms(u.ru_stime);
}

// --perf-stats: the load's costs (the counters' change since `before`), one flat JSON object.
std::string perfStatsJson(const web::style::PerfStats& before, double wallMs, double engineCpuMs, double processCpu,
                          bool settled) {
  const web::style::PerfStats& s = web::style::perfStats();
  std::string out = "{\n";
  auto num = [&out](const char* name, double v, bool last = false) {
    char buf[128];
    std::snprintf(buf, sizeof buf, "  \"%s\": %.3f%s\n", name, v, last ? "" : ",");
    out += buf;
  };
  auto count = [&out](const char* name, uint64_t v) {
    out += "  \"" + std::string(name) + "\": " + std::to_string(v) + ",\n";
  };
  num("wallMs", wallMs);
  num("engineCpuMs", engineCpuMs);
  num("processCpuMs", processCpu);
  out += std::string("  \"settled\": ") + (settled ? "true" : "false") + ",\n";
  num("recalcMs", s.recalcMs - before.recalcMs);
  num("sheetUpdateMs", s.sheetUpdateMs - before.sheetUpdateMs);
  num("layoutTreeMs", s.layoutTreeMs - before.layoutTreeMs);
  num("layoutMs", s.layoutMs - before.layoutMs);
  num("prePaintMs", s.prePaintMs - before.prePaintMs);
  num("paintMs", s.paintMs - before.paintMs);
  count("recalcs", s.recalcs - before.recalcs);
  count("forcedRecalcs", s.forcedRecalcs - before.forcedRecalcs);
  count("elementsRestyled", s.elementsRestyled - before.elementsRestyled);
  count("forcedElementsRestyled", s.forcedElementsRestyled - before.forcedElementsRestyled);
  count("maxRestyledPerForced", s.maxRestyledPerForced);
  count("pseudoResolves", s.pseudoResolves - before.pseudoResolves);
  count("pseudoSkipped", s.pseudoSkipped - before.pseudoSkipped);
  count("pseudoStylesBuilt", s.pseudoStylesBuilt - before.pseudoStylesBuilt);
  count("fontRefreshes", s.fontRefreshes - before.fontRefreshes);
  count("mpcHits", s.mpcHits - before.mpcHits);
  count("rulesConsidered", s.rulesConsidered - before.rulesConsidered);
  count("rulesMatched", s.rulesMatched - before.rulesMatched);
  count("mpcMisses", s.mpcMisses - before.mpcMisses);
  count("sheetUpdates", s.sheetUpdates - before.sheetUpdates);
  count("ruleSetBuilds", s.ruleSetBuilds - before.ruleSetBuilds);
  count("ruleSetAppends", s.ruleSetAppends - before.ruleSetAppends);
  count("rulesIndexed", s.rulesIndexed - before.rulesIndexed);
  count("sheetUpdateFullRestyles", s.sheetUpdateFullRestyles - before.sheetUpdateFullRestyles);
  count("layouts", s.layouts - before.layouts);
  count("renderingUpdates", s.renderingUpdates - before.renderingUpdates);
  num("otherMs", engineCpuMs - (s.recalcMs - before.recalcMs) - (s.sheetUpdateMs - before.sheetUpdateMs) -
                     (s.layoutTreeMs - before.layoutTreeMs) - (s.layoutMs - before.layoutMs) -
                     (s.prePaintMs - before.prePaintMs) - (s.paintMs - before.paintMs),
      true);
  return out + "}\n";
}

int run(int argc, char** argv) {
  Options o;
  try {
    o = parseArgs(argc, argv);
  } catch (const UsageError& e) {
    if (!e.message.empty()) std::fprintf(stderr, "html_render: %s\n", e.message.c_str());
    std::fputs(kUsage, stderr);
    return 2;
  }
  web::setLogThreshold(o.logLevel == 0 ? web::LogLevel::Info : o.logLevel == 1 ? web::LogLevel::Warning
                                                                               : web::LogLevel::Error);
  web::browser::initializeEngine();
#if CPP_HTML_ENABLE_JS
  static int consoleThreshold = 0;
  consoleThreshold = o.logLevel;
  web::js::bootstrap::setConsoleSink(&consoleSink, &consoleThreshold);
#if CPP_HTML_HAVE_BINDINGS
  web::bindings::initialize();
#endif
#endif

  web::browser::HeadlessOptions h;
  h.viewportWidth = o.width;
  h.viewportHeight = o.height;
  h.deviceScaleFactor = static_cast<float>(o.dpr);
  h.scriptingEnabled = !o.noJs;
  h.timeoutSeconds = o.timeout;
  // ARCHITECTURE.md §6.8: the per-task script limit is 10 s headless, but never longer than --timeout (0 would
  // mean "unlimited" to js::Runtime).
  h.scriptTimeLimitSeconds = std::clamp(o.timeout, 0.1, 10.0);
  h.settleMs = o.settleMs;
  h.freezeAnimations = o.freeze;
  h.colorScheme = o.dark ? web::css::MediaEnvironment::ColorScheme::Dark : web::css::MediaEnvironment::ColorScheme::Light;
  h.reducedMotion = o.reducedMotion;
  h.virtualTime = !o.realTime;
  h.deterministic = o.deterministic;
  if (o.userAgent) h.userAgent = *o.userAgent;
  h.fullPage = o.fullPage;
  h.layoutJson.includeStyle = !o.noStyle;
  h.layoutJson.includeText = !o.noText;
  h.layoutJson.includeShadow = o.shadow;
  h.layoutJson.includeFonts = o.fonts;
  for (const std::string& name : o.styleProps) {
    web::css::PropertyId id = web::css::propertyIdFromName(std::string_view(name));
    if (id == web::css::PropertyId::Invalid || id == web::css::PropertyId::Variable) {
      std::fprintf(stderr, "html_render: --style-props: unknown property '%s'\n%s", name.c_str(), kUsage);
      return 2;
    }
    h.layoutJson.styleProperties.push_back(id);
  }

  if (o.replayServer) web::loader::NetworkThread::setTestReplayPrefix(*o.replayServer);
  web::browser::HeadlessRenderer renderer(h);

  // --script-test: the page (default about:blank) loads first, then the file runs after its load event.
  if (o.scriptTest) {
    if (o.src) {
      std::string error;
      if (!renderer.load(*o.src, &error)) {
        std::fprintf(stderr, "html_render: %s\n", error.c_str());
        return 1;
      }
    }
    std::string output;
    bool ok = renderer.runScriptTest(*o.scriptTest, output);
    std::fputs(output.c_str(), stdout);
    std::fflush(stdout);
    return ok ? 0 : 1;
  }

  // --probe without a page runs on <name>.html next to the probe when present, else about:blank (chrome_ref.mjs).
  std::string src = o.src ? *o.src : std::string("about:blank");
  if (!o.src && o.probe) {
    std::string sibling = *o.probe;
    if (sibling.size() > 3 && sibling.compare(sibling.size() - 3, 3, ".js") == 0) {
      sibling = sibling.substr(0, sibling.size() - 3) + ".html";
      if (web::fileExists(sibling)) src = sibling;
    }
  }
  std::string error;
  const double wallStart = web::style::perfNowMs(), threadStart = threadCpuMs(), processStart = processCpuMs();
  const web::style::PerfStats statsStart = web::style::perfStats();
  if (!renderer.load(src, &error)) {
    std::fprintf(stderr, "html_render: %s\n", error.c_str());
    return 1;
  }
  bool settled = renderer.waitUntilSettled();
  if (!settled && o.logLevel <= 1) std::fprintf(stderr, "html_render: warning: settle timeout\n");
  if (o.perfStats) {
    std::string json = perfStatsJson(statsStart, web::style::perfNowMs() - wallStart, threadCpuMs() - threadStart,
                                      processCpuMs() - processStart, settled);
    if (!web::writeTextFile(*o.perfStats, json)) {
      std::fprintf(stderr, "html_render: cannot write %s\n", o.perfStats->c_str());
      return 1;
    }
  }

  if (o.input) {
    std::optional<std::string> text = web::readTextFile(*o.input);
    std::optional<web::JsonValue> events = text ? web::JsonValue::parse(*text, &error) : std::nullopt;
    if (!events || !events->isArray()) {
      std::fprintf(stderr, "html_render: --input: cannot read a JSON array from %s %s\n", o.input->c_str(),
                   error.c_str());
      return 2;
    }
    if (!renderer.dispatchInput(*events, &error)) {
      std::fprintf(stderr, "html_render: %s\n", error.c_str());
      return 2;
    }
    renderer.waitUntilSettled();
  }

  int code = renderer.timedOut() ? 3 : 0;
  if (o.probe) {
    bool timedOutBefore = renderer.timedOut();
    std::optional<web::JsonValue> result = renderer.runProbe(*o.probe, &error);
    if (!result) {
      std::fprintf(stderr, "html_render: %s\n", error.c_str());
      code = renderer.timedOut() && !timedOutBefore ? 3 : 1;  // a probe that never settles is a timeout
    } else if (!web::writeTextFile(*o.out, result->serialize(2) + "\n")) {
      std::fprintf(stderr, "html_render: cannot write %s\n", o.out->c_str());
      code = 1;
    }
  }
  if (o.layout) {
    web::JsonValue json = renderer.layoutJson();
    if (!web::writeTextFile(*o.layout, web::layout::serializeLayoutJson(json) + "\n")) {
      std::fprintf(stderr, "html_render: cannot write %s\n", o.layout->c_str());
      code = 1;
    }
  }
  if (o.png && !renderer.writePNG(*o.png)) {
    std::fprintf(stderr, "html_render: cannot write %s\n", o.png->c_str());
    code = 1;
  }
  if (o.dumpDom) {
    std::string dom = renderer.dumpDOM();
    std::fwrite(dom.data(), 1, dom.size(), stdout);
    std::fputc('\n', stdout);
  }
  std::fflush(stdout);
  if (code == 0 && renderer.timedOut()) code = 3;
  return code;
}

struct ThreadArgs {
  int argc;
  char** argv;
  int result;
};

void* threadMain(void* p) {
  auto* args = static_cast<ThreadArgs*>(p);
  args->result = run(args->argc, args->argv);
  return nullptr;
}

}  // namespace

// The hard bound behind --timeout (ARCHITECTURE.md §14.3: a timeout exits 3). The loop checks its deadline
// between tasks, but a single task that never yields (an endless microtask chain, a layout that does not finish)
// would hang forever, so a watchdog ends the process once every phase's budget plus a grace period has passed.
// The budget is one --timeout per phase (load and settle; --input; --script-test; --probe, which gets 30 s
// extra like chrome_ref.mjs) and the grace max(30 s, --timeout) leaves room to write outputs after a timeout.
void startWatchdog(int argc, char** argv) {
  double timeout = 10;
  int phases = 1;
  double extra = 0;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--timeout" && i + 1 < argc) timeout = std::strtod(argv[i + 1], nullptr);
    else if (a == "--input" || a == "--script-test") ++phases;
    else if (a == "--probe") ++phases, extra = 30;
  }
  if (!(timeout >= 0) || timeout > 1e9) return;  // parseArgs reports the usage error
  double seconds = phases * timeout + extra + std::max(30.0, timeout);
  std::thread([seconds] {
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    const char message[] = "html_render: timeout: the engine did not return (watchdog)\n";
    ssize_t ignored = write(2, message, sizeof message - 1);
    (void)ignored;
    _exit(3);
  }).detach();
}

int main(int argc, char** argv) {
  startWatchdog(argc, argv);
  // ARCHITECTURE.md §2.4 / §6.8: the engine thread has a 64 MB stack (js::Runtime allows 32 MB of JS stack).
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
}

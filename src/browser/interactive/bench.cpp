// html_view --bench (see bench.h).
#include "browser/interactive/bench.h"

#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/time.h"
#include "browser/frame.h"
#include "browser/interactive/interactive_window.h"
#include "browser/interactive/threaded_window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "layout/cssom_view.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

namespace {

using FrameTimes = InteractiveWindow::FrameTimes;

double cpuSeconds() {
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
}

// A long article: headings, paragraphs with links (a:hover changes the underline), a list and a table every few sections.
constexpr double kVsync = 1.0 / 60.0;

std::string generatedLongPage(bool busy) {
  static const char* kWords[] = {"lorem", "ipsum", "dolor", "sit", "amet", "consectetur", "adipiscing", "elit", "sed", "do",
                                 "eiusmod", "tempor", "incididunt", "ut", "labore", "et", "dolore", "magna", "aliqua", "enim",
                                 "ad", "minim", "veniam", "quis", "nostrud", "exercitation", "ullamco", "laboris", "nisi", "aliquip"};
  std::string html =
      "<!doctype html><meta charset=utf-8><title>Long text</title><style>"
      "body{font:16px/1.5 Georgia,serif;margin:0;color:#202122}"
      "main{max-width:820px;margin:0 auto;padding:24px}"
      "a{color:#0645ad;text-decoration:none}a:hover{text-decoration:underline;color:#0b0080}"
      "h2{border-bottom:1px solid #a2a9b1;font-weight:normal}"
      "table{border-collapse:collapse}td,th{border:1px solid #c8ccd1;padding:4px 8px}"
      // Animations that end, and one that display: none keeps from running: an idle page renders no frame after them.
      "@keyframes in{from{opacity:.2}}h1{animation:in .1s}h2{animation:in 60ms 2 forwards}.gone{display:none;animation:in 1s infinite}"
      "</style><main><h1>A long article</h1><div class=gone></div>";
  unsigned seed = 1;
  auto next = [&seed] { return seed = seed * 1103515245u + 12345u, (seed >> 16) & 0x7fff; };
  for (int section = 0; section < 40; ++section) {
    html += "<h2 id=s" + std::to_string(section) + ">Section " + std::to_string(section + 1) + "</h2>";
    for (int p = 0; p < 8; ++p) {
      html += "<p>";
      for (int w = 0; w < 90; ++w) {
        const char* word = kWords[next() % 30];
        if (next() % 23 == 0) html += std::string("<a href=\"#s") + std::to_string(next() % 40) + "\">" + word + "</a> ";
        else html += std::string(word) + " ";
      }
      html += "</p>";
    }
    if (section % 5 == 2) {
      html += "<ul>";
      for (int i = 0; i < 6; ++i) html += "<li><a href=\"#s" + std::to_string(i) + "\">Item " + std::to_string(i + 1) + "</a> of the list</li>";
      html += "</ul><table><tr><th>Name</th><th>Value</th><th>Notes</th></tr>";
      for (int i = 0; i < 5; ++i) html += "<tr><td>Row " + std::to_string(i) + "</td><td>" + std::to_string(next() % 1000) + "</td><td>tempor incididunt</td></tr>";
      html += "</table>";
    }
  }
  html += "</main>";
  // Scrolling while the page is busy: a script that keeps the engine thread 300 ms out of every 500 ms.
  if (busy) html += "<script>setInterval(() => { const end = performance.now() + 300; while (performance.now() < end) {} }, 500);</script>";
  return html;
}

double percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  const double rank = p / 100.0 * static_cast<double>(v.size() - 1);
  const size_t lo = static_cast<size_t>(std::floor(rank)), hi = static_cast<size_t>(std::ceil(rank));
  return v[lo] + (v[hi] - v[lo]) * (rank - static_cast<double>(lo));
}

struct Phase {
  const char* name;
  double (*get)(const FrameTimes&);
};
const Phase kPhases[] = {
    {"input", [](const FrameTimes& t) { return t.input; }},
    {"tasks", [](const FrameTimes& t) { return t.tasks; }},
    {"script", [](const FrameTimes& t) { return t.page.script; }},
    {"style", [](const FrameTimes& t) { return t.page.style; }},
    {"layout", [](const FrameTimes& t) { return t.page.layout; }},
    {"prepaint", [](const FrameTimes& t) { return t.page.prePaint; }},
    {"paint", [](const FrameTimes& t) { return t.page.paint; }},
    {"damage", [](const FrameTimes& t) { return t.damage; }},
    {"raster", [](const FrameTimes& t) { return t.raster; }},
    {"upload", [](const FrameTimes& t) { return t.upload; }},
    {"present", [](const FrameTimes& t) { return t.present + t.strip; }},
};

struct Scenario {
  std::string name;
  std::vector<FrameTimes> frames;
  std::vector<std::pair<uint32_t, double>> wheels;  // wheel event id (SDL timestamp) and the time it arrived
  std::vector<std::pair<double, double>> paced;     // the arrival times of the first and last wheel event of each paced run
  double wallMs = 0, cpuMs = 0;
  double firstFrameMs = -1, loadMs = -1;  // load only
  uint64_t repaintDifference = 0, cullDifference = 0;
  uint64_t warmPaints = 0, warmTiles = 0;   // warm: full paints and tiles the engine did for a scroll over rasterized tiles
  uint64_t engineWheels = 0;                 // wheels the compositor sent to the engine (a main-thread scrolling reason)
  std::string engineWheelReason;             // the last such reason
  bool repaintChecked = false;
  int steps = 0;
};

// Whole-frame percentiles and per-frame sums of one scenario, and the latency, vsync and checkerboard figures of its scrolls.
// With a compositor (html_view's two threads) the frame percentiles are the compositor's frames (what it spends per frame it
// presents) and the engine's frames (rendering updates and commits) get their own; the phase columns are averaged over the
// engine's frames, but for the compositor's own `upload` (applying commits) and `present` (drawing) per presented frame.
struct Summary {
  double p50 = 0, p95 = 0, max = 0, items = 0, raster = 0, upload = 0;
  size_t engineFrames = 0, compositorFrames = 0;
  double engineP50 = 0, engineP95 = 0, engineMax = 0;
  uint64_t tiles = 0, paints = 0, scrollOnlyTiles = 0, scrollOnlyPaints = 0;
  double latencyP50 = 0, latencyP95 = 0, latencyMax = 0;  // ms from a wheel event's arrival to the present that shows it
  int unpresentedWheels = 0;                              // wheel events no presented frame reflects
  double vsyncHit = -1;                                   // share of the paced scrolls' vsync intervals with a present (-1: none)
  double checkerMean = 0, checkerMax = 0;                 // share of the viewport without content, per presented frame
  Summary(const Scenario& s, double viewportPixels) {
    std::vector<double> totals, engine;
    std::vector<const FrameTimes*> presented;
    for (const FrameTimes& t : s.frames) {
      if (t.compositorFrame) ++compositorFrames;
      else {
        ++engineFrames;
        engine.push_back(t.total());
        tiles += t.tiles, paints += t.paints;
        if (t.scrollOnly) scrollOnlyTiles += t.tiles, scrollOnlyPaints += t.paints;
      }
      items += static_cast<double>(t.items), raster += static_cast<double>(t.rasterPixels), upload += static_cast<double>(t.uploadedPixels);
      if (t.presentedAt > 0) presented.push_back(&t);
    }
    for (const FrameTimes& t : s.frames)
      if (t.compositorFrame || !compositorFrames) totals.push_back(t.total());
    p50 = percentile(totals, 50), p95 = percentile(totals, 95);
    max = totals.empty() ? 0.0 : *std::max_element(totals.begin(), totals.end());
    engineP50 = percentile(engine, 50), engineP95 = percentile(engine, 95);
    engineMax = engine.empty() ? 0.0 : *std::max_element(engine.begin(), engine.end());
    std::sort(presented.begin(), presented.end(), [](const FrameTimes* a, const FrameTimes* b) { return a->presentedAt < b->presentedAt; });
    std::vector<double> latencies;
    for (const auto& [id, arrived] : s.wheels) {
      auto shown = std::find_if(presented.begin(), presented.end(), [&](const FrameTimes* t) { return t->wheelId >= id && t->presentedAt >= arrived; });
      if (shown == presented.end()) ++unpresentedWheels;
      else latencies.push_back(((*shown)->presentedAt - arrived) * 1000.0);
    }
    latencyP50 = percentile(latencies, 50), latencyP95 = percentile(latencies, 95);
    latencyMax = latencies.empty() ? 0.0 : *std::max_element(latencies.begin(), latencies.end());
    // A paced run spans the intervals from its first wheel event to one interval after its last.
    int intervals = 0, hits = 0;
    for (const auto& [first, last] : s.paced) {
      for (double t = first; t < last + kVsync - 1e-9; t += kVsync, ++intervals)
        hits += std::any_of(presented.begin(), presented.end(), [&](const FrameTimes* f) { return f->presentedAt >= t && f->presentedAt < t + kVsync; });
    }
    if (intervals) vsyncHit = static_cast<double>(hits) / intervals;
    for (const FrameTimes* t : presented) {
      const double share = viewportPixels > 0 ? static_cast<double>(t->checkerboard) / viewportPixels : 0;
      checkerMean += share / static_cast<double>(presented.size());
      checkerMax = std::max(checkerMax, share);
    }
  }
};

struct Runner {
  ThreadedWindow& w;
  OffscreenPresenter& off;
  const BenchOptions& options;
  std::vector<Scenario> done;
  Scenario* current = nullptr;
  double wallStart = 0, cpuStart = 0;
  uint64_t engineWheelsStart = 0;
  bool failed = false;
  uint32_t wheelIds = 0;
  uint32_t presentedWheel = 0;   // the newest wheel event a presented frame reflects (framesMutex)
  gfx::IntSize window = off.windowSize();  // points, before the resize scenario

  ThreadedWindow::EngineStatus status() { return w.engineStatus(); }
  std::mutex framesMutex;   // frames come from both threads

  void begin(Scenario& s) {
    current = &s;
    wallStart = monotonicNow();
    cpuStart = cpuSeconds();
    engineWheelsStart = w.compositor().mainThreadWheels();
  }
  void pause() {
    if (!current) return;
    current->wallMs += (monotonicNow() - wallStart) * 1000.0;
    current->cpuMs += (cpuSeconds() - cpuStart) * 1000.0;
    if (w.compositor().mainThreadWheels() > engineWheelsStart) {
      current->engineWheels += w.compositor().mainThreadWheels() - engineWheelsStart;
      current->engineWheelReason = w.compositor().lastMainThreadReason();
    }
    current = nullptr;
  }
  // The page area of the last presented frame (UI thread).
  RefPtr<gfx::Bitmap> presentedPage() {
    const compositor::Commit& c = w.compositor().lastCommit();
    const gfx::IntSize out = off.outputSize();
    const std::vector<uint8_t>& px = off.pixels();
    if (px.size() != static_cast<size_t>(out.width) * out.height * 4 || out.width < c.viewportPixels.width || out.height < c.stripPixels + c.viewportPixels.height)
      return nullptr;
    std::vector<uint8_t> rows(static_cast<size_t>(c.viewportPixels.width) * c.viewportPixels.height * 4);
    const size_t row = static_cast<size_t>(c.viewportPixels.width) * 4;
    for (int y = 0; y < c.viewportPixels.height; ++y)
      std::memcpy(rows.data() + y * row, px.data() + static_cast<size_t>(c.stripPixels + y) * out.width * 4, row);
    return makeRef<gfx::Bitmap>(c.viewportPixels.width, c.viewportPixels.height, std::move(rows));
  }

  // After the scroll settles and the engine caught up, the composed frame must equal a full repaint at that offset, and the
  // culled recording must paint what an unculled paint does (compositor.md §3 "Exactness").
  void check(Scenario& s, const char* after) {
    // The engine holds its tasks and frames so the frame shown is the last commit's (a page that animates would commit
    // again); a task that changed the page after that commit means settling again.
    for (int attempt = 0;; ++attempt) {
      settle();
      bool current = false;
      w.runOnEngine([&](InteractiveWindow& e) {
        e.holdFrames(true);
        current = e.paintCurrent();
      });
      if (current || attempt == 4) break;
      w.runOnEngine([](InteractiveWindow& e) { e.holdFrames(false); });
    }
    w.runLoop([&] { return w.drawn(); }, 2.0);
    gfx::IntRect where;
    RefPtr<gfx::Bitmap> presented = w.compositor().isSettled() ? presentedPage() : nullptr;
    if (!presented) std::fprintf(stderr, "bench: the compositor did not settle after %s\n", after);
    uint64_t diff = 0, cull = 0;
    gfx::IntRect cullWhere;
    w.runOnEngine([&](InteractiveWindow& e) {
      diff = e.fullRepaintDifference(presented, &where);
      cull = e.cullDifference(&cullWhere);
      e.holdFrames(false);
    });
    settle();
    s.repaintChecked = true;
    s.repaintDifference += diff;
    if (diff) {
      failed = true;
      std::fprintf(stderr, "bench: FAIL: the surface differs from a full repaint in %llu pixels after %s (device px %d,%d %dx%d, scrollY %d)\n",
                   static_cast<unsigned long long>(diff), after, where.x, where.y, where.width, where.height, scrollY());
    }
    where = cullWhere;
    s.cullDifference += cull;
    if (cull) {
      failed = true;
      std::fprintf(stderr, "bench: FAIL: the viewport-culled paint differs from an unculled one in %llu pixels after %s (device px %d,%d %dx%d, scrollY %d)\n",
                   static_cast<unsigned long long>(cull), after, where.x, where.y, where.width, where.height, scrollY());
    }
  }

  // --- events, queued for run()'s loop ------------------------------------------------------------------------------------
  void push(const SDL_Event& e) { off.pushEvent(e); }
  // A wheel event arriving at `due` (now when 0); its SDL timestamp identifies it in the frames that reflect it.
  void wheel(float dy, int x, int y, double due = 0) {
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.preciseY = dy;
    e.wheel.y = static_cast<int>(dy);
    e.wheel.mouseX = x;
    e.wheel.mouseY = y;
    e.wheel.timestamp = ++wheelIds;
    if (current) current->wheels.emplace_back(e.wheel.timestamp, due > 0 ? due : monotonicNow());
    if (due > 0) off.pushEventAt(e, due);
    else push(e);
  }
  void motion(int x, int y) {
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = x;
    e.motion.y = y;
    push(e);
  }
  void key(SDL_Scancode sc, SDL_Keycode sym) {
    SDL_Event e{};
    e.type = SDL_KEYDOWN;
    e.key.keysym.scancode = sc;
    e.key.keysym.sym = sym;
    push(e);
    e.type = SDL_KEYUP;
    push(e);
  }

  // Runs the loops until the queued input has been handled on both threads, the engine has nothing to render and the
  // compositor shows its last commit, settled (an animated scroll or a transition runs to its end); a page that keeps
  // animating stops after half a second.
  void settle() {
    const double start = monotonicNow();
    w.runLoop([&] { return off.pendingEvents() == 0 && (w.idle() || monotonicNow() - start > 0.5); }, 3.0);
  }
  // Until the page is quiet: loaded, nothing in flight, no frame pending.
  bool quiesce(double seconds) {
    return w.runLoop([&] {
      const ThreadedWindow::EngineStatus st = status();
      return st.loadComplete && st.networkIdle && w.idle();
    }, seconds);
  }
  int scrollY() { return static_cast<int>(status().scroll.y); }

  bool wants(const char* name) const {
    const std::string& list = options.scenarios;
    size_t start = 0;
    while (start <= list.size()) {
      size_t end = list.find(',', start);
      if (end == std::string::npos) end = list.size();
      if (list.compare(start, end - start, name) == 0) return true;
      start = end + 1;
    }
    return false;
  }

  // --- scenarios ----------------------------------------------------------------------------------------------------------
  void observe(const FrameTimes& t) {
    std::lock_guard<std::mutex> l(framesMutex);
    if (t.presentedAt > 0) presentedWheel = std::max(presentedWheel, t.wheelId);
    if (current) current->frames.push_back(t);
    if (options.verbose) report(t);
  }

  bool load(const std::string& target) {
    Scenario s{"load"};
    const double opened = monotonicNow();
    const uint64_t failuresBefore = status().failurePages;
    std::atomic<bool> rendered{false};
    begin(s);
    bool opening = false;
    std::string error;
    w.setFrameObserver([&](const FrameTimes& t) {
      observe(t);
      // The first engine frame with the page's content (the window opens on about:blank).
      if (!t.compositorFrame && t.items > 2 && opening) {
        if (!rendered.exchange(true)) s.firstFrameMs = (monotonicNow() - opened) * 1000.0;
      }
    });
    bool openedOk = false;
    w.runOnEngine([&](InteractiveWindow& e) {
      openedOk = e.open(target, &error);
      opening = true;
    });
    if (!openedOk) {
      std::fprintf(stderr, "bench: cannot open %s: %s\n", target.c_str(), error.c_str());
      return false;
    }
    const bool loaded = w.runLoop([&] { return status().loadComplete; }, 60);
    s.loadMs = (monotonicNow() - opened) * 1000.0;
    quiesce(15);
    pause();
    w.setFrameObserver([this](const FrameTimes& t) { observe(t); });
    done.push_back(std::move(s));
    // A failed navigation shows html_view's error page, which loads fine: count it as the failure it is.
    if (!loaded || status().loadFailed || status().failurePages > failuresBefore || !rendered) {
      std::fprintf(stderr, "bench: %s did not load%s\n", target.c_str(), loaded && !rendered ? " (no frame rendered)" : "");
      return false;
    }
    // What the page does a moment after its load (late images, fonts, timers) is not idle time yet.
    w.runLoop(nullptr, 1.0);
    quiesce(5);
    return true;
  }

  void idle() {
    Scenario s{"idle"};
    begin(s);
    w.runLoop(nullptr, 2.0);
    pause();
    done.push_back(std::move(s));
  }

  // The centres of the links in the viewport (window points), at most `count`, spread over the ones there are (engine thread).
  std::vector<std::pair<int, int>> linkPoints(size_t count) {
    std::vector<std::pair<int, int>> out;
    w.runOnEngine([&](InteractiveWindow& e) { out = linkPoints(e, count); });
    return out;
  }
  static std::vector<std::pair<int, int>> linkPoints(InteractiveWindow& w, size_t count) {
    std::vector<std::pair<int, int>> all;
    const gfx::IntSize viewport = w.viewportSize();
    dom::Document* doc = w.page().mainFrame().document();
    for (dom::Node* n = doc; n; n = dom::NodeTraversal::next(*n)) {
      if (!n->isElementNode()) continue;
      auto& e = static_cast<dom::Element&>(*n);
      if (e.localName() != "a" || !e.hasAttribute(dom::QualifiedName::attribute(AtomicString("href")))) continue;
      RefPtr<dom::DOMRect> r = layout::getBoundingClientRect(e);
      if (!r || r->width() < 4 || r->height() < 4) continue;
      const double x = r->x() + r->width() / 2, y = r->y() + r->height() / 2;
      if (x < 1 || y < 1 || x >= viewport.width - 1 || y >= viewport.height - 1) continue;
      all.emplace_back(static_cast<int>(x), static_cast<int>(y + AddressStrip::kHeight));
    }
    std::vector<std::pair<int, int>> out;
    if (all.empty()) {  // no links in view: a diagonal across the page
      for (size_t i = 0; i < count; ++i)
        out.emplace_back(static_cast<int>(40 + (viewport.width - 80) * i / count), static_cast<int>(AddressStrip::kHeight + 40 + (viewport.height - 80) * i / count));
      return out;
    }
    for (size_t i = 0; i < count; ++i) out.push_back(all[(i * all.size() / count + i / all.size()) % all.size()]);
    return out;
  }

  void hover(Scenario& s) {
    std::vector<std::pair<int, int>> points = linkPoints(20);
    begin(s);
    for (const auto& [x, y] : points) {
      motion(x, y);
      settle();
      ++s.steps;
    }
    pause();
    check(s, "hovering");
  }

  void scroll(Scenario& s) {
    const gfx::IntSize viewport = status().viewport;
    const int x = viewport.width / 2, y = static_cast<int>(AddressStrip::kHeight) + viewport.height / 2;
    motion(x, y);
    settle();
    for (const float sign : {1.0f, -1.0f}) {
      begin(s);
      if (options.paced) {
        // A trackpad's events come at the display's rate whatever the window is doing: they queue while it is busy.
        const double first = monotonicNow() + 0.01;
        for (int i = 0; i < 40; ++i, ++s.steps) {
          wheel(-9.5f * sign, x, y, first + i * kVsync);
          wheel(-0.5f * sign, x, y, first + i * kVsync);
        }
        s.paced.emplace_back(first, first + 39 * kVsync);
        // Until the last step is presented too, by the compositor or (a wheel the engine scrolls) the engine's commit: the loop
        // stopped once it was taken, and its present came only with the check, a second later, or never, which showed as the
        // largest latency of every page. A step that moves nothing (the end of the page) is never presented: a second at most.
        w.runLoop([&] { return off.pendingEvents() == 0 && !w.compositor().needsDraw(); }, 30.0);
        w.runLoop([&] {
          std::lock_guard<std::mutex> l(framesMutex);
          return presentedWheel >= wheelIds && !w.compositor().needsDraw();
        }, 1.0);
      } else {
        // 100 CSS px a step as two trackpad deltas (fractional SDL values are pixels at 10 px a unit, applied at once).
        for (int i = 0; i < 40; ++i, ++s.steps) {
          wheel(-9.5f * sign, x, y);
          wheel(-0.5f * sign, x, y);
          settle();
        }
      }
      pause();
      check(s, sign > 0 ? "scrolling down" : "scrolling up");
    }
  }

  void jump(Scenario& s) {
    begin(s);
    key(SDL_SCANCODE_END, SDLK_END);
    settle();
    ++s.steps;
    pause();
    check(s, "the End key");
    // Back to the top for whatever runs next (not measured).
    key(SDL_SCANCODE_HOME, SDLK_HOME);
    settle();
  }

  // A scroll the compositor can do entirely from tiles it holds (html_view_bench): after a warm-up pass over the same range,
  // the engine's frames that take the scroll must paint nothing and rasterize nothing again (compositor.md §5).
  void warmScroll() {
    Scenario s{"warm"};
    const gfx::IntSize viewport = status().viewport;
    // In the page's left margin: the hover state that follows a scroll (Blink's fake mouse move) changes no style there.
    const int x = 6, y = static_cast<int>(AddressStrip::kHeight) + viewport.height / 2;
    motion(x, y);
    settle();
    w.runLoop(nullptr, 0.2);
    settle();
    auto pass = [&](bool measure) {
      for (const float sign : {1.0f, -1.0f})
        for (int i = 0; i < 6; ++i) {
          wheel(-10.0f * sign + 0.25f * sign, x, y);
          settle();
          if (measure) ++s.steps;
        }
    };
    pass(false);
    begin(s);
    pass(true);
    pause();
    check(s, "the warm scroll");
    const Summary m(s, viewportPixels());
    s.warmPaints = m.scrollOnlyPaints, s.warmTiles = m.scrollOnlyTiles;
    if (m.scrollOnlyPaints || m.scrollOnlyTiles) {
      failed = true;
      std::fprintf(stderr, "bench: FAIL: scroll-only frames over rasterized tiles painted %llu times and rasterized %llu tiles\n",
                   static_cast<unsigned long long>(m.scrollOnlyPaints), static_cast<unsigned long long>(m.scrollOnlyTiles));
    }
    done.push_back(std::move(s));
  }

  void resize() {
    Scenario s{"resize"};
    const gfx::IntSize was = off.windowSize();
    begin(s);
    off.resizeWindow(gfx::IntSize(std::max(320, was.width - 180), std::max(240, was.height - 100)));   // read on the UI thread
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
    push(e);
    settle();
    ++s.steps;
    pause();
    check(s, "resizing");
    done.push_back(std::move(s));
  }

  // --- output -------------------------------------------------------------------------------------------------------------
  void report(const FrameTimes& t) {
    std::fprintf(stderr, "frame %7.2f ms:", t.total());
    for (const Phase& p : kPhases) std::fprintf(stderr, " %s %.2f", p.name, p.get(t));
    std::fprintf(stderr, " | items %zu raster %llu px upload %llu px%s%s wheel %u checker %lld\n", t.items, static_cast<unsigned long long>(t.rasterPixels),
                 static_cast<unsigned long long>(t.uploadedPixels), t.scrollBlit ? " blit" : "", t.fullRaster ? " full" : "", t.wheelId,
                 static_cast<long long>(t.checkerboard));
  }

  double viewportPixels() {
    const ThreadedWindow::EngineStatus st = status();
    return static_cast<double>(st.viewport.width) * st.viewport.height * st.deviceScaleFactor * st.deviceScaleFactor;
  }

  void print(const std::string& url) {
    std::printf("html_view --bench %s (%dx%d points, dsf %.0f)%s%s\n", url.c_str(), window.width, window.height,
                static_cast<double>(status().deviceScaleFactor), w.compositor().isLayered() ? "" : ", flat: ",
                w.compositor().isLayered() ? "" : w.compositor().flatReason().c_str());
    std::printf("%-7s %6s %8s %8s %7s %7s %7s |", "scenario", "frames", "wall ms", "cpu ms", "p50", "p95", "max");
    for (const Phase& p : kPhases) std::printf(" %8s", p.name);
    std::printf(" | %7s %9s %9s\n", "items", "raster px", "upload px");
    for (const Scenario& s : done) {
      const Summary m(s, viewportPixels());
      std::printf("%-8s %6zu %8.0f %8.0f %7.2f %7.2f %7.2f |", s.name.c_str(), s.frames.size(), s.wallMs, s.cpuMs, m.p50, m.p95, m.max);
      for (const Phase& p : kPhases) {
        double sum = 0;
        for (const FrameTimes& t : s.frames) sum += p.get(t);
        std::printf(" %8.2f", s.frames.empty() ? 0.0 : sum / static_cast<double>(s.frames.size()));
      }
      const double n = std::max<double>(1, static_cast<double>(s.frames.size()));
      std::printf(" | %7.0f %9.0f %9.0f", m.items / n, m.raster / n, m.upload / n);
      if (s.name == "load") std::printf("  first frame %.0f ms, load event %.0f ms", s.firstFrameMs, s.loadMs);
      if (m.compositorFrames)
        std::printf("  engine frames %zu p50/p95/max %.2f/%.2f/%.2f, paints %llu, tiles %llu", m.engineFrames, m.engineP50, m.engineP95, m.engineMax,
                    static_cast<unsigned long long>(m.paints), static_cast<unsigned long long>(m.tiles));
      if (s.repaintChecked)
        std::printf("  repaint diff %llu cull diff %llu", static_cast<unsigned long long>(s.repaintDifference), static_cast<unsigned long long>(s.cullDifference));
      if (!s.wheels.empty())
        std::printf("  wheel-to-present p50/p95/max %.1f/%.1f/%.1f ms (%d unshown), checkerboard mean/max %.2f/%.2f%%", m.latencyP50, m.latencyP95,
                    m.latencyMax, m.unpresentedWheels, m.checkerMean * 100, m.checkerMax * 100);
      if (m.vsyncHit >= 0) std::printf(", vsync hit %.1f%%", m.vsyncHit * 100);
      if (s.engineWheels)
        std::printf(", %llu wheels scrolled by the engine (%s)", static_cast<unsigned long long>(s.engineWheels), s.engineWheelReason.c_str());
      std::printf("\n");
    }
    std::printf("(phase columns: mean ms per engine frame, upload and present per compositor frame; p50/p95/max: the compositor's time per "
                "presented frame; engine frames: input + tasks + rendering update + layers, raster and commit)\n");
  }

  bool writeJson(const std::string& path, const std::string& url) {
    std::string j = "{\"url\":\"";
    for (char c : url) j += (c == '"' || c == '\\') ? std::string("\\") + c : std::string(1, c);
    char buf[256];
    std::snprintf(buf, sizeof buf, "\",\"width\":%d,\"height\":%d,\"dsf\":%.2f,\"scenarios\":[", window.width, window.height,
                  static_cast<double>(status().deviceScaleFactor));
    j += buf;
    for (size_t i = 0; i < done.size(); ++i) {
      const Scenario& s = done[i];
      const Summary m(s, viewportPixels());
      std::snprintf(buf, sizeof buf, "%s{\"name\":\"%s\",\"frames\":%zu,\"steps\":%d,\"wall_ms\":%.3f,\"cpu_ms\":%.3f,\"p50\":%.3f,\"p95\":%.3f,\"max\":%.3f",
                    i ? "," : "", s.name.c_str(), s.frames.size(), s.steps, s.wallMs, s.cpuMs, m.p50, m.p95, m.max);
      j += buf;
      if (s.name == "load") {
        std::snprintf(buf, sizeof buf, ",\"first_frame_ms\":%.3f,\"load_event_ms\":%.3f", s.firstFrameMs, s.loadMs);
        j += buf;
      }
      if (s.repaintChecked) {
        std::snprintf(buf, sizeof buf, ",\"repaint_difference\":%llu,\"cull_difference\":%llu", static_cast<unsigned long long>(s.repaintDifference),
                      static_cast<unsigned long long>(s.cullDifference));
        j += buf;
      }
      if (!s.wheels.empty()) {
        std::snprintf(buf, sizeof buf, ",\"latency_p50\":%.3f,\"latency_p95\":%.3f,\"latency_max\":%.3f,\"unshown_wheels\":%d,\"checker_mean\":%.5f,\"checker_max\":%.5f",
                      m.latencyP50, m.latencyP95, m.latencyMax, m.unpresentedWheels, m.checkerMean, m.checkerMax);
        j += buf;
      }
      if (m.vsyncHit >= 0) {
        std::snprintf(buf, sizeof buf, ",\"vsync_hit\":%.5f", m.vsyncHit);
        j += buf;
      }
      if (!s.wheels.empty()) {
        std::snprintf(buf, sizeof buf, ",\"engine_wheels\":%llu", static_cast<unsigned long long>(s.engineWheels));
        j += buf;
      }
      j += ",\"phases\":{";
      bool first = true;
      for (const Phase& p : kPhases) {
        std::vector<double> v;
        double sum = 0;
        for (const FrameTimes& t : s.frames) v.push_back(p.get(t)), sum += p.get(t);
        std::snprintf(buf, sizeof buf, "%s\"%s\":{\"sum\":%.3f,\"p50\":%.3f,\"p95\":%.3f,\"max\":%.3f}", first ? "" : ",", p.name, sum,
                      percentile(v, 50), percentile(v, 95), v.empty() ? 0.0 : *std::max_element(v.begin(), v.end()));
        j += buf;
        first = false;
      }
      std::snprintf(buf, sizeof buf, "},\"engine_frames\":%zu,\"engine_p50\":%.3f,\"engine_p95\":%.3f,\"engine_max\":%.3f,\"compositor_frames\":%zu,\"paints\":%llu,\"tiles\":%llu",
                    m.engineFrames, m.engineP50, m.engineP95, m.engineMax, m.compositorFrames, static_cast<unsigned long long>(m.paints),
                    static_cast<unsigned long long>(m.tiles));
      j += buf;
      std::snprintf(buf, sizeof buf, ",\"items_sum\":%.0f,\"raster_px\":%.0f,\"upload_px\":%.0f}", m.items, m.raster, m.upload);
      j += buf;
    }
    j += "]}\n";
    if (writeTextFile(path, j)) return true;
    std::fprintf(stderr, "bench: cannot write %s\n", path.c_str());
    return false;
  }
};

}  // namespace

int runBench(ThreadedWindow& window, const BenchOptions& options) {
  auto* off = dynamic_cast<OffscreenPresenter*>(&window.presenter());
  if (!off) {
    std::fprintf(stderr, "bench: needs the offscreen presenter\n");
    return 1;
  }
  std::string target = options.url, generatedDir;
  if (target == "generated:long" || target == "generated:busy") {
    const char* tmp = std::getenv("TMPDIR");
    std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/html_view_bench_XXXXXX";
    std::vector<char> buf(pattern.begin(), pattern.end());
    buf.push_back(0);
    if (!mkdtemp(buf.data())) {
      std::fprintf(stderr, "bench: cannot create a temporary directory\n");
      return 1;
    }
    generatedDir = buf.data();
    target = generatedDir + "/long.html";
    if (!writeTextFile(target, generatedLongPage(options.url == "generated:busy"))) {
      std::fprintf(stderr, "bench: cannot write %s\n", target.c_str());
      return 1;
    }
  }
  Runner r{window, *off, options};
  bool ok = r.load(target);
  if (ok) {
    if (r.wants("idle")) r.idle();
    Scenario hover{"hover"}, scroll{"scroll"}, jump{"jump"};
    if (options.warmup && r.wants("scroll")) {
      Scenario warmup{"warmup"};
      r.scroll(warmup);
    }
    for (int i = 0; i < std::max(1, options.repeat); ++i) {
      if (r.wants("hover")) r.hover(hover);
      if (r.wants("scroll")) r.scroll(scroll);
      if (r.wants("jump")) r.jump(jump);
    }
    if (r.wants("hover")) r.done.push_back(std::move(hover));
    if (r.wants("scroll")) r.done.push_back(std::move(scroll));
    if (r.wants("jump")) r.done.push_back(std::move(jump));
    if (r.wants("warm")) r.warmScroll();
    if (r.wants("resize")) r.resize();
  }
  window.setFrameObserver(nullptr);
  r.print(options.url);
  const bool written = options.jsonPath.empty() || r.writeJson(options.jsonPath, options.url);
  if (!generatedDir.empty()) {
    unlink(target.c_str());
    rmdir(generatedDir.c_str());
  }
  int status = ok && !r.failed && written ? 0 : 1;
  if (ok && options.expectIdle) {
    for (const Scenario& s : r.done)
      if (s.name == "idle" && !s.frames.empty()) {
        std::fprintf(stderr, "bench: FAIL: the idle page rendered %zu frames\n", s.frames.size());
        status = 1;
      }
  }
  return status;
}

}  // namespace web::browser

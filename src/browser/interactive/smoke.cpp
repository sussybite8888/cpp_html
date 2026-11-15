// html_view --smoke (see smoke.h).
#include "browser/interactive/smoke.h"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "base/file.h"
#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/interactive/interactive_window.h"
#include "browser/navigation/frame_loader.h"
#include "codec/png.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/dom_rect.h"
#include "html/elements/forms/html_input_element.h"
#include "layout/cssom_view.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

namespace {

constexpr double kStepTimeout = 10;

const char kPageA[] =
    "<!doctype html><title>Smoke A</title>"
    "<body style=\"margin:0;font:16px sans-serif;height:3000px\">"
    "<h1 id=h style=\"margin:16px\">Smoke page A</h1>"
    "<p style=\"margin:16px\"><a id=link href=\"b.html\">go to b</a></p>"
    "<p style=\"margin:16px\"><a id=blank href=\"b.html\" target=_blank>open in a new window</a></p>"
    "<p style=\"margin:16px\"><input id=name type=text style=\"width:240px;font:16px sans-serif\"></p>"
    "<div style=\"height:1800px;background:linear-gradient(#fff,#cde)\"></div><p id=bottom style=\"margin:16px\">the bottom</p>";
const char kPageB[] =
    "<!doctype html><title>Smoke B</title><body style=\"margin:0;font:16px sans-serif\">"
    "<h1 style=\"margin:16px\">Smoke page B</h1><p style=\"margin:16px\"><a id=back href=\"a.html\">back to a</a></p>";

struct Runner {
  InteractiveWindow& w;
  const SmokeOptions& options;
  int passed = 0, failed = 0, skipped = 0;
  std::string dir;

  void check(bool ok, const std::string& name, const std::string& detail = std::string()) {
    ok ? ++passed : ++failed;
    if (!ok || options.verbose) std::fprintf(stderr, "smoke: %s: %s%s%s\n", ok ? "ok  " : "FAIL", name.c_str(), detail.empty() ? "" : " - ", detail.c_str());
  }
  void skip(const std::string& name, const std::string& why) {
    ++skipped;
    std::fprintf(stderr, "smoke: skip: %s - %s\n", name.c_str(), why.c_str());
  }

  // --- events -----------------------------------------------------------------------------------------------------------
  void motion(int x, int y, uint32_t state = 0) {
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = x;
    e.motion.y = y;
    e.motion.state = state;
    w.handleEvent(e);
  }
  void button(bool down, int x, int y, int clicks = 1, uint8_t which = SDL_BUTTON_LEFT) {
    SDL_Event e{};
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.button = which;
    e.button.x = x;
    e.button.y = y;
    e.button.clicks = static_cast<uint8_t>(clicks);
    w.handleEvent(e);
  }
  void click(int x, int y) {
    motion(x, y);
    button(true, x, y);
    button(false, x, y);
  }
  void key(bool down, SDL_Scancode sc, SDL_Keycode sym, uint16_t mod = 0) {
    SDL_Event e{};
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.keysym.scancode = sc;
    e.key.keysym.sym = sym;
    e.key.keysym.mod = mod;
    if (w.presenter()) static_cast<OffscreenPresenter*>(w.presenter())->setModifierState(mod);
    w.handleEvent(e);
  }
  void tap(SDL_Scancode sc, SDL_Keycode sym, uint16_t mod = 0) {
    key(true, sc, sym, mod);
    key(false, sc, sym, mod);
  }
  void type(const std::string& text) {
    for (char c : text) {
      SDL_Scancode sc = c >= 'a' && c <= 'z' ? static_cast<SDL_Scancode>(SDL_SCANCODE_A + (c - 'a'))
                        : c >= '0' && c <= '9' ? (c == '0' ? SDL_SCANCODE_0 : static_cast<SDL_Scancode>(SDL_SCANCODE_1 + (c - '1')))
                        : c == '/' ? SDL_SCANCODE_SLASH : c == '.' ? SDL_SCANCODE_PERIOD : c == ':' ? SDL_SCANCODE_SEMICOLON
                        : c == '-' ? SDL_SCANCODE_MINUS : c == '_' ? SDL_SCANCODE_MINUS : SDL_SCANCODE_SPACE;
      key(true, sc, static_cast<SDL_Keycode>(c));
      SDL_Event t{};
      t.type = SDL_TEXTINPUT;
      t.text.text[0] = c;
      w.handleEvent(t);
      key(false, sc, static_cast<SDL_Keycode>(c));
    }
  }
  void wheel(float dy, int x, int y) {
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.preciseY = dy;
    e.wheel.y = static_cast<int>(dy);
    e.wheel.mouseX = x;
    e.wheel.mouseY = y;
    w.handleEvent(e);
  }
  void windowEvent(uint8_t what) {
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.event = what;
    w.handleEvent(e);
  }

  // --- helpers ----------------------------------------------------------------------------------------------------------
  Page& page() { return w.page(); }
  dom::Document* doc() { return page().mainFrame().document(); }
  std::string url() { return doc() ? doc()->url().serialize() : std::string(); }
  bool loaded(const std::string& suffix) {
    return w.pumpUntil([&] { return page().isLoadComplete() && url().size() >= suffix.size() && url().compare(url().size() - suffix.size(), suffix.size(), suffix) == 0; }, kStepTimeout);
  }
  void settle(int frames = 2) {
    for (int i = 0; i < frames; ++i) {
      w.renderNow();
      w.pumpUntil([&] { return page().eventLoop().hasReadyTasks() == false; }, 0.5);
    }
  }
  // A smooth scroll animates for a while: wait until the offset has stayed put.
  void settleScroll() {
    int last = -1, stable = 0;
    for (int i = 0; i < 400 && stable < 8; ++i) {
      w.pumpUntil([] { return false; }, 0.02);
      stable = scrollY() == last ? stable + 1 : 0;
      last = scrollY();
    }
    settle(2);
  }
  // Window point at the middle of an element.
  bool centerOf(const char* id, int& x, int& y) {
    dom::Element* e = doc() ? doc()->getElementById(AtomicString(id)) : nullptr;
    if (!e) return false;
    RefPtr<dom::DOMRect> r = layout::getBoundingClientRect(*e);
    if (!r) return false;
    x = static_cast<int>(r->x() + r->width() / 2);
    y = static_cast<int>(r->y() + r->height() / 2) + static_cast<int>(AddressStrip::kHeight);
    return true;
  }
  int scrollY() {
    Frame& f = page().mainFrame();
    return f.hasLayoutView() ? static_cast<int>(f.layoutView().viewportScroller().scrollOffset().y) : 0;
  }
  uint64_t nonWhitePage() {
    RefPtr<gfx::Bitmap> c = w.composite();
    if (!c) return 0;
    uint64_t n = 0;
    const int top = static_cast<int>(AddressStrip::kHeight * w.deviceScaleFactor());
    for (int y = top; y < c->height(); ++y)
      for (const uint8_t* p = c->row(y); p < c->row(y) + c->stride(); p += 4)
        if (p[0] != 255 || p[1] != 255 || p[2] != 255) ++n;
    return n;
  }
  // Pixels of a viewport rectangle (CSS px) on the window surface, counted by `match`.
  template <typename Match>
  uint64_t countIn(const gfx::Rect& r, Match match) {
    RefPtr<gfx::Bitmap> c = w.composite();
    if (!c) return 0;
    const float dsf = w.deviceScaleFactor();
    const int top = static_cast<int>(AddressStrip::kHeight * dsf);
    const int x0 = std::max(0, static_cast<int>(r.x * dsf)), x1 = std::min(c->width(), static_cast<int>((r.x + r.width) * dsf));
    const int y0 = std::max(top, top + static_cast<int>(r.y * dsf)), y1 = std::min(c->height(), top + static_cast<int>((r.y + r.height) * dsf));
    uint64_t n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        if (match(c->row(y) + x * 4)) ++n;
    return n;
  }
  uint64_t darkIn(const gfx::Rect& r) {
    return countIn(r, [](const uint8_t* p) { return p[0] < 128 && p[1] < 128 && p[2] < 128; });
  }
  // The ::selection background (the active or the inactive platform color).
  uint64_t selectionIn(const gfx::Rect& r) {
    auto near = [](const uint8_t* p, int red, int green, int blue) {
      return std::abs(p[0] - red) <= 4 && std::abs(p[1] - green) <= 4 && std::abs(p[2] - blue) <= 4;
    };
    return countIn(r, [&](const uint8_t* p) { return near(p, 179, 215, 255) || near(p, 220, 220, 220); });
  }
  // An element's border box shrunk by 3px (inside its border), in viewport CSS px.
  gfx::Rect contentRectOf(const char* id) {
    dom::Element* e = doc() ? doc()->getElementById(AtomicString(id)) : nullptr;
    RefPtr<dom::DOMRect> r = e ? layout::getBoundingClientRect(*e) : nullptr;
    if (!r) return gfx::Rect();
    return gfx::Rect(static_cast<float>(r->x() + 3), static_cast<float>(r->y() + 3), static_cast<float>(r->width() - 6), static_cast<float>(r->height() - 6));
  }
  void expectSurfaceMatchesRepaint(const std::string& after) {
    w.renderNow();
    uint64_t diff = w.fullRepaintDifference();
    check(diff == 0, "damage tracking matches a full repaint after " + after, std::to_string(diff) + " pixels differ");
  }

  // --- the checks -------------------------------------------------------------------------------------------------------
  void renderOne(const std::string& target) {
    std::string error;
    check(w.open(target, &error), "open " + target, error);
    check(w.pumpUntil([&] { return page().isLoadComplete(); }, kStepTimeout), "load " + target);
    settle();
    check(nonWhitePage() > 100, "first frame of " + target + " is not blank", std::to_string(nonWhitePage()) + " non-white page pixels");
    check(w.stats().frames > 0 && w.stats().presents > 0, "a frame was rendered and presented");
    expectSurfaceMatchesRepaint(target);
    RefPtr<gfx::Bitmap> c = w.composite();
    const int strip = static_cast<int>(AddressStrip::kHeight * w.deviceScaleFactor());
    uint64_t stripInk = 0;
    for (int y = 0; c && y < strip; ++y)
      for (int x = 0; x < c->width(); ++x) {
        const uint8_t* p = c->row(y) + x * 4;
        if (p[0] < 240) ++stripInk;
      }
    check(stripInk > 50, "the address strip is painted", std::to_string(stripInk) + " dark strip pixels");
  }

  void script() {
    const std::string base = dir;
    std::string error;
    check(w.open(base + "/a.html", &error), "open a.html", error);
    check(loaded("a.html"), "a.html loads");
    settle();
    check(w.windowTitle() == "Smoke A", "window title follows document.title", w.windowTitle());
    check(w.strip().location().toUtf8().find("a.html") != std::string::npos, "the strip shows the address", w.strip().location().toUtf8());
    check(nonWhitePage() > 500, "a.html is painted");
    expectSurfaceMatchesRepaint("loading a.html");

    int x = 0, y = 0;
    check(centerOf("link", x, y), "found the link");
    motion(x, y);
    settle();
    check(w.cursorKeyword() == "pointer", "hovering a link asks for the pointer cursor", w.cursorKeyword());
    w.step();
    check(static_cast<OffscreenPresenter*>(w.presenter())->cursor().cursor == SDL_SYSTEM_CURSOR_HAND, "the hand cursor is set");
    expectSurfaceMatchesRepaint("hover");

    // The stats before the scroll, to see that scrolling moves pixels instead of painting them again: the compositor's layers
    // move without a paint (docs/design/compositor.md), or the flat page's pixels are blitted.
    const uint64_t blitsBefore = w.stats().scrollBlits, paintsBefore = w.stats().scrollOnlyPaints;
    const bool layered = w.compositor() && w.compositor()->isLayered();
    wheel(-3, 400, 300);
    settleScroll();
    check(scrollY() > 0, "the wheel scrolls", "scrollY " + std::to_string(scrollY()));
    expectSurfaceMatchesRepaint("scrolling");
    check(layered ? w.stats().scrollOnlyPaints == paintsBefore : w.stats().scrollBlits > blitsBefore,
          "scrolling moved pixels instead of repainting everything", "last damage " + std::to_string(w.stats().lastDamageArea) + " px");
    wheel(3, 400, 300);
    settleScroll();
    check(scrollY() == 0, "scrolling back reaches the top", "scrollY " + std::to_string(scrollY()));
    expectSurfaceMatchesRepaint("scrolling back");

    // Typing into a field: click it, then type. The text and the caret are painted; Backspace deletes; select all and
    // typing replace the value; the selection is highlighted.
    const uint16_t primaryKey =
#ifdef __APPLE__
        KMOD_LGUI;
#else
        KMOD_LCTRL;
#endif
    check(centerOf("name", x, y), "found the input");
    click(x, y);
    settle();
    dom::Element* input = doc()->getElementById(AtomicString("name"));
    check(page().focusController().focusedElement() == input, "clicking the input focuses it");
    const CaretRect caret = page().mainFrame().editor().caretRectInViewport();
    const gfx::Rect caretColumn(caret.rect.x - 1, caret.rect.y + 2, 3, caret.rect.height - 4);
    const uint64_t caretInk = countIn(caretColumn, [](const uint8_t* p) { return p[0] < 200 && p[1] < 200 && p[2] < 200; });
    check(caret.visible && caretInk * 2 >= static_cast<uint64_t>(caretColumn.height * w.deviceScaleFactor()),
          "the caret is painted in the focused input", std::to_string(caretInk) + " caret pixels");
    const uint64_t inkBefore = darkIn(contentRectOf("name"));
    type("hello");
    settle();
    auto* field = dynamic_cast<html::HTMLInputElement*>(input);
    check(field && field->value() == "hello", "typed text reaches the input", field ? field->value().toUtf8() : "no input");
    const uint64_t inkAfter = darkIn(contentRectOf("name"));
    check(inkAfter > inkBefore + 40, "the typed text is painted in the input",
          std::to_string(inkBefore) + " -> " + std::to_string(inkAfter) + " dark pixels");
    expectSurfaceMatchesRepaint("typing");
    tap(SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE);
    settle();
    check(field && field->value() == "hell", "Backspace deletes the last character", field ? field->value().toUtf8() : "no input");
    const uint64_t highlightBefore = selectionIn(contentRectOf("name"));  // antialiased text has some grey of its own
    tap(SDL_SCANCODE_A, SDLK_a, primaryKey);
    settle();
    const uint64_t highlightAfter = selectionIn(contentRectOf("name"));
    check(highlightAfter > highlightBefore + 100, "select all highlights the input's text",
          std::to_string(highlightBefore) + " -> " + std::to_string(highlightAfter) + " highlight pixels");
    expectSurfaceMatchesRepaint("selecting");
    type("xy");
    settle();
    check(field && field->value() == "xy", "typing replaces the selected value", field ? field->value().toUtf8() : "no input");
    expectSurfaceMatchesRepaint("replacing the value");

    // Follow the link with a synthesized click.
    check(centerOf("link", x, y), "found the link again");
    click(x, y);
    check(loaded("b.html"), "clicking the link navigates to b.html", url());
    settle();
    check(w.windowTitle() == "Smoke B", "the title follows the new page", w.windowTitle());
    check(w.strip().location().toUtf8().find("b.html") != std::string::npos, "the strip shows the new address");
    expectSurfaceMatchesRepaint("navigating");

    // Back (Command+[ or Control+[) and forward (Alt+Right).
    const uint16_t primary =
#ifdef __APPLE__
        KMOD_LGUI;
#else
        KMOD_LCTRL;
#endif
    tap(SDL_SCANCODE_LEFTBRACKET, SDLK_LEFTBRACKET, primary);
    check(loaded("a.html"), "the back shortcut returns to a.html", url());
    settle();
    tap(SDL_SCANCODE_RIGHT, SDLK_RIGHT, KMOD_LALT);
    check(loaded("b.html"), "Alt+Right goes forward to b.html", url());
    settle();
    tap(SDL_SCANCODE_LEFT, SDLK_LEFT, KMOD_LALT);
    check(loaded("a.html"), "Alt+Left goes back to a.html", url());
    settle();

    // target=_blank asks for a new window.
    check(centerOf("blank", x, y), "found the target=_blank link");
    click(x, y);
    settle();
    check(!w.newWindowRequests().empty() && w.newWindowRequests().back().find("b.html") != std::string::npos, "target=_blank asks for a new window");
    check(url().find("a.html") != std::string::npos, "the current window stays where it was");

    // The address strip: focus, type, Enter.
    tap(SDL_SCANCODE_L, SDLK_l, primary);
    check(w.strip().editing(), "the focus shortcut starts editing the address");
    check(!page().focusController().isFocused(), "the page loses the keyboard while the address is edited");
    tap(SDL_SCANCODE_ESCAPE, SDLK_ESCAPE);
    check(!w.strip().editing(), "Escape stops editing");
    check(page().focusController().isFocused(), "the page has the keyboard again");
    tap(SDL_SCANCODE_L, SDLK_l, primary);
    type("file://" + base + "/b.html");
    check(w.strip().text().toUtf8() == "file://" + base + "/b.html", "typing edits the address", w.strip().text().toUtf8());
    tap(SDL_SCANCODE_RETURN, SDLK_RETURN);
    check(loaded("b.html"), "Enter in the address strip navigates", url());
    settle();
    tap(SDL_SCANCODE_R, SDLK_r, primary);
    check(w.pumpUntil([&] { return page().isLoadComplete(); }, kStepTimeout) && url().find("b.html") != std::string::npos, "the reload shortcut reloads", url());
    settle();

    // Resize: the window grows and the page is laid out again at the new size.
    auto* off = static_cast<OffscreenPresenter*>(w.presenter());
    off->resizeWindow(gfx::IntSize(900, 640));
    windowEvent(SDL_WINDOWEVENT_SIZE_CHANGED);
    w.step();
    settle();
    check(w.viewportSize() == gfx::IntSize(900, 600), "the viewport follows the window", std::to_string(w.viewportSize().width) + "x" + std::to_string(w.viewportSize().height));
    check(nonWhitePage() > 100, "the page is still painted after the resize");
    expectSurfaceMatchesRepaint("resizing");

    // A load that fails shows an error page.
    check(w.open(base + "/missing.html", &error), "open a missing file", error);
    check(w.pumpUntil([&] { return w.windowTitle().find("reached") != std::string::npos; }, kStepTimeout), "a failed load shows an error page", w.windowTitle());
    settle();
    expectSurfaceMatchesRepaint("the error page");
  }
};

}  // namespace

int runSmoke(InteractiveWindow& window, const SmokeOptions& options) {
  Runner r{window, options};
  if (!options.url.empty()) {
    r.renderOne(options.url);
  } else {
    char pattern[] = "/tmp/html_view_smoke_XXXXXX";
    if (const char* tmp = std::getenv("TMPDIR")) {
      std::string p = std::string(tmp) + (tmp[std::char_traits<char>::length(tmp) - 1] == '/' ? "" : "/") + "html_view_smoke_XXXXXX";
      std::vector<char> buf(p.begin(), p.end());
      buf.push_back(0);
      if (mkdtemp(buf.data())) r.dir = buf.data();
    }
    if (r.dir.empty() && mkdtemp(pattern)) r.dir = pattern;
    if (r.dir.empty()) {
      std::fprintf(stderr, "smoke: cannot create a temporary directory\n");
      return 1;
    }
    writeTextFile(r.dir + "/a.html", kPageA);
    writeTextFile(r.dir + "/b.html", kPageB);
    r.script();
    unlink((r.dir + "/a.html").c_str());
    unlink((r.dir + "/b.html").c_str());
    rmdir(r.dir.c_str());
  }
  if (!options.pngPath.empty()) {
    if (RefPtr<gfx::Bitmap> c = window.composite()) {
      Bytes png = codec::encodePng(*c);
      if (!writeFile(options.pngPath, png)) std::fprintf(stderr, "smoke: cannot write %s\n", options.pngPath.c_str());
    }
  }
  std::fprintf(stderr, "smoke: %d passed, %d failed, %d skipped (frames %llu, partial rasters %llu, full %llu, scroll blits %llu, uploaded %llu px)\n", r.passed,
               r.failed, r.skipped, static_cast<unsigned long long>(window.stats().frames), static_cast<unsigned long long>(window.stats().partialRasters),
               static_cast<unsigned long long>(window.stats().fullRasters), static_cast<unsigned long long>(window.stats().scrollBlits),
               static_cast<unsigned long long>(window.stats().uploadedPixels));
  return r.failed == 0 && r.passed > 0 ? 0 : 1;
}

}  // namespace web::browser

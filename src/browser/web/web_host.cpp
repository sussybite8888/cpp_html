// WebHost (see web_host.h): apps/html_web's engine glue.
#include "browser/web/web_host.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "base/event_loop.h"
#include "base/json.h"
#include "base/time.h"
#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/input/key_tables.h"
#include "browser/navigation/frame_loader.h"
#include "browser/rendering.h"
#include "canvas.h"
#include "dom/document.h"
#include "dom/element.h"
#include "gfx/canvas_ext.h"
#include "html/elements/forms/html_input_element.h"
#include "js/realm.h"
#include "js/script/script_host.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
#include "paint/hit_test/hit_test.h"
#include "paint/raster.h"

namespace web::browser {

namespace {

constexpr size_t kMaxRecords = 600;

double msSince(double start) { return (monotonicNow() - start) * 1000.0; }

std::string htmlEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

// The address bar's text as a URL: with a scheme as typed; host[:port][/path] as https, or http for loopback hosts.
std::optional<url::URL> addressToURL(const std::string& typed) {
  const std::string text = trim(typed);
  if (text.empty()) return url::URL::parse(std::string_view("about:blank"));
  std::string lower = text;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  static const char* const kSchemes[] = {"about:", "data:", "blob:", "javascript:"};
  bool hasScheme = lower.find("://") != std::string::npos;
  for (const char* s : kSchemes) hasScheme = hasScheme || lower.rfind(s, 0) == 0;
  if (!hasScheme) {
    if (text.find_first_of(" \t") != std::string::npos) return std::nullopt;
    const bool loopback = lower.rfind("localhost", 0) == 0 || lower.rfind("127.", 0) == 0 || lower.rfind("[::1]", 0) == 0;
    if (!loopback && lower.find('.') == std::string::npos) return std::nullopt;
    return [&]() -> std::optional<url::URL> {
      url::URL u = url::URL::parse(std::string_view((loopback ? "http://" : "https://") + text));
      if (!u.isValid()) return std::nullopt;
      return u;
    }();
  }
  url::URL u = url::URL::parse(std::string_view(text));
  if (!u.isValid()) return std::nullopt;
  return u;
}

}  // namespace

WebHost::WebHost(const PageSettings& settings, WebHostClient* client, std::string canvasId)
    : client_(client), canvasId_(std::move(canvasId)) {
  PageSettings s = settings;
  s.virtualTime = false;  // real time: the browser's frames and timers
  viewport_ = gfx::IntSize(std::max(1, s.viewportWidth), std::max(1, s.viewportHeight));
  dsf_ = std::clamp(s.deviceScaleFactor, 0.25f, 8.0f);
  s.deviceScaleFactor = dsf_;
  page_ = std::make_unique<Page>(s, this);
  page_->focusController().setActive(true);
  page_->focusController().setFocused(false);
  buildSurface();
}

WebHost::~WebHost() {
  page_.reset();
  ext_.reset();
}

void WebHost::buildSurface() {
  pixels_ = gfx::IntSize(std::max(1, static_cast<int>(std::lround(viewport_.width * dsf_))),
                         std::max(1, static_cast<int>(std::lround(viewport_.height * dsf_))));
  ext_.reset();
  scratch_.reset();
  surface_.reset();  // the element's old context entry goes first; the new one sizes the element's backing store
  surface_ = std::make_unique<::Canvas>(pixels_.width, pixels_.height, canvasId_);
  ext_ = std::make_unique<gfx::ExtCanvas>(*surface_);
  ext_->clear(gfx::Color::white());
  // Paint only what the viewport shows (as html_view's flat path): a long page costs what one screen holds.
  page_->mainFrame().setCaptureRect(gfx::Rect(0, 0, static_cast<float>(viewport_.width), static_cast<float>(viewport_.height)));
  damage_.reset();
  surfaceStale_ = true;
  frameRequested_ = true;
}

void WebHost::resize(int cssWidth, int cssHeight, float dsf) {
  const gfx::IntSize size(std::max(1, cssWidth), std::max(1, cssHeight));
  dsf = std::clamp(dsf, 0.25f, 8.0f);
  if (size == viewport_ && dsf == dsf_) return;
  viewport_ = size;
  dsf_ = dsf;
  buildSurface();
  page_->setDeviceScaleFactor(dsf_);
  page_->setViewportSize(viewport_.width, viewport_.height);
}

// --- navigation -------------------------------------------------------------------------------------------------------

void WebHost::navigate(const std::string& address) {
  failureShown_ = false;
  std::optional<url::URL> u = addressToURL(address);
  if (!u) {
    pendingURL_.clear();
    page_->mainFrame().loader().stopAllLoaders();
    page_->loadHTML(String::fromUtf8("<!doctype html><meta charset=utf-8><title>Invalid address</title><body style=\"font:14px "
                                     "system-ui,sans-serif;padding:96px 24px\"><h1>Invalid address</h1><p>" +
                                     htmlEscape(address) + "</p>"),
                    url::URL::parse(std::string_view("about:blank")));
  } else {
    pendingURL_ = u->serialize();
    page_->load(*u);
  }
  chromeDirty_ = true;
  frameRequested_ = true;
}

void WebHost::loadHTML(const String& html) {
  failureShown_ = false;
  pendingURL_.clear();
  page_->loadHTML(html, url::URL::parse(std::string_view("about:blank")));
  frameRequested_ = true;
}

void WebHost::goBack() {
  FrameLoader& loader = page_->mainFrame().loader();
  if (loader.canGoBack()) loader.traverseByDelta(-1);
  frameRequested_ = true;
}

void WebHost::goForward() {
  FrameLoader& loader = page_->mainFrame().loader();
  if (loader.canGoForward()) loader.traverseByDelta(1);
  frameRequested_ = true;
}

void WebHost::reload() {
  failureShown_ = false;
  page_->mainFrame().loader().reload();
  frameRequested_ = true;
}

void WebHost::stop() {
  page_->mainFrame().loader().stopAllLoaders();
  chromeDirty_ = true;
}

void WebHost::openNewWindow(const url::URL& u) { navigate(u.serialize()); }  // one tab: target=_blank opens here

void WebHost::consoleMessage(int level, const String& text) {
  if (client_) client_->consoleMessage(level, text.toUtf8());
}

// --- input ------------------------------------------------------------------------------------------------------------

void WebHost::mouse(PlatformMouseEvent::Type type, float x, float y, int button, int buttons, int clickCount, uint32_t modifiers) {
  flushWheel();
  lastMouse_ = gfx::Point(x, y);
  mouseInside_ = type != PlatformMouseEvent::Leave;
  if (type == PlatformMouseEvent::Down) syncClipboard();
  PlatformMouseEvent m;
  m.type = type;
  m.position = lastMouse_;
  m.button = button;
  m.buttons = buttons;
  m.clickCount = clickCount;
  m.modifiers = modifiers;
  m.timeStamp = page_->nowMs();
  page_->mainFrame().eventHandler().handleMouse(m);
  cursorDirty_ = true;
  frameRequested_ = true;
}

// Wheel events of one frame reach the page as one (as Chrome coalesces them before each frame, and html_view does).
void WebHost::wheel(float x, float y, double deltaX, double deltaY, bool precise, int buttons, uint32_t modifiers) {
  PlatformWheelEvent w;
  w.position = gfx::Point(x, y);
  w.deltaX = deltaX;
  w.deltaY = deltaY;
  w.precise = precise;
  w.buttons = buttons;
  w.modifiers = modifiers;
  if (pendingWheel_ && pendingWheel_->precise == w.precise && pendingWheel_->position == w.position &&
      pendingWheel_->modifiers == w.modifiers && pendingWheel_->buttons == w.buttons) {
    pendingWheel_->deltaX += w.deltaX;
    pendingWheel_->deltaY += w.deltaY;
    return;
  }
  flushWheel();
  pendingWheel_ = w;
}

void WebHost::flushWheel() {
  if (!pendingWheel_ || !page_ || page_->isTornDown()) return;
  const PlatformWheelEvent w = *pendingWheel_;
  pendingWheel_.reset();
  page_->mainFrame().eventHandler().handleWheel(w);
  frameRequested_ = true;  // a scroll offset change does not ask for an update itself
}

bool WebHost::key(bool down, const std::string& key, const std::string& code, bool repeat, uint32_t modifiers, unsigned location,
                  bool composing) {
  flushWheel();
  PlatformKeyEvent k;
  k.key = String::fromUtf8(key);
  k.code = String::fromUtf8(code);
  k.modifiers = modifiers;
  k.repeat = repeat;
  k.location = location;
  k.isComposing = composing;
  k.legacyKeyCode = keys::legacyKeyCodeFor(k.key.view(), k.code.view());
  if (!down) {
    k.type = PlatformKeyEvent::Up;
  } else {
    // A DOM keydown already carries the layout's character in `key` (html_view waits for SDL's text event instead).
    const bool command = modifiers & (kModifierControl | kModifierMeta);
    k.type = PlatformKeyEvent::Down;
    if (key == "Enter") k.text = String("\r");
    else if (!composing && !command && keys::isPrintableKey(k.key.view()) && !keys::isModifierKey(k.key.view())) k.text = k.key;
  }
  syncClipboard();
  const bool consumed = page_->mainFrame().eventHandler().handleKey(k);
  if (!consumed && down) editingShortcut(k);
  syncClipboard();
  frameRequested_ = true;
  return consumed;
}

void WebHost::text(const std::string& utf8) {
  if (utf8.empty()) return;
  PlatformKeyEvent k;
  k.type = PlatformKeyEvent::Char;
  k.text = String::fromUtf8(utf8);
  k.key = k.text;
  page_->mainFrame().eventHandler().handleKey(k);
  frameRequested_ = true;
}

void WebHost::composition(PlatformCompositionEvent::Type type, const std::string& data) {
  PlatformCompositionEvent c;
  c.type = type;
  c.data = String::fromUtf8(data);
  page_->mainFrame().eventHandler().handleComposition(c);
  frameRequested_ = true;
}

// The host page delivers pasted text with its paste event (a page may not read the clipboard on a keystroke).
void WebHost::paste(const std::string& utf8) {
  const String text = String::fromUtf8(utf8);
  Editor::setClipboardText(text);
  editorClipboard_ = text;
  page_->focusController().focusedFrame().editor().paste();
  frameRequested_ = true;
}

// The editing commands of the browser's Edit menu, when the page left the key alone. Paste is not here: it comes with the
// host page's paste event (paste()).
void WebHost::editingShortcut(const PlatformKeyEvent& k) {
  const bool primary = k.modifiers & (kModifierMeta | kModifierControl);
  if (!primary || (k.modifiers & kModifierAlt) || k.key.length() != 1) return;
  Editor& editor = page_->focusController().focusedFrame().editor();
  switch (k.key[0] | 0x20) {
    case 'c': editor.copy(); break;
    case 'x': editor.cut(); break;
    case 'z': editor.execCommand(String((k.modifiers & kModifierShift) ? "redo" : "undo"), false, String::emptyString()); break;
    default: break;
  }
}

void WebHost::setFocused(bool focused) {
  focused_ = focused;
  page_->focusController().setFocused(focused);
  frameRequested_ = true;
}

void WebHost::setActive(bool active) {
  page_->focusController().setActive(active);
  page_->focusController().setFocused(active && focused_);
  frameRequested_ = true;
}

void WebHost::syncClipboard() {
  const String& now = Editor::clipboardText();
  if (now == editorClipboard_) return;
  editorClipboard_ = now;
  if (client_) client_->clipboardWritten(now.toUtf8());
}

// --- frames -----------------------------------------------------------------------------------------------------------

bool WebHost::tick(double taskBudgetMs) {
  if (!page_ || page_->isTornDown()) return false;
  const double start = monotonicNow();
  flushWheel();
  EventLoop& loop = page_->eventLoop();
  const bool networkBefore = !page_->isNetworkIdle();
  size_t ran = 0;
  const double until = start + taskBudgetMs / 1000.0;
  while (monotonicNow() < until && loop.runOneTask()) ++ran;
  // A decoded image, a finished fetch: not everything that changes what is painted asks for a rendering update itself.
  if (ran && (networkBefore || !page_->isNetworkIdle())) frameRequested_ = true;
  bool rendered = false;
  if (frameRequested_ || surfaceStale_) {
    frame_ = FrameRecord();
    frame_.at = start;
    frame_.tasks = msSince(start);
    const double renderStart = monotonicNow();
    renderNow();
    rendered = true;
    frame_.update = msSince(renderStart) - frame_.damage - frame_.raster - frame_.blit;
    frame_.total = msSince(start);
    stats_.lastRenderMs = frame_.total;
    ++stats_.frames;
    if (records_.size() >= kMaxRecords) records_.erase(records_.begin());
    records_.push_back(frame_);
  }
  refreshChrome();
  if (cursorDirty_) updateCursor();
  syncClipboard();
  return rendered;
}

void WebHost::renderNow() {
  frameRequested_ = false;
  page_->renderingScheduler().runFrame();  // update the rendering; didRenderFrame paints the damage
  // ?reference=1 runs the page with html_render's headless settings, whose rendering updates stop at pre-paint (headless
  // rasterizes on demand): paint here as HeadlessRenderer::renderBitmap does.
  if (page_->settings().headless) {
    Frame& frame = page_->mainFrame();
    if (!frame.hasLayoutView() || !surface_) return;
    frame.invalidatePaint();
    frame.updateLifecycle(LifecycleTarget::Paint);
    if (frame.displayList()) paintPage(frame.displayList());
  }
}

void WebHost::didRenderFrame(const paint::DisplayList* list) {
  if (!list || !surface_) return;
  paintPage(RefPtr<const paint::DisplayList>(list));
}

void WebHost::paintPage(const RefPtr<const paint::DisplayList>& list) {
  double mark = monotonicNow();
  std::optional<gfx::Point> rootScroll;
  Frame& frame = page_->mainFrame();
  if (frame.hasLayoutView()) rootScroll = frame.layoutView().viewportScroller().scrollOffset();
  if (surfaceStale_) damage_.reset();
  surfaceStale_ = false;
  DamageResult damage = damage_.update(list, viewport_, dsf_, rootScroll);
  frame_.damage += msSince(mark);
  if (damage.kind == DamageResult::Kind::None) return;
  if (damage.blit) {
    mark = monotonicNow();
    moveSurfacePixels(*damage.blit);  // scrolling: the pixels on the canvas move; the exposed strip is painted below
    frame_.blit += msSince(mark);
    frame_.scrollBlit = true;
    ++stats_.scrollBlits;
  }
  mark = monotonicNow();
  for (const gfx::IntRect& rect : damage.rects) {
    paint::RasterOptions raster;
    raster.translationInvariant = true;
    raster.deviceScaleFactor = dsf_;
    raster.damage = rect;
    paint::rasterize(*list, *ext_, raster);
    const int64_t area = static_cast<int64_t>(rect.width) * rect.height;
    frame_.rasterPixels += area;
    stats_.rasterPixels += static_cast<uint64_t>(area);
  }
  frame_.raster += msSince(mark);
  frame_.full = damage.kind == DamageResult::Kind::Full;
  (frame_.full ? stats_.fullRasters : stats_.partialRasters)++;
}

// The pixels of `b.dest` moved by (-dx, -dy) come back at `b.dest`: copied out to a scratch canvas and drawn back. Every
// pixel of the canvas is opaque (its context has no alpha and each raster starts with the opaque base background), so a
// source-over copy at whole device pixels, without smoothing, is exact.
void WebHost::moveSurfacePixels(const ScrollBlit& b) {
  const gfx::IntRect from(b.dest.x - b.dx, b.dest.y - b.dy, b.dest.width, b.dest.height);
  if (from.isEmpty() || !gfx::IntRect(0, 0, pixels_.width, pixels_.height).contains(from)) return;
  if (!scratch_) scratch_ = std::make_unique<::Canvas>(::Canvas::createVirtual(pixels_.width, pixels_.height));
  const float x = static_cast<float>(from.x), y = static_cast<float>(from.y);
  const float w = static_cast<float>(from.width), h = static_cast<float>(from.height);
  for (::Canvas* c : {scratch_.get(), surface_.get()}) {
    c->save();
    c->resetTransform();
    c->setGlobalAlpha(1);
    c->setImageSmoothingEnabled(false);
  }
  scratch_->drawCanvas(*surface_, x, y, w, h, x, y, w, h);
  surface_->drawCanvas(*scratch_, x, y, w, h, static_cast<float>(b.dest.x), static_cast<float>(b.dest.y), w, h);
  scratch_->restore();
  surface_->restore();
}

std::vector<WebHost::FrameRecord> WebHost::takeFrameRecords() {
  std::vector<FrameRecord> out;
  out.swap(records_);
  return out;
}

// --- chrome -----------------------------------------------------------------------------------------------------------

void WebHost::refreshChrome() {
  Frame& main = page_->mainFrame();
  dom::Document* doc = main.document();
  WebChrome c;
  c.url = doc ? doc->url().serialize() : std::string();
  if (c.url == "about:blank") c.url.clear();
  c.title = doc ? doc->title().toUtf8() : std::string();
  c.canGoBack = main.loader().canGoBack();
  c.canGoForward = main.loader().canGoForward();
  c.loading = !page_->isLoadComplete();
  if (page_->loadFailed()) {
    if (!failureShown_) {
      failureShown_ = true;
      showFailure();
    }
  } else {
    failureShown_ = false;
  }
  if (chromeKnown_ && c == chrome_ && !chromeDirty_) return;
  chrome_ = c;
  chromeKnown_ = true;
  chromeDirty_ = false;
  if (client_) client_->chromeChanged(chrome_);
}

// A navigation that failed leaves the old page showing; like Chrome (and html_view), an error page shows the address.
void WebHost::showFailure() {
  ++stats_.failurePages;
  const std::string message = page_->mainFrame().loader().lastError();
  std::string html =
      "<!doctype html><meta charset=utf-8><title>This page can\xE2\x80\x99t be reached</title>"
      "<body style=\"font:14px system-ui,Helvetica,sans-serif;color:#5f6368;margin:0;padding:96px 24px;max-width:600px\">"
      "<h1 style=\"font-size:24px;font-weight:500;color:#202124\">This page can\xE2\x80\x99t be reached</h1><p>" +
      htmlEscape(message.empty() ? "The page could not be loaded." : message) + "</p>";
  url::URL base = pendingURL_.empty() ? url::URL::parse(std::string_view("about:blank")) : url::URL::parse(std::string_view(pendingURL_));
  if (!base.isValid()) base = url::URL::parse(std::string_view("about:blank"));
  page_->loadHTML(String::fromUtf8(html), base);
  frameRequested_ = true;
}

void WebHost::setCursor(const String& css) {
  cursorKeyword_ = css.toUtf8();
  cursorDirty_ = true;
}

// CSS UI 4 §5.1 auto: the text cursor over text and editable content, the arrow elsewhere (Chrome's SelectCursor, as
// html_view resolves it). Every other keyword is the browser's own cursor of that name.
void WebHost::updateCursor() {
  cursorDirty_ = false;
  std::string keyword = cursorKeyword_;
  if (keyword.empty() || keyword == "auto") {
    keyword = "default";
    Frame& main = page_->mainFrame();
    if (mouseInside_ && main.hasLayoutView() && main.document()) {
      paint::HitTestResult hit;
      paint::HitTestRequest request;
      request.flags = paint::HitTestRequest::ReadOnly | paint::HitTestRequest::AllowChildFrameContent | paint::HitTestRequest::TextOffsets;
      if (paint::hitTest(main.layoutView(), gfx::LayoutPoint(gfx::LayoutUnit(lastMouse_.x), gfx::LayoutUnit(lastMouse_.y)), request, hit)) {
        dom::Element* e = hit.innerElement;
        const bool field = e && (dynamic_cast<html::HTMLInputElement*>(e) != nullptr || e->localName() == "textarea");
        if (hit.textPosition || field) keyword = "text";
      }
    }
  }
  if (keyword == shownCursor_) return;
  shownCursor_ = keyword;
  if (client_) client_->cursorChanged(keyword);
}

// --- tests ------------------------------------------------------------------------------------------------------------

std::optional<std::string> WebHost::evaluate(const std::string& script) {
  js::Realm* realm = page_->mainFrame().realm();
  if (!realm || !realm->isAlive()) return std::nullopt;
  js::ClassicScriptResult result =
      js::evaluateClassicScript(*realm, String::fromUtf8(script), url::URL::parse(std::string_view("about:blank")), 1);
  if (!result.ok) return std::nullopt;
  std::optional<String> s = result.value.asString();
  return s ? s->toUtf8() : std::string();
}

std::string WebHost::stateJson() {
  JsonValue o = JsonValue::object();
  Frame& main = page_->mainFrame();
  dom::Document* doc = main.document();
  o.set("url", doc ? doc->url().serialize() : std::string());
  o.set("title", doc ? doc->title().toUtf8() : std::string());
  o.set("loadComplete", page_->isLoadComplete());
  o.set("loadFailed", page_->loadFailed());
  o.set("networkIdle", page_->isNetworkIdle());
  o.set("error", main.loader().lastError());
  o.set("failurePages", static_cast<double>(stats_.failurePages));
  gfx::Point scroll;
  if (main.hasLayoutView()) scroll = main.layoutView().viewportScroller().scrollOffset();
  o.set("scrollX", static_cast<double>(scroll.x));
  o.set("scrollY", static_cast<double>(scroll.y));
  o.set("viewportWidth", viewport_.width);
  o.set("viewportHeight", viewport_.height);
  o.set("deviceScaleFactor", static_cast<double>(dsf_));
  o.set("frames", static_cast<double>(stats_.frames));
  o.set("fullRasters", static_cast<double>(stats_.fullRasters));
  o.set("partialRasters", static_cast<double>(stats_.partialRasters));
  o.set("scrollBlits", static_cast<double>(stats_.scrollBlits));
  o.set("rasterPixels", static_cast<double>(stats_.rasterPixels));
  o.set("lastRenderMs", stats_.lastRenderMs);
  o.set("frameRequested", frameRequested_);
  o.set("cursor", shownCursor_);
  return o.serialize();
}

}  // namespace web::browser

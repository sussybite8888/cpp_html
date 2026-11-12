// The address strip (see address_strip.h).
#include "browser/interactive/address_strip.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include "fonts/font.h"
#include "fonts/shaper.h"
#include "url/url.h"

namespace web::browser {

namespace {

constexpr float kButtonRadius = 14, kButtonPitch = 32, kButtonLeft = 8;
constexpr float kFieldLeft = 108, kFieldMargin = 8, kFieldTop = 6, kFieldHeight = 28, kTextPadding = 12;
constexpr float kFontSize = 14;
constexpr double kBlinkPeriod = 0.53;

struct Theme {
  gfx::Color bar, border, field, fieldFocused, ring, text, selection, icon, hover, accent;
};

Theme themeFor(bool dark) {
  using C = gfx::Color;
  if (dark)
    return {C::fromRGBA8(0x35, 0x36, 0x3a), C::fromRGBA8(0x20, 0x21, 0x24), C::fromRGBA8(0x20, 0x21, 0x24),
            C::fromRGBA8(0x20, 0x21, 0x24), C::fromRGBA8(0x8a, 0xb4, 0xf8), C::fromRGBA8(0xe8, 0xea, 0xed),
            C::fromRGBA8(0x3b, 0x5b, 0x91), C::fromRGBA8(0xe8, 0xea, 0xed), C::fromRGBA8(0xff, 0xff, 0xff, 0x22),
            C::fromRGBA8(0x8a, 0xb4, 0xf8)};
  return {C::fromRGBA8(0xff, 0xff, 0xff), C::fromRGBA8(0xda, 0xdc, 0xe0), C::fromRGBA8(0xf1, 0xf3, 0xf4),
          C::fromRGBA8(0xff, 0xff, 0xff), C::fromRGBA8(0x1a, 0x73, 0xe8), C::fromRGBA8(0x20, 0x21, 0x24),
          C::fromRGBA8(0xb4, 0xd5, 0xfe), C::fromRGBA8(0x5f, 0x63, 0x68), C::fromRGBA8(0x00, 0x00, 0x00, 0x14),
          C::fromRGBA8(0x1a, 0x73, 0xe8)};
}

bool isCombining(char16_t c) { return (c >= 0x300 && c <= 0x36F) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0x200D || (c >= 0x20D0 && c <= 0x20FF); }
bool isHigh(char16_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool isLow(char16_t c) { return c >= 0xDC00 && c <= 0xDFFF; }
bool isWordChar(char16_t c) { return c >= 0x80 || std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool hasScheme(const std::string& s, size_t& colon) {
  colon = s.find(':');
  if (colon == std::string::npos || colon < 2 || !std::isalpha(static_cast<unsigned char>(s[0]))) return false;
  for (size_t i = 0; i < colon; ++i)
    if (!(std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '+' || s[i] == '-' || s[i] == '.')) return false;
  return true;
}

bool isIPv4(const std::string& host) {
  int dots = 0;
  for (char c : host) {
    if (c == '.') ++dots;
    else if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  }
  return dots == 3;
}

}  // namespace

std::optional<std::string> locationFromInput(const String& typed) {
  std::string s = typed.toUtf8();
  size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
  if (b == std::string::npos) return std::nullopt;
  s = s.substr(b, e - b + 1);
  if (s.find_first_of(" \t\r\n") != std::string::npos && s.rfind("data:", 0) != 0 && s.rfind("javascript:", 0) != 0)
    return std::nullopt;
  if (s[0] == '/' || s[0] == '~' || s.rfind("./", 0) == 0 || s.rfind("../", 0) == 0) return s;  // a file path
  size_t colon = 0;
  if (hasScheme(s, colon)) {
    // "localhost:8080" and "example.com:443" are a host and a port, not a scheme.
    const std::string rest = s.substr(colon + 1);
    size_t digits = 0;
    while (digits < rest.size() && std::isdigit(static_cast<unsigned char>(rest[digits]))) ++digits;
    const bool port = digits > 0 && (digits == rest.size() || rest[digits] == '/' || rest[digits] == '?' || rest[digits] == '#');
    if (!port) return s;
  }
  // A bare host (with an optional port, path, query or fragment).
  const std::string host = s.substr(0, s.find_first_of(":/?#"));
  const bool local = host == "localhost" || (host.size() > 6 && host.compare(host.size() - 6, 6, ".local") == 0) || isIPv4(host) || (!s.empty() && s[0] == '[');
  return std::string(local ? "http://" : "https://") + s;
}

// --- shaping -------------------------------------------------------------------------------------------------------

struct AddressStrip::Shaped {
  struct Run {
    fonts::ShapeResult result;
    size_t start = 0, end = 0;
    float x0 = 0;
  };
  std::vector<Run> runs;
  float width = 0, ascent = 0, descent = 0;
  size_t length = 0;
};

AddressStrip::AddressStrip(Clipboard clipboard) : clipboard_(std::move(clipboard)) {}

void AddressStrip::setWidth(float width) {
  width_ = std::max(width, 0.0f);
  scrollToCaret();
}

void AddressStrip::setLocation(const String& url) {
  location_ = url;
  if (!editing_) {
    text_ = url;
    anchor_ = caret_ = 0;
    scrollX_ = 0;
  }
}

void AddressStrip::beginEditing(bool selectAll) {
  if (!editing_) {
    editing_ = true;
    text_ = location_;
  }
  composition_ = String();
  if (selectAll) {
    anchor_ = 0;
    caret_ = text_.length();
  } else {
    anchor_ = caret_ = std::min(caret_, text_.length());
  }
  touch();
  scrollToCaret();
}

void AddressStrip::cancelEditing() {
  editing_ = false;
  composition_ = String();
  text_ = location_;
  anchor_ = caret_ = 0;
  scrollX_ = 0;
  dragging_ = false;
}

String AddressStrip::selectedText() const {
  size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
  return text_.substring(a, b - a);
}

void AddressStrip::setSelection(size_t anchor, size_t caret) {
  anchor_ = std::min(anchor, text_.length());
  caret_ = std::min(caret, text_.length());
  touch();
  scrollToCaret();
}

void AddressStrip::replaceSelection(const String& with) {
  size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
  text_ = text_.left(a) + with + text_.substring(b);
  anchor_ = caret_ = a + with.length();
  touch();
  scrollToCaret();
}

void AddressStrip::insertText(const String& text) {
  if (!editing_) return;
  StringBuilder sb;
  for (size_t i = 0; i < text.length(); ++i)
    if (text[i] >= 0x20 && text[i] != 0x7f) sb.append(text[i]);
  String clean = sb.releaseString();
  composition_ = String();
  if (clean.isEmpty()) return;
  replaceSelection(clean);
}

void AddressStrip::setComposition(const String& text) {
  if (!editing_) return;
  composition_ = text;
  touch();
  scrollToCaret();
}

// One grapheme (a code point and the marks after it) or one word away from `from`.
size_t AddressStrip::step(size_t from, int direction, bool word) const {
  const size_t n = text_.length();
  auto prevUnit = [&](size_t i) {  // the start of the grapheme ending at i
    if (i == 0) return size_t{0};
    --i;
    while (i > 0 && (isCombining(text_[i]) || isLow(text_[i]))) --i;
    return i;
  };
  auto nextUnit = [&](size_t i) {
    if (i >= n) return n;
    ++i;
    if (isHigh(text_[i - 1]) && i < n && isLow(text_[i])) ++i;
    while (i < n && isCombining(text_[i])) ++i;
    return i;
  };
  size_t i = from;
  if (!word) return direction < 0 ? prevUnit(i) : nextUnit(i);
  if (direction < 0) {
    while (i > 0 && !isWordChar(text_[i - 1])) i = prevUnit(i);
    while (i > 0 && isWordChar(text_[i - 1])) i = prevUnit(i);
  } else {
    while (i < n && !isWordChar(text_[i])) i = nextUnit(i);
    while (i < n && isWordChar(text_[i])) i = nextUnit(i);
  }
  return i;
}

void AddressStrip::moveCaret(size_t to, bool extend) {
  caret_ = std::min(to, text_.length());
  if (!extend) anchor_ = caret_;
  touch();
  scrollToCaret();
}

AddressStrip::KeyResult AddressStrip::handleKey(const PlatformKeyEvent& e) {
  KeyResult r;
  if (!editing_) return r;
  r.consumed = true;  // the field has the keyboard: nothing reaches the page
  if (e.type == PlatformKeyEvent::Up) return r;
  const bool shift = e.modifiers & kModifierShift, alt = e.modifiers & kModifierAlt;
  const bool command = e.modifiers & (kModifierMeta | kModifierControl);
  const bool lineMotion = e.modifiers & kModifierMeta;  // Command+arrow on macOS
  const String& k = e.key;
  auto key = [&](const char* name) { return k == name; };
  if (e.type == PlatformKeyEvent::Char) return r;  // the text arrives through insertText
  if (key("Enter")) {
    r.navigate = locationFromInput(text_);
    if (r.navigate) editing_ = false, composition_ = String(), dragging_ = false;
    return r;
  }
  if (key("Escape")) {
    cancelEditing();
    r.cancelled = true;
    return r;
  }
  if (command && !alt && k.length() == 1) {
    const char16_t c = k[0] | 0x20;
    if (c == 'a') return setSelection(0, text_.length()), r;
    if (c == 'c') {
      if (clipboard_.set && anchor_ != caret_) clipboard_.set(selectedText());
      return r;
    }
    if (c == 'x') {
      if (clipboard_.set && anchor_ != caret_) clipboard_.set(selectedText()), replaceSelection(String());
      return r;
    }
    if (c == 'v') {
      if (clipboard_.get) insertText(clipboard_.get());
      return r;
    }
    return r;
  }
  if (key("ArrowLeft")) {
    if (lineMotion) moveCaret(0, shift);
    else if (!shift && anchor_ != caret_ && !alt) moveCaret(std::min(anchor_, caret_), false);
    else moveCaret(step(caret_, -1, alt), shift);
  } else if (key("ArrowRight")) {
    if (lineMotion) moveCaret(text_.length(), shift);
    else if (!shift && anchor_ != caret_ && !alt) moveCaret(std::max(anchor_, caret_), false);
    else moveCaret(step(caret_, 1, alt), shift);
  } else if (key("Home") || key("ArrowUp")) {
    moveCaret(0, shift);
  } else if (key("End") || key("ArrowDown")) {
    moveCaret(text_.length(), shift);
  } else if (key("Backspace")) {
    if (anchor_ == caret_) anchor_ = lineMotion ? 0 : step(caret_, -1, alt);
    replaceSelection(String());
  } else if (key("Delete")) {
    if (anchor_ == caret_) caret_ = lineMotion ? text_.length() : step(caret_, 1, alt);
    replaceSelection(String());
  }
  return r;
}

// --- layout ----------------------------------------------------------------------------------------------------------

gfx::Rect AddressStrip::fieldRect() const {
  return gfx::Rect(kFieldLeft, kFieldTop, std::max(0.0f, width_ - kFieldLeft - kFieldMargin), kFieldHeight);
}

gfx::Point AddressStrip::buttonCenter(StripPart part) const {
  int index = part == StripPart::Back ? 0 : part == StripPart::Forward ? 1 : 2;
  return gfx::Point(kButtonLeft + kButtonRadius + kButtonPitch * static_cast<float>(index), kHeight / 2);
}

StripPart AddressStrip::hitTest(gfx::Point p) const {
  for (StripPart part : {StripPart::Back, StripPart::Forward, StripPart::Reload}) {
    gfx::Point c = buttonCenter(part);
    if ((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y) <= kButtonRadius * kButtonRadius) return part;
  }
  return fieldRect().contains(p) ? StripPart::Field : StripPart::None;
}

void AddressStrip::ensureShaped() {
  const String displayed = editing_ && !composition_.isEmpty() ? text_.left(caret_) + composition_ + text_.substring(caret_) : (editing_ ? text_ : location_);
  if (shaped_ && displayed == shapedText_) return;
  shapedText_ = displayed;
  auto out = std::make_shared<Shaped>();
  const std::u16string u = displayed.toU16();
  fonts::FontDescription desc;
  desc.families = {String("system-ui"), String("Helvetica Neue"), String("Helvetica"), String("Arial")};
  desc.specifiedSize = desc.computedSize = kFontSize;
  RefPtr<fonts::FontList> list = fonts::FontCache::instance().fontList(desc, nullptr);
  const fonts::Font& primary = list->primaryFont();
  out->ascent = primary.metrics().ascent;
  out->descent = primary.metrics().descent;
  out->length = u.size();
  if (!u.empty()) {
    std::vector<uint8_t> levels(u.size(), 0);
    for (const fonts::Run& run : fonts::itemize(StringView(u), levels, *list, fonts::ItemizeOptions{})) {
      if (!run.font || run.end <= run.start) continue;
      Shaped::Run r;
      r.start = run.start;
      r.end = run.end;
      r.x0 = out->width;
      r.result = fonts::shape(*run.font, StringView(u), run.start, run.end,
                              fonts::shapeOptionsFor(list->description(), run.script, run.direction, run.orientation));
      out->width += r.result.width;
      out->runs.push_back(std::move(r));
    }
  }
  shaped_ = std::move(out);
}

// Text-space x of the caret before UTF-16 offset `offset` of the displayed text.
float AddressStrip::xFor(size_t offset) {
  ensureShaped();
  const Shaped& s = *shaped_;
  if (s.runs.empty()) return 0;
  for (const Shaped::Run& r : s.runs)
    if (offset >= r.start && offset < r.end) return r.x0 + r.result.positionForOffset(offset);
  return s.width;
}

size_t AddressStrip::offsetAt(float x) {
  ensureShaped();
  const Shaped& s = *shaped_;
  if (s.runs.empty() || x <= 0) return 0;
  for (const Shaped::Run& r : s.runs)
    if (x < r.x0 + r.result.width) return std::min(r.result.offsetForPosition(x - r.x0), s.length);
  return s.length;
}

void AddressStrip::scrollToCaret() {
  if (!editing_) {
    scrollX_ = 0;
    return;
  }
  const float visible = std::max(0.0f, fieldRect().width - 2 * kTextPadding);
  const size_t shift = composing() ? composition_.length() : 0;
  const float cx = xFor(caret_ + shift);
  if (cx - scrollX_ > visible) scrollX_ = cx - visible;
  if (cx - scrollX_ < 0) scrollX_ = cx;
  ensureShaped();
  scrollX_ = std::clamp(scrollX_, 0.0f, std::max(0.0f, shaped_->width - visible + 2));
}

gfx::Rect AddressStrip::caretRect() const {
  auto* self = const_cast<AddressStrip*>(this);
  const gfx::Rect f = fieldRect();
  const size_t shift = composing() ? composition_.length() : 0;
  const float x = f.x + kTextPadding + self->xFor(caret_ + shift) - scrollX_;
  return gfx::Rect(x, f.y + 5, 1, f.height - 10);
}

int AddressStrip::animationPhase(const StripState& state) const {
  if (state.loading) return 1000 + static_cast<int>(now_ * 30);
  if (editing_) return static_cast<int>(std::floor(std::max(0.0, now_ - blinkEpoch_) / kBlinkPeriod)) & 1;
  return -1;
}

// --- pointer ---------------------------------------------------------------------------------------------------------

void AddressStrip::mouseDown(gfx::Point p, int clicks) {
  pressed_ = hitTest(p);
  if (pressed_ != StripPart::Field) return;
  if (!editing_) {
    beginEditing(true);  // the first click selects the address, as the omnibox does
    dragging_ = false;
    return;
  }
  const gfx::Rect f = fieldRect();
  size_t at = offsetAt(p.x - f.x - kTextPadding + scrollX_);
  if (clicks >= 2) {
    setSelection(0, text_.length());
  } else {
    setSelection(at, at);
    dragging_ = true;
  }
}

void AddressStrip::mouseMove(gfx::Point p, bool buttonDown) {
  hover_ = hitTest(p);
  if (!buttonDown || !dragging_ || !editing_) return;
  const gfx::Rect f = fieldRect();
  moveCaret(offsetAt(p.x - f.x - kTextPadding + scrollX_), true);
}

StripPart AddressStrip::mouseUp(gfx::Point p) {
  StripPart pressed = pressed_;
  pressed_ = StripPart::None;
  dragging_ = false;
  return pressed != StripPart::Field && pressed != StripPart::None && hitTest(p) == pressed ? pressed : StripPart::None;
}

void AddressStrip::mouseLeft() { hover_ = StripPart::None; }

// --- painting --------------------------------------------------------------------------------------------------------

RefPtr<const paint::DisplayList> AddressStrip::paint(const StripState& state) {
  state_ = state;
  ensureShaped();
  const Theme t = themeFor(state.dark);
  paint::DisplayListBuilder b;
  const gfx::Paint bar = gfx::Paint::solid(t.bar);
  b.fillRect(gfx::Rect(0, 0, width_, kHeight), bar);
  b.fillRect(gfx::Rect(0, kHeight - 1, width_, 1), gfx::Paint::solid(t.border));

  gfx::StrokeStyle icon;
  icon.width = 1.8f;
  icon.cap = gfx::LineCap::Round;
  icon.join = gfx::LineJoin::Round;
  auto buttonColor = [&](bool enabled) { return enabled ? t.icon : t.icon.multipliedAlpha(0.35f); };
  for (StripPart part : {StripPart::Back, StripPart::Forward, StripPart::Reload}) {
    const gfx::Point c = buttonCenter(part);
    const bool enabled = part == StripPart::Back ? state.canGoBack : part == StripPart::Forward ? state.canGoForward : true;
    if (enabled && (hover_ == part || pressed_ == part)) {
      gfx::RoundedRect circle;
      circle.rect = gfx::Rect(c.x - kButtonRadius, c.y - kButtonRadius, 2 * kButtonRadius, 2 * kButtonRadius);
      circle.topLeft = circle.topRight = circle.bottomLeft = circle.bottomRight = gfx::Size(kButtonRadius, kButtonRadius);
      b.fillRoundedRect(circle, gfx::Paint::solid(pressed_ == part ? t.hover.multipliedAlpha(2) : t.hover));
    }
    gfx::Path path;
    if (part == StripPart::Back || part == StripPart::Forward) {
      const float s = part == StripPart::Back ? 1.0f : -1.0f;  // the arrow points away from the side it is on
      path.moveTo(gfx::Point(c.x + 5.5f * s, c.y));
      path.lineTo(gfx::Point(c.x - 5.5f * s, c.y));
      path.moveTo(gfx::Point(c.x - 0.5f * s, c.y - 5));
      path.lineTo(gfx::Point(c.x - 5.5f * s, c.y));
      path.lineTo(gfx::Point(c.x - 0.5f * s, c.y + 5));
    } else if (state.loading) {
      path.moveTo(gfx::Point(c.x - 4.5f, c.y - 4.5f));
      path.lineTo(gfx::Point(c.x + 4.5f, c.y + 4.5f));
      path.moveTo(gfx::Point(c.x + 4.5f, c.y - 4.5f));
      path.lineTo(gfx::Point(c.x - 4.5f, c.y + 4.5f));
    } else {
      // An open circle with an arrow head where it ends.
      const float r = 5.5f, start = -0.9f, end = 4.5f;
      path.arc(c, r, start, end, false);
      const gfx::Point tip(c.x + r * std::cos(end), c.y + r * std::sin(end));
      const gfx::Point dir(-std::sin(end), std::cos(end));  // travel direction at the end of the arc
      const gfx::Point out(std::cos(end), std::sin(end));
      path.moveTo(gfx::Point(tip.x + dir.x * 4 + out.x * 3, tip.y + dir.y * 4 + out.y * 3));
      path.lineTo(gfx::Point(tip.x + dir.x * 0, tip.y + dir.y * 0));
      path.lineTo(gfx::Point(tip.x + dir.x * 4 - out.x * 3, tip.y + dir.y * 4 - out.y * 3));
    }
    b.strokePath(std::move(path), icon, gfx::Paint::solid(buttonColor(enabled)));
  }

  // The field.
  const gfx::Rect f = fieldRect();
  if (f.width > 2 * kTextPadding) {
    gfx::RoundedRect pill;
    pill.rect = f;
    pill.topLeft = pill.topRight = pill.bottomLeft = pill.bottomRight = gfx::Size(f.height / 2, f.height / 2);
    b.fillRoundedRect(pill, gfx::Paint::solid(editing_ ? t.fieldFocused : t.field));
    if (editing_) {
      gfx::RoundedRect ring = pill;
      ring.rect.inflate(-1, -1);
      ring.topLeft = ring.topRight = ring.bottomLeft = ring.bottomRight = gfx::Size(f.height / 2 - 1, f.height / 2 - 1);
      gfx::StrokeStyle outline;
      outline.width = 2;
      b.strokePath(ring.toPath(), outline, gfx::Paint::solid(t.ring));
    }
    const Shaped& s = *shaped_;
    const gfx::Rect inner(f.x + kTextPadding, f.y, f.width - 2 * kTextPadding, f.height);
    const float baseline = std::round(f.y + (f.height - (s.ascent + s.descent)) / 2 + s.ascent);
    const float originX = inner.x - scrollX_;
    b.save();
    b.clipRect(inner);
    const size_t shift = composing() ? composition_.length() : 0;
    if (editing_ && anchor_ != caret_) {
      const float x0 = originX + xFor(std::min(anchor_, caret_)), x1 = originX + xFor(std::max(anchor_, caret_) + shift);
      b.fillRect(gfx::Rect(x0, f.y + 5, x1 - x0, f.height - 10), gfx::Paint::solid(t.selection));
    }
    for (const Shaped::Run& r : s.runs) {
      if (!r.result.font) continue;
      paint::DrawGlyphsItem item;
      item.font = RefPtr<const fonts::Font>(r.result.font.get());
      item.paint = gfx::Paint::solid(t.text);
      float pen = originX + r.x0;
      for (const fonts::ShapedGlyph& g : r.result.glyphs) {
        const gfx::Path& outline = r.result.font->glyphPath(g.glyph);
        if (!outline.isEmpty())
          item.glyphs.push_back({&outline, gfx::Point(pen + g.offset.x, baseline + g.offset.y), r.result.font->uniqueId(), g.glyph});
        pen += g.advance;
      }
      if (!item.glyphs.empty()) b.drawGlyphs(std::move(item));
    }
    if (composing()) {  // the composition is underlined
      const float x0 = originX + xFor(caret_), x1 = originX + xFor(caret_ + shift);
      b.fillRect(gfx::Rect(x0, baseline + 2, x1 - x0, 1), gfx::Paint::solid(t.text));
    }
    if (editing_) {
      const double phase = std::fmod(std::max(0.0, now_ - blinkEpoch_), 2 * kBlinkPeriod);
      if (phase < kBlinkPeriod)
        b.fillRect(gfx::Rect(originX + xFor(caret_ + shift), f.y + 5, 1, f.height - 10), gfx::Paint::solid(t.text));
    }
    b.restore();
  }

  // The load indicator: a bar that sweeps the strip's lower edge.
  if (state.loading) {
    const float span = std::max(width_, 1.0f), length = std::max(48.0f, span * 0.3f);
    const float phase = static_cast<float>(std::fmod(now_, 1.4) / 1.4);
    const float x = -length + phase * (span + length);
    gfx::Rect bar2(std::max(0.0f, x), kHeight - 3, std::min(x + length, span) - std::max(0.0f, x), 2);
    if (!bar2.isEmpty()) b.fillRect(bar2, gfx::Paint::solid(t.accent));
  }
  return b.finish();
}

}  // namespace web::browser

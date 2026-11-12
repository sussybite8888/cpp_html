// The address strip above the page (orchestrator note for browser-interactive-web): back, forward and reload buttons, the
// address field and a load indicator, drawn straight through the engine's display list and fonts (no HTML). The model is a
// single-line text editor over UTF-16 (caret, selection, word and line motion, clipboard, IME composition); `paint` records
// the strip as a DisplayList that the window rasterizes onto its own surface. Nothing here touches SDL.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "base/ref_counted.h"
#include "base/string.h"
#include "browser/input/event_handler.h"
#include "gfx/geometry.h"
#include "paint/display_list.h"

namespace web::browser {

enum class StripPart : uint8_t { None, Back, Forward, Reload, Field };

struct StripState {
  bool canGoBack = false, canGoForward = false;
  bool loading = false;  // the reload button turns into a stop button and the indicator runs
  bool dark = false;
};

// What the user typed in the field as a URL: a scheme-qualified input as is, an absolute or relative file path as a file:
// URL, "localhost", IP literals and host:port with http://, any other bare host with https://. Nullopt for empty text or
// text with whitespace inside (there is no search engine behind the field).
std::optional<std::string> locationFromInput(const String& typed);

class AddressStrip {
 public:
  struct Shaped;
  static constexpr float kHeight = 40;
  struct Clipboard {
    std::function<String()> get;
    std::function<void(const String&)> set;
  };
  explicit AddressStrip(Clipboard clipboard = {});

  void setWidth(float width);
  float width() const { return width_; }
  void setTime(double seconds) { now_ = seconds; }

  // The page's address, shown while the field is not being edited.
  void setLocation(const String& url);
  const String& location() const { return location_; }
  const String& text() const { return text_; }
  bool editing() const { return editing_; }
  void beginEditing(bool selectAll = true);
  void cancelEditing();

  struct KeyResult {
    bool consumed = false;
    std::optional<std::string> navigate;  // Enter: the URL to load
    bool cancelled = false;               // Escape
  };
  KeyResult handleKey(const PlatformKeyEvent&);
  void insertText(const String& text);        // typed or pasted text (control characters dropped)
  void setComposition(const String& text);    // IME composition at the caret, empty to end it
  bool composing() const { return !composition_.isEmpty(); }
  String selectedText() const;

  // Pointer. Coordinates are strip-local points.
  StripPart hitTest(gfx::Point) const;
  void mouseDown(gfx::Point, int clickCount);
  void mouseMove(gfx::Point, bool buttonDown);
  // The button released over the part it was pressed on, else None.
  StripPart mouseUp(gfx::Point);
  void mouseLeft();
  StripPart hovered() const { return hover_; }

  // The rectangle of the caret in strip points (IME candidate placement), valid while editing.
  gfx::Rect caretRect() const;
  // True while the strip changes on its own (the load indicator, the caret blink) and must be painted again.
  bool animates(const StripState&) const { return state_.loading || editing_; }
  // The strip as a display list in points (width x kHeight).
  RefPtr<const paint::DisplayList> paint(const StripState&);

  // Changes whenever the strip must be painted again without any input: every 33 ms while loading, at each caret blink.
  int animationPhase(const StripState&) const;

  size_t caret() const { return caret_; }
  size_t anchor() const { return anchor_; }
  void setSelection(size_t anchor, size_t caret);

 private:
  void touch() { blinkEpoch_ = now_; }
  void replaceSelection(const String& with);
  size_t step(size_t from, int direction, bool word) const;
  void moveCaret(size_t to, bool extend);
  size_t offsetAt(float x);
  gfx::Rect fieldRect() const;
  gfx::Point buttonCenter(StripPart) const;
  void ensureShaped();
  float xFor(size_t offset);
  void scrollToCaret();

  Clipboard clipboard_;
  float width_ = 800;
  double now_ = 0, blinkEpoch_ = 0;
  String location_, text_, composition_;
  bool editing_ = false;
  size_t anchor_ = 0, caret_ = 0;
  float scrollX_ = 0;
  StripPart hover_ = StripPart::None, pressed_ = StripPart::None;
  bool dragging_ = false;
  StripState state_;
  std::shared_ptr<Shaped> shaped_;
  String shapedText_;
};

}  // namespace web::browser

// Editor (docs/design/browser.md §7, ARCHITECTURE.md §13 "Selection and editing"): maps DOM positions to layout
// (OffsetMapping, hit-test text offsets), moves carets by grapheme/word/line/paragraph, edits <input>/<textarea>
// inner editors and contenteditable hosts, fires beforeinput/input, implements an execCommand subset and an
// in-process clipboard. Owner after wave 0: browser-editing. Wave 0: the clipboard is real; every edit command
// reports "not handled" (false) and execCommand is unsupported.
#pragma once

#include "base/string.h"
#include "gfx/geometry.h"

namespace web::browser {

class Frame;

enum class TextGranularity : uint8_t { Character, Word, Sentence, Line, Paragraph, LineBoundary, DocumentBoundary };
enum class SelectionDirection : uint8_t { Forward, Backward, Left, Right, Up, Down };
struct CaretRect {
  gfx::Rect rect;  // CSS px, document coordinates
  bool visible = false;
};

class Editor {
 public:
  explicit Editor(Frame& frame) : frame_(frame) {}
  bool insertText(const String&);
  bool deleteBackward(TextGranularity);
  bool deleteForward(TextGranularity);
  bool insertLineBreak();
  bool insertParagraph();
  bool execCommand(const String& command, bool showUI, const String& value);
  bool queryCommandEnabled(const String&);
  bool queryCommandState(const String&);
  bool queryCommandSupported(const String&);
  String queryCommandValue(const String&);
  void moveSelection(SelectionDirection, TextGranularity, bool extend);
  void selectAll();
  String selectedText() const;
  void copy();
  void cut();
  void paste();
  CaretRect caretRect() const;

  // The process-wide in-process clipboard (navigator.clipboard.writeText and copy/cut/paste).
  static const String& clipboardText();
  static void setClipboardText(const String&);

  Frame& frame() const { return frame_; }

 private:
  Frame& frame_;
};

}  // namespace web::browser

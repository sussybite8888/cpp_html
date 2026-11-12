// Editor (docs/design/browser.md §7, ARCHITECTURE.md §13 "Selection and editing"): maps DOM positions to layout
// (OffsetMapping, hit-test text offsets), moves carets by grapheme/word/line/paragraph, edits <input>/<textarea>
// inner editors and contenteditable hosts, fires beforeinput/input, implements an execCommand subset and an
// in-process clipboard. Owner after wave 0: browser-editing.
//
// One Editor per Frame. The first one installs the process-wide seams other modules call: the EventHandler's mouse
// selection hooks (input/event_handler.h), Selection.modify (dom/range.h) and execCommand with the queryCommand*
// family (html/elements/scripting/document_apis.h).
//
// Where an edit happens: in the focused text control (its value and selection), else in the editing host that holds
// the document's selection (HTML §6.8.5; a focused editing host or a designMode document without a selection inside
// gets a caret at its start first). User edits fire beforeinput (cancelable) and input with the Input Events Level 2
// inputType, data and target ranges; execCommand fires input only (Chrome). Successive typing and deleting coalesce
// into one undo step until the selection moves.
#pragma once

#include <memory>
#include <vector>

#include "base/string.h"
#include "gfx/color.h"
#include "gfx/geometry.h"

namespace web::dom {
class Element;
class Node;
class Range;
}  // namespace web::dom

namespace web::browser {

class Frame;
struct EditorState;

enum class TextGranularity : uint8_t { Character, Word, Sentence, Line, Paragraph, LineBoundary, DocumentBoundary };
enum class SelectionDirection : uint8_t { Forward, Backward, Left, Right, Up, Down };
struct CaretRect {
  gfx::Rect rect;  // CSS px, document coordinates
  bool visible = false;
  gfx::Color color = gfx::Color::black();  // caret-color (auto: the element's color); addition (browser-editing)
};

class Editor {
 public:
  explicit Editor(Frame& frame);
  ~Editor();
  Editor(const Editor&) = delete;
  Editor& operator=(const Editor&) = delete;

  // User edits (keyboard and IME): beforeinput, the change, input. True when the edit ran or a listener cancelled it.
  bool insertText(const String&);
  bool deleteBackward(TextGranularity);
  bool deleteForward(TextGranularity);
  bool insertLineBreak();
  bool insertParagraph();
  // document.execCommand (no beforeinput; input after a change). True when the command was enabled and ran.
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

  // --- additions (browser-editing) ---------------------------------------------------------------------------------
  bool queryCommandIndeterm(const String&);
  bool undo();
  bool redo();
  bool canUndo() const;
  bool canRedo() const;
  // Keyboard commands of the platform (macOS Command, or Control): C copy, X cut, V paste, Z undo, Shift+Z / Y redo,
  // A select all, B / I / U bold / italic / underline in rich text. True when the key was a command it ran.
  bool handleKeyboardShortcut(const String& key, uint32_t modifiers);
  // Selection.modify(alter, direction, granularity) (Chrome; the arguments validated by dom::Selection::modify).
  void modifySelection(const String& alter, const String& direction, const String& granularity);
  // Mouse selection (the EventHandler's hooks): a press places the caret, selects a word (2 clicks) or a paragraph
  // (3 clicks), or extends the selection with Shift; a drag extends it at the press's granularity.
  void mousePressed(dom::Node* target, gfx::Point positionInViewport, int clickCount, uint32_t modifiers);
  void mouseDragged(gfx::Point positionInViewport);
  void mouseReleased(gfx::Point positionInViewport);
  // Selection painting data (CSS Pseudo 4 ::selection): the range to highlight (the document selection, or a range in
  // the focused text control's inner editor), for paint::PaintOptions::selection; null when nothing is selected.
  const dom::Range* selectionForPainting();
  // The highlight rectangles of that range and the caret, in viewport coordinates (overlay painting).
  std::vector<gfx::DoubleRect> selectionRectsInViewport();
  CaretRect caretRectInViewport() const;
  // Scrolls the focus end of the selection into view (each scroll container, then the viewport).
  void revealSelection();
  // The frame's document went away (navigation or detach): the undo stack and every reference into it are dropped
  // (Frame::teardownDocument).
  void documentDetached();
  // Script focus() moved the focus to `element` (Blink's Element::UpdateSelectionOnFocus): an editing host whose
  // editable content does not hold the selection gets a caret at its start now, so a selection script makes after the
  // focus() decides where typing goes.
  void elementFocused(dom::Element& element);

 private:
  friend struct EditorState;
  Frame& frame_;
  std::unique_ptr<EditorState> state_;
};

}  // namespace web::browser

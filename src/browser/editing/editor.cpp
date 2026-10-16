// Editing. Wave-0 stubs (w0-webapi-browser); owner: browser-editing.
#include "browser/editing/editor.h"

#include <memory>

namespace web::browser {

namespace {
String& clipboard() {
  static auto* text = new String(String::emptyString());
  return *text;
}
}  // namespace

const String& Editor::clipboardText() { return clipboard(); }
void Editor::setClipboardText(const String& text) { clipboard() = text; }

bool Editor::insertText(const String&) { return false; }
bool Editor::deleteBackward(TextGranularity) { return false; }
bool Editor::deleteForward(TextGranularity) { return false; }
bool Editor::insertLineBreak() { return false; }
bool Editor::insertParagraph() { return false; }
bool Editor::execCommand(const String&, bool, const String&) { return false; }
bool Editor::queryCommandEnabled(const String&) { return false; }
bool Editor::queryCommandState(const String&) { return false; }
bool Editor::queryCommandSupported(const String&) { return false; }
String Editor::queryCommandValue(const String&) { return String::emptyString(); }
void Editor::moveSelection(SelectionDirection, TextGranularity, bool) {}
void Editor::selectAll() {}
String Editor::selectedText() const { return String::emptyString(); }
void Editor::copy() {}
void Editor::cut() {}
void Editor::paste() {}
CaretRect Editor::caretRect() const { return {}; }

}  // namespace web::browser

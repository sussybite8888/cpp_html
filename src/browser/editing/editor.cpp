// The Editor (docs/design/browser.md §7): where an edit happens, the Input Events Level 2 event sequence around it
// (beforeinput, the change, input; UI Events textInput before typed and pasted text, as Chrome), the undo stack, the
// clipboard events (Clipboard API §5: copy, cut, paste), execCommand (the execCommand spec's subset Chrome's pages use),
// caret movement through Selection.modify and the keyboard, and mouse selection.
#include "browser/editing/editor.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/exception_state.h"
#include "browser/editing/editing_internal.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/page.h"
#include "browser/scroll/scroll_manager.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "dom/geometry/caret_position.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/scripting/document_apis.h"
#include "html/forms/input_types.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/hit_test/hit_test.h"
#include "style/computed_style.h"

namespace web::browser {

using editing::Editability;
using editing::FlatText;
using editing::Granularity;
using editing::InlineStyle;
using editing::Position;

namespace {

String& clipboard() {
  static auto* text = new String(String::emptyString());
  return *text;
}

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr size_t kMaxUndoSteps = 100;

enum class Op : uint8_t { InsertText, InsertParagraph, InsertLineBreak, DeleteBackward, DeleteForward, DeleteByCut,
                          InsertFromPaste, Format, CreateLink, Unlink };

struct Command {
  Op op = Op::InsertText;
  String text;
  Granularity granularity = Granularity::Character;
  InlineStyle style = InlineStyle::Bold;
  bool user = true;  // user input (beforeinput fires) rather than execCommand
};

const char* styleInputType(InlineStyle s) {
  switch (s) {
    case InlineStyle::Bold: return "formatBold";
    case InlineStyle::Italic: return "formatItalic";
    case InlineStyle::Underline: return "formatUnderline";
    case InlineStyle::StrikeThrough: return "formatStrikeThrough";
  }
  return "";
}

// Input Events Level 2 §4.1 inputType values.
String inputTypeOf(const Command& c, bool textArea) {
  switch (c.op) {
    case Op::InsertText: return "insertText";
    case Op::InsertParagraph: return textArea ? "insertLineBreak" : "insertParagraph";  // a textarea is plain text (Blink)
    case Op::InsertLineBreak: return "insertLineBreak";
    case Op::DeleteBackward:
      return c.granularity == Granularity::Word ? "deleteWordBackward"
             : c.granularity == Granularity::LineBoundary ? "deleteSoftLineBackward" : "deleteContentBackward";
    case Op::DeleteForward:
      return c.granularity == Granularity::Word ? "deleteWordForward"
             : c.granularity == Granularity::LineBoundary ? "deleteSoftLineForward" : "deleteContentForward";
    case Op::DeleteByCut: return "deleteByCut";
    case Op::InsertFromPaste: return "insertFromPaste";
    case Op::Format: return styleInputType(c.style);
    case Op::CreateLink: return "insertLink";
    case Op::Unlink: return String::emptyString();
  }
  return String::emptyString();
}

Granularity granularityOf(TextGranularity g) {
  switch (g) {
    case TextGranularity::Character: return Granularity::Character;
    case TextGranularity::Word: return Granularity::Word;
    case TextGranularity::Sentence: return Granularity::Sentence;
    case TextGranularity::Line: return Granularity::Line;
    case TextGranularity::Paragraph: return Granularity::Paragraph;
    case TextGranularity::LineBoundary: return Granularity::LineBoundary;
    case TextGranularity::DocumentBoundary: return Granularity::DocumentBoundary;
  }
  return Granularity::Character;
}

// A pasted or inserted string with CR LF and CR as LF (HTML's newline normalization of text control values).
String normalizeNewlines(const String& s) {
  if (!s.contains(u'\r')) return s;
  return s.replace(u"\r\n", u"\n").replace(u'\r', u'\n');
}

String withoutLineBreaks(const String& s) {
  if (!s.contains(u'\n') && !s.contains(u'\r')) return s;
  StringBuilder b;
  for (size_t i = 0; i < s.length(); ++i)
    if (s[i] != u'\n' && s[i] != u'\r') b.append(s[i]);
  return b.toString();
}

bool isDocumentPosition(const Position& p, const dom::Document& doc) {
  return editing::isValidPosition(p) && p.node->isConnected() && &p.node->document() == &doc && !p.node->isInShadowTree();
}

struct UndoStep {
  RefPtr<dom::Element> control;  // a text-control step
  String valueBefore, valueAfter;
  unsigned startBefore = 0, endBefore = 0, startAfter = 0, endAfter = 0;
  bool backwardBefore = false;
  RefPtr<dom::Element> host;  // a rich-text step
  std::vector<editing::DomOp> ops;
  Position anchorBefore, focusBefore, anchorAfter, focusAfter;
  String inputType;
  bool open = false;  // typing may still extend it
};

}  // namespace

struct EditorState {
  RefPtr<dom::Document> document;
  std::vector<UndoStep> undo, redo;
  // Line moves keep their x (Blink's LineDirectionPointForBlockDirectionNavigation) while the caret stays where the
  // last one put it.
  double goalX = kNaN;
  RefPtr<dom::Node> verticalNode;
  unsigned verticalOffset = 0;
  bool upstream = false;  // the caret sits at the end of a wrapped line (after End)
  // email and number inputs have no selection API (§4.10.5.2.10): the editor keeps their caret.
  RefPtr<dom::Element> pseudoControl;
  unsigned pseudoStart = 0, pseudoEnd = 0;
  bool pseudoBackward = false;
  // Styles toggled at a caret apply to the next typed text (Blink's typing style).
  std::vector<std::pair<InlineStyle, bool>> typingStyle;
  // Mouse selection.
  bool mouseActive = false;
  int clickGranularity = 1;
  RefPtr<dom::Element> mouseControl;
  unsigned controlAnchorStart = 0, controlAnchorEnd = 0;
  Position anchorStart, anchorEnd;
  RefPtr<dom::Range> paintRange;
  RefPtr<dom::Element> focusSeen;  // the focused element when an edit last looked (see contextOf)
  bool applying = false;  // inside a DOM change: nested edits from synchronous script are refused

  // A new document: nothing of the old one's editing state applies (and none of it keeps the old document alive).
  void reset() {
    document = nullptr;
    undo.clear();
    redo.clear();
    typingStyle.clear();
    pseudoControl = mouseControl = nullptr;
    mouseActive = false;
    paintRange = nullptr;
    focusSeen = nullptr;
    verticalNode = nullptr;
    anchorStart = anchorEnd = Position();
    goalX = kNaN;
    upstream = false;
  }
};

namespace {

// --- seams installed once per process -------------------------------------------------------------------------------

Editor* editorFor(dom::Document& d) {
  auto* frame = dynamic_cast<Frame*>(d.host());
  return frame && frame->document() == &d && !frame->isDetached() ? &frame->editor() : nullptr;
}

class MouseHooks final : public MouseSelectionHooks {
 public:
  void mousePressed(Frame& f, dom::Node* target, gfx::Point p, int clicks, uint32_t modifiers) override {
    f.editor().mousePressed(target, p, clicks, modifiers);
  }
  void mouseDragged(Frame& f, gfx::Point p) override { f.editor().mouseDragged(p); }
  void mouseReleased(Frame& f, gfx::Point p) override { f.editor().mouseReleased(p); }
};

class CommandHandler final : public html::EditingCommandHandler {
 public:
  bool execCommand(dom::Document& d, const String& command, bool showUI, const String& value) override {
    Editor* e = editorFor(d);
    return e && e->execCommand(command, showUI, value);
  }
  bool queryCommandEnabled(dom::Document& d, const String& command) override {
    Editor* e = editorFor(d);
    return e && e->queryCommandEnabled(command);
  }
  bool queryCommandIndeterm(dom::Document& d, const String& command) override {
    Editor* e = editorFor(d);
    return e && e->queryCommandIndeterm(command);
  }
  bool queryCommandState(dom::Document& d, const String& command) override {
    Editor* e = editorFor(d);
    return e && e->queryCommandState(command);
  }
  String queryCommandValue(dom::Document& d, const String& command) override {
    Editor* e = editorFor(d);
    return e ? e->queryCommandValue(command) : String::emptyString();
  }
};

void installSeams() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  static MouseHooks mouseHooks;
  static CommandHandler commandHandler;
  EventHandler::setMouseSelectionHooks(&mouseHooks);
  html::setEditingCommandHandler(&commandHandler);
  dom::Selection::setModifyHook([](dom::Selection& selection, const String& alter, const String& direction, const String& granularity) {
    dom::Node* anchor = selection.anchorNode();
    if (!anchor) return;
    if (Editor* e = editorFor(anchor->document())) e->modifySelection(alter, direction, granularity);
  });
}

// --- events ------------------------------------------------------------------------------------------------------------

std::vector<RefPtr<dom::StaticRange>> staticRanges(const Position& a, const Position& b) {
  std::vector<RefPtr<dom::StaticRange>> out;
  if (!editing::isValidPosition(a) || !editing::isValidPosition(b)) return out;
  ExceptionState es;
  RefPtr<dom::StaticRange> r = editing::comparePositions(a, b) <= 0 ? dom::StaticRange::create(a, b, es) : dom::StaticRange::create(b, a, es);
  if (r && !es.hadException()) out.push_back(r);
  return out;
}

// Input Events Level 2 §4: beforeinput (cancelable) and input (not), bubbling and composed, at the editing host or the
// text control.
bool fireInputEvent(dom::Element& target, const char* type, const String& inputType, const String& data, bool cancelable,
                    std::vector<RefPtr<dom::StaticRange>> ranges = {}) {
  dom::InputEvent::Init init;
  init.bubbles = true;
  init.cancelable = cancelable;
  init.composed = true;
  init.view = target.document().windowEventTarget();
  init.inputType = inputType;
  init.data = data;
  init.targetRanges = std::move(ranges);
  RefPtr<dom::InputEvent> event = dom::InputEvent::create(AtomicString(type), init);
  return target.dispatchEvent(*event);
}

// Chrome's legacy textInput (a TextEvent) before typed and pasted text: cancelling it cancels the insertion.
bool fireTextInput(dom::Element& target, const String& data) {
  dom::UIEvent::Init init;
  init.bubbles = true;
  init.cancelable = true;
  init.composed = true;
  RefPtr<dom::TextEvent> event = makeRef<dom::TextEvent>(AtomicString("textInput"), init);
  event->initTextEvent(AtomicString("textInput"), true, true, target.document().windowEventTarget(), data);
  event->setTrusted(true);
  return target.dispatchEvent(*event);
}

// Clipboard API §5.1: copy, cut and paste are bubbling, cancelable, composed ClipboardEvents.
bool fireClipboardEvent(dom::Element& target, const char* type) {
  dom::ClipboardEvent::Init init;
  init.bubbles = true;
  init.cancelable = true;
  init.composed = true;
  RefPtr<dom::ClipboardEvent> event = dom::ClipboardEvent::create(AtomicString(type), init);
  return target.dispatchEvent(*event);
}

// HTML §6.8 / Blink's DispatchSelectStart: selectstart (bubbling, cancelable) at the node a user selection starts in;
// cancelling it keeps the selection as it was.
bool fireSelectStart(dom::Node& node) {
  if (!node.isConnected()) return false;
  RefPtr<dom::Node> keep(&node);
  dom::EventInit init;
  init.bubbles = true;
  init.cancelable = true;
  RefPtr<dom::Event> event = makeRef<dom::Event>(AtomicString("selectstart"), init);
  return node.dispatchEvent(*event);
}

}  // namespace

// --- context ---------------------------------------------------------------------------------------------------------------

namespace {

struct Context {
  enum class Kind : uint8_t { None, TextControl, Rich, ReadOnly } kind = Kind::None;
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> control;
  RefPtr<dom::Element> host;
  Editability editability = Editability::None;
  dom::Element* target() const { return control ? control.get() : host.get(); }
};

dom::Element* bodyOrRoot(dom::Document& doc) { return doc.body() ? doc.body() : doc.documentElement(); }

// The document's selection: the one script sees (document.getSelection() forwards to Document::getSelection).
RefPtr<dom::Selection> activeSelection(EditorState&, dom::Document& doc) { return doc.getSelection(); }

void setDocumentSelection(EditorState& s, dom::Document& doc, const Position& anchor, const Position& focus) {
  RefPtr<dom::Selection> sel = activeSelection(s, doc);
  if (!sel || !isDocumentPosition(anchor, doc) || !isDocumentPosition(focus, doc)) return;
  ExceptionState es;
  if (anchor == focus) sel->collapse(anchor.node.get(), anchor.offset, es);
  else sel->setBaseAndExtent(*anchor.node, anchor.offset, *focus.node, focus.offset, es);
}

struct DocSelection {
  Position anchor, focus, start, end;
  bool valid = false;
  bool collapsed() const { return start == end; }
};

DocSelection documentSelection(EditorState& s, dom::Document& doc) {
  DocSelection d;
  RefPtr<dom::Selection> sel = activeSelection(s, doc);
  if (!sel || !sel->rangeCount() || !sel->anchorNode() || !sel->focusNode()) return d;
  d.anchor = {sel->anchorNode(), sel->anchorOffset()};
  d.focus = {sel->focusNode(), sel->focusOffset()};
  const bool forward = editing::comparePositions(d.anchor, d.focus) <= 0;
  d.start = forward ? d.anchor : d.focus;
  d.end = forward ? d.focus : d.anchor;
  d.valid = editing::isValidPosition(d.anchor) && editing::isValidPosition(d.focus);
  // Blink's VisibleSelection::AdjustSelectionToAvoidCrossingEditingBoundaries: a selection based in an editing host
  // that reaches out of it, or into non-editable content inside it, is pulled back to the host's editable content.
  if (dom::Element* host = d.valid ? editing::editingHostOf(*d.anchor.node) : nullptr;
      host && (editing::editingHostOf(*d.focus.node) != host || editing::nonEditableIslandOf(*d.focus.node, *host))) {
    d.start = editing::clampToEditingHost(d.start, *host, false);
    d.end = editing::clampToEditingHost(d.end, *host, true);
    if (editing::comparePositions(d.start, d.end) > 0) d.end = d.start;
    d.anchor = forward ? d.start : d.end;
    d.focus = forward ? d.end : d.start;
  }
  return d;
}


}  // namespace

static Context contextOf(Frame& frame, EditorState& s, bool placeCaret) {
  Context c;
  dom::Document* doc = frame.document();
  if (!doc || frame.isDetached()) return c;
  c.doc = doc;
  if (s.document != doc) {
    s.reset();
    s.document = doc;
  }
  dom::Element* focused = doc->focusedElement();
  if (focused && focused->isConnected() && editing::isTextControl(focused)) {
    c.kind = Context::Kind::TextControl;
    c.control = focused;
    return c;
  }
  const DocSelection current = documentSelection(s, *doc);
  if (current.valid) {
    dom::Element* host = editing::editingHostOf(*current.focus.node);
    if (host && editing::editingHostOf(*current.anchor.node) == host) {
      s.focusSeen = focused;
      c.kind = Context::Kind::Rich;
      c.host = host;
      c.editability = editing::editabilityOf(*current.focus.node);
      return c;
    }
  }
  // A focused editing host (or a designMode document) without the selection in it: the caret goes to its start
  // (Blink's Element::UpdateSelectionOnFocus, done here on the first edit after the focus moved). A selection that is
  // inside the host but in non-editable content (a contenteditable=false island), or that script or the user put
  // elsewhere after the focus, is not editable: nothing happens (Chrome).
  dom::Element* host = focused && focused->isConnected() ? editing::editingHostOf(*focused) : nullptr;
  if (!host && doc->designMode() == "on" && bodyOrRoot(*doc)) host = editing::editingHostOf(*bodyOrRoot(*doc));
  const bool focusMoved = focused != s.focusSeen.get();
  if (placeCaret) s.focusSeen = focused;
  if (host && current.valid &&
      (!focusMoved || host->contains(current.focus.node.get()) || host->contains(current.anchor.node.get())))
    host = nullptr;
  if (host && doc->getSelection()) {
    if (!placeCaret) {
      c.kind = Context::Kind::Rich;
      c.host = host;
      c.editability = editing::editabilityOf(*host);
      return c;
    }
    doc->updateStyleAndLayoutIfNeeded();
    FlatText flat;
    flat.build(*host);
    Position p = flat.positionAt(0);
    if (!isDocumentPosition(p, *doc)) p = {host, 0};
    setDocumentSelection(s, *doc, p, p);
    c.kind = Context::Kind::Rich;
    c.host = host;
    c.editability = editing::editabilityOf(*host);
    return c;
  }
  if (current.valid) c.kind = Context::Kind::ReadOnly;
  return c;
}

namespace {

// The selection of a text control: its own (selectionStart/End/Direction), or the editor's for email and number.
editing::TextControlState controlState(EditorState& s, dom::Element& control) {
  editing::TextControlState st = editing::textControlState(control);
  const bool hasApi = editing::isTextArea(&control) || st.value.isNull() ||
                      dynamic_cast<html::HTMLInputElement*>(&control) == nullptr ||
                      html::forms::selectionApplies(static_cast<html::HTMLInputElement&>(control).inputType());
  if (hasApi) return st;
  const unsigned len = static_cast<unsigned>(st.value.length());
  if (s.pseudoControl != &control) {
    s.pseudoControl = &control;
    s.pseudoStart = s.pseudoEnd = len;
    s.pseudoBackward = false;
  }
  st.end = std::min(s.pseudoEnd, len);
  st.start = std::min(s.pseudoStart, st.end);
  st.backward = s.pseudoBackward;
  return st;
}

// email and number set their value as a user edit (replaceTextControlRange), which fires `input` itself.
bool firesOwnInput(dom::Element& control) {
  auto* input = dynamic_cast<html::HTMLInputElement*>(&control);
  return input && !html::forms::selectionApplies(input->inputType());
}

void setControlSelection(EditorState& s, dom::Element& control, unsigned start, unsigned end, bool backward) {
  if (start > end) std::swap(start, end);
  editing::setTextControlSelection(control, start, end, backward);
  s.pseudoControl = &control;
  s.pseudoStart = start;
  s.pseudoEnd = end;
  s.pseudoBackward = backward;
}

bool isRtl(const dom::Node* n) {
  const dom::Element* e = n && n->isElementNode() ? static_cast<const dom::Element*>(n) : n ? n->parentElement() : nullptr;
  const style::ComputedStyle* s = e ? e->computedStyle().get() : nullptr;
  return s && s->direction() == gfx::TextDirection::Rtl;
}

// The new focus of a selection moved or extended by `granularity` (Blink's SelectionModifier: a range collapses to the
// side it moves towards for character moves; other moves start from that side).
size_t movedFocus(EditorState& s, const editing::TextModel& model, size_t anchor, size_t focus, bool forward, Granularity g,
                  bool extend, const dom::Node* where, unsigned whereOffset) {
  size_t from = focus;
  if (!extend && anchor != focus) {
    const size_t lo = std::min(anchor, focus), hi = std::max(anchor, focus);
    if (g == Granularity::Character) return forward ? hi : lo;
    from = forward ? hi : lo;
  }
  double goal = g == Granularity::Line && s.verticalNode == where && s.verticalOffset == whereOffset ? s.goalX : kNaN;
  size_t to = editing::moveIndex(model, from, forward, g, goal);
  s.goalX = goal;
  s.upstream = g == Granularity::LineBoundary && forward;
  return to;
}

}  // namespace

Editor::Editor(Frame& frame) : frame_(frame), state_(std::make_unique<EditorState>()) { installSeams(); }
Editor::~Editor() = default;

void Editor::documentDetached() {
  if (!state_->applying) state_->reset();
}

void Editor::elementFocused(dom::Element& element) {
  EditorState& s = *state_;
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || s.applying || frame_.isDetached() || doc->focusedElement() != &element || !element.isConnected()) return;
  if (s.document != doc) {
    s.reset();
    s.document = doc;
  }
  if (editing::isTextControl(&element) || editing::editingHostOf(element) != &element) return;
  s.focusSeen = &element;
  const DocSelection current = documentSelection(s, *doc);
  if (current.valid && editing::editingHostOf(*current.focus.node) == &element) return;
  doc->updateStyleAndLayoutIfNeeded();
  if (doc->focusedElement() != &element || !element.isConnected()) return;
  FlatText flat;
  flat.build(element);
  Position p = flat.positionAt(0);
  if (!isDocumentPosition(p, *doc)) p = {&element, 0};
  setDocumentSelection(s, *doc, p, p);
}

const String& Editor::clipboardText() { return clipboard(); }
void Editor::setClipboardText(const String& text) { clipboard() = text.isNull() ? String::emptyString() : text; }

// --- edits ----------------------------------------------------------------------------------------------------------------

namespace {

void pushUndo(EditorState& s, UndoStep step) {
  s.redo.clear();
  s.undo.push_back(std::move(step));
  if (s.undo.size() > kMaxUndoSteps) s.undo.erase(s.undo.begin());
}

bool coalescable(const String& inputType) {
  return inputType == "insertText" || inputType == "deleteContentBackward" || inputType == "deleteContentForward";
}

void closeTyping(EditorState& s) {
  if (!s.undo.empty()) s.undo.back().open = false;
  s.typingStyle.clear();
}

}  // namespace

// The edit in a text control: the value's [start, end) replaced, as Blink's TypingCommand and TextFieldInputType do it
// (line breaks dropped in a single-line field, maxlength truncation of what the user inserts, HTML §4.10.5.3.6).
static bool editTextControl(Editor& editor, EditorState& s, Context& ctx, const Command& cmd) {
  RefPtr<dom::Element> control = ctx.control;
  if (!editing::textControlIsMutable(*control)) return false;
  if (cmd.op == Op::Format || cmd.op == Op::CreateLink || cmd.op == Op::Unlink) return false;
  const bool area = editing::isTextArea(control.get());
  if ((cmd.op == Op::InsertParagraph || cmd.op == Op::InsertLineBreak) && !area) return false;
  const String inputType = inputTypeOf(cmd, area);
  struct Plan {
    unsigned start = 0, end = 0;
    String insert;
    bool valid = false;
  };
  auto plan = [&]() {
    Plan p;
    editing::TextControlState st = controlState(s, *control);
    p.start = st.start;
    p.end = st.end;
    p.insert = String::emptyString();
    switch (cmd.op) {
      case Op::InsertText:
      case Op::InsertFromPaste:
        p.insert = area ? normalizeNewlines(cmd.text) : withoutLineBreaks(cmd.text);
        break;
      case Op::InsertParagraph:
      case Op::InsertLineBreak:
        p.insert = u"\n";
        break;
      case Op::DeleteBackward:
      case Op::DeleteForward:
        if (p.start == p.end) {
          editing::TextModel model;
          model.text = &st.value;
          model.rectAt = [&](size_t i, bool up) { return editing::textControlCaretRect(*control, static_cast<unsigned>(i), up); };
          double goal = kNaN;
          size_t to = editing::moveIndex(model, p.start, cmd.op == Op::DeleteForward, cmd.granularity, goal);
          p.start = static_cast<unsigned>(std::min<size_t>(p.start, to));
          p.end = static_cast<unsigned>(std::max<size_t>(p.end, to));
        }
        break;
      case Op::DeleteByCut:
        break;
      default:
        return p;
    }
    // maxlength (HTML §4.10.5.3.6): the user cannot insert more than the room left.
    if (!p.insert.isEmpty()) {
      const long max = editing::textControlMaxLength(*control);
      if (max >= 0) {
        const long room = std::max<long>(0, max - static_cast<long>(st.value.length() - (p.end - p.start)));
        if (static_cast<long>(p.insert.length()) > room) {
          size_t keep = static_cast<size_t>(room);
          if (keep > 0 && p.insert[keep - 1] >= 0xD800 && p.insert[keep - 1] <= 0xDBFF) --keep;
          p.insert = p.insert.substring(0, keep);
        }
      }
    }
    p.valid = p.start != p.end || !p.insert.isEmpty();
    return p;
  };
  Plan p = plan();
  if (!p.valid) return cmd.op != Op::DeleteBackward && cmd.op != Op::DeleteForward && cmd.op != Op::DeleteByCut;
  const bool insertsData = cmd.op == Op::InsertText || cmd.op == Op::InsertFromPaste;
  if (cmd.user) {
    if (!fireInputEvent(*control, "beforeinput", inputType, insertsData ? cmd.text : String(), true)) return true;
    if (!control->isConnected() || ctx.doc->focusedElement() != control.get() || !editing::textControlIsMutable(*control)) return true;
    p = plan();
    if (!p.valid) return true;
  }
  editing::TextControlState before = controlState(s, *control);
  s.applying = true;
  editing::replaceTextControlRange(*control, p.start, p.end, p.insert);
  s.applying = false;
  editing::TextControlState after = editing::textControlState(*control);
  const unsigned caret = std::min<unsigned>(p.start + static_cast<unsigned>(p.insert.length()), static_cast<unsigned>(after.value.length()));
  s.pseudoControl = control;
  s.pseudoStart = s.pseudoEnd = caret;
  s.pseudoBackward = false;
  if (after.value == before.value) return true;
  const bool inputFired = firesOwnInput(*control);
  UndoStep* top = s.undo.empty() ? nullptr : &s.undo.back();
  if (top && top->open && top->control == control && top->inputType == inputType && coalescable(inputType) &&
      top->valueAfter == before.value && top->endAfter == before.start && top->startAfter == before.end) {
    top->valueAfter = after.value;
    top->startAfter = top->endAfter = caret;
  } else {
    UndoStep step;
    step.control = control;
    step.valueBefore = before.value;
    step.valueAfter = after.value;
    step.startBefore = before.start;
    step.endBefore = before.end;
    step.backwardBefore = before.backward;
    step.startAfter = step.endAfter = caret;
    step.inputType = inputType;
    step.open = coalescable(inputType);
    pushUndo(s, std::move(step));
  }
  if (!inputFired) fireInputEvent(*control, "input", inputType, insertsData ? p.insert : String(), false);
  editor.revealSelection();
  return true;
}

// The edit in an editing host: plan the range, beforeinput with its target range, the DOM command, input.
static bool editRich(Editor& editor, EditorState& s, Context& ctx, const Command& cmd) {
  RefPtr<dom::Element> host = ctx.host;
  RefPtr<dom::Document> doc = ctx.doc;
  const bool plaintext = ctx.editability == Editability::PlaintextOnly;
  if (plaintext && (cmd.op == Op::Format || cmd.op == Op::CreateLink || cmd.op == Op::Unlink)) return false;
  const String inputType = inputTypeOf(cmd, false);
  struct Plan {
    Position start, end, anchor, focus;
    Position keepCaret;  // a block island removed whole: the caret stays where it was
    bool valid = false;
  };
  auto plan = [&]() {
    Plan p;
    doc->updateStyleAndLayoutIfNeeded();
    DocSelection sel = documentSelection(s, *doc);
    if (!sel.valid || !host->isConnected() || !host->contains(sel.start.node.get()) || !host->contains(sel.end.node.get())) return p;
    p.start = sel.start;
    p.end = sel.end;
    p.anchor = sel.anchor;
    p.focus = sel.focus;
    if ((cmd.op == Op::DeleteBackward || cmd.op == Op::DeleteForward) && sel.collapsed()) {
      FlatText flat;
      flat.build(*host);
      const size_t at = flat.indexOf(sel.start);
      editing::TextModel model;
      model.text = &flat.text();
      model.rectAt = [&](size_t i, bool up) { return editing::caretRectAt(flat.positionAt(i), up); };
      double goal = kNaN;
      const size_t to = editing::moveIndex(model, at, cmd.op == Op::DeleteForward, cmd.granularity, goal);
      if (to == at) return p;
      const size_t lo = std::min(at, to), hi = std::max(at, to);
      p.start = flat.positionAt(lo);
      p.end = flat.positionAt(hi);
      if (cmd.op == Op::DeleteForward) p.start = sel.start;
      else p.end = sel.start;
      // Deleting the paragraph boundary next to a block-level contenteditable=false island removes the island whole and
      // leaves both paragraphs as they are (Chrome); its content never joins the editable paragraph.
      bool boundaryOnly = true;
      for (size_t i = lo; i < hi && boundaryOnly; ++i) boundaryOnly = flat.isBlockSeparator(i);
      const size_t beyond = cmd.op == Op::DeleteForward ? hi : lo - 1;
      dom::Node* object = boundaryOnly && (cmd.op == Op::DeleteForward || lo > 0) ? flat.objectAt(beyond) : nullptr;
      if (object && object->parentNode() && editing::nonEditableIslandOf(*object, *host) == object && editing::isBlockLevel(*object)) {
        const unsigned index = editing::childIndex(*object);
        p.start = {object->parentNode(), index};
        p.end = {object->parentNode(), index + 1};
        if (sel.start.node != object->parentNode()) p.keepCaret = sel.start;  // its offset does not shift
      }
    }
    const bool needsRange = cmd.op == Op::DeleteBackward || cmd.op == Op::DeleteForward || cmd.op == Op::DeleteByCut;
    if (needsRange && editing::comparePositions(p.start, p.end) == 0) return p;
    p.valid = true;
    return p;
  };
  Plan p = plan();
  if (!p.valid) return cmd.op == Op::InsertText || cmd.op == Op::InsertParagraph || cmd.op == Op::InsertLineBreak;
  // A style toggled at a caret waits for the next typed text.
  if (cmd.op == Op::Format && p.start == p.end) {
    const bool current = editing::rangeHasInlineStyle(*host, p.start, p.end, cmd.style);
    auto it = std::find_if(s.typingStyle.begin(), s.typingStyle.end(), [&](const auto& e) { return e.first == cmd.style; });
    if (it != s.typingStyle.end()) s.typingStyle.erase(it);
    else s.typingStyle.push_back({cmd.style, !current});
    return true;
  }
  const bool insertsData = cmd.op == Op::InsertText;
  if (cmd.user) {
    if (!fireInputEvent(*host, "beforeinput", inputType, insertsData ? cmd.text : String(), true, staticRanges(p.start, p.end)))
      return true;
    p = plan();
    if (!p.valid) return true;
  }
  UndoStep step;
  step.host = host;
  step.anchorBefore = p.anchor;
  step.focusBefore = p.focus;
  step.inputType = inputType;
  editing::EditRecorder rec(step.ops);
  Position anchor, focus;
  s.applying = true;
  switch (cmd.op) {
    case Op::InsertText:
    case Op::InsertFromPaste: {
      Position caret = p.start == p.end ? p.start : editing::deleteContents(rec, *host, p.start, p.end);
      const String text = normalizeNewlines(cmd.text);
      const bool raw = editing::preservesNewlines(*caret.node);
      size_t from = 0;
      editing::EditRange inserted{caret, caret};
      bool firstLine = true;
      while (from <= text.length()) {
        size_t nl = raw ? text.length() : text.find(u'\n', from);
        if (nl == StringView::npos) nl = text.length();
        if (!firstLine) caret = plaintext ? editing::insertLineBreak(rec, *host, caret) : editing::insertParagraph(rec, *host, caret);
        if (nl > from) {
          editing::EditRange r = editing::insertText(rec, *host, caret, text.substring(from, nl - from));
          if (firstLine) inserted.start = r.start;
          inserted.end = r.end;
          caret = r.end;
        }
        firstLine = false;
        from = nl + 1;
      }
      for (const auto& [style, on] : s.typingStyle) {
        if (!editing::isValidPosition(inserted.start) || editing::comparePositions(inserted.start, inserted.end) >= 0) break;
        doc->updateStyleAndLayoutIfNeeded();
        inserted = editing::applyInlineStyle(rec, *host, inserted.start, inserted.end, style, on);
        caret = inserted.end;
      }
      anchor = focus = caret;
      break;
    }
    case Op::InsertParagraph:
    case Op::InsertLineBreak: {
      Position caret = p.start == p.end ? p.start : editing::deleteContents(rec, *host, p.start, p.end);
      doc->updateStyleAndLayoutIfNeeded();
      if (cmd.op == Op::InsertLineBreak || plaintext) caret = editing::insertLineBreak(rec, *host, caret);
      else caret = editing::insertParagraph(rec, *host, caret);
      anchor = focus = caret;
      break;
    }
    case Op::DeleteBackward:
    case Op::DeleteForward:
    case Op::DeleteByCut:
      anchor = focus = editing::deleteContents(rec, *host, p.start, p.end);
      if (p.keepCaret.node && isDocumentPosition(p.keepCaret, *doc) && host->contains(p.keepCaret.node.get()))
        anchor = focus = p.keepCaret;
      break;
    case Op::Format: {
      const bool on = !editing::rangeHasInlineStyle(*host, p.start, p.end, cmd.style);
      editing::EditRange r = editing::applyInlineStyle(rec, *host, p.start, p.end, cmd.style, on);
      anchor = r.start;
      focus = r.end;
      break;
    }
    case Op::CreateLink: {
      editing::EditRange r = editing::createLink(rec, *host, p.start, p.end, cmd.text);
      anchor = r.start;
      focus = r.end;
      break;
    }
    case Op::Unlink: {
      editing::EditRange r = editing::unlink(rec, *host, p.start, p.end);
      anchor = r.start;
      focus = r.end;
      break;
    }
  }
  s.applying = false;
  s.typingStyle.clear();
  if (!isDocumentPosition(anchor, *doc) || !host->contains(anchor.node.get())) anchor = {host, 0};
  if (!isDocumentPosition(focus, *doc) || !host->contains(focus.node.get())) focus = anchor;
  setDocumentSelection(s, *doc, anchor, focus);
  if (!rec.changed()) return true;
  step.anchorAfter = anchor;
  step.focusAfter = focus;
  UndoStep* top = s.undo.empty() ? nullptr : &s.undo.back();
  if (top && top->open && top->host == host && top->inputType == inputType && coalescable(inputType) &&
      top->focusAfter == p.focus && top->anchorAfter == p.anchor) {
    top->ops.insert(top->ops.end(), std::make_move_iterator(step.ops.begin()), std::make_move_iterator(step.ops.end()));
    top->anchorAfter = anchor;
    top->focusAfter = focus;
  } else {
    step.open = coalescable(inputType);
    pushUndo(s, std::move(step));
  }
  if (host->isConnected()) fireInputEvent(*host, "input", inputType, insertsData ? cmd.text : String(), false);
  editor.revealSelection();
  return true;
}

static bool performEdit(Editor& editor, EditorState& s, const Command& cmd) {
  if (s.applying) return false;
  Context ctx = contextOf(editor.frame(), s, true);
  if (ctx.kind == Context::Kind::TextControl) return editTextControl(editor, s, ctx, cmd);
  if (ctx.kind == Context::Kind::Rich) return editRich(editor, s, ctx, cmd);
  return false;
}

static bool typeText(Editor& editor, EditorState& s, const String& text, Op op) {
  if (s.applying || text.isNull()) return false;
  Context ctx = contextOf(editor.frame(), s, true);
  dom::Element* target = ctx.target();
  if (!target || (ctx.kind != Context::Kind::TextControl && ctx.kind != Context::Kind::Rich)) return false;
  RefPtr<dom::Element> keep(target);
  if (!fireTextInput(*target, text)) return true;
  Command c;
  c.op = op;
  c.text = text;
  return performEdit(editor, s, c);
}

bool Editor::insertText(const String& text) { return typeText(*this, *state_, text, Op::InsertText); }

bool Editor::deleteBackward(TextGranularity g) {
  Command c;
  c.op = Op::DeleteBackward;
  c.granularity = granularityOf(g);
  return performEdit(*this, *state_, c);
}

bool Editor::deleteForward(TextGranularity g) {
  Command c;
  c.op = Op::DeleteForward;
  c.granularity = granularityOf(g);
  return performEdit(*this, *state_, c);
}

bool Editor::insertLineBreak() {
  Command c;
  c.op = Op::InsertLineBreak;
  return performEdit(*this, *state_, c);
}

bool Editor::insertParagraph() {
  Command c;
  c.op = Op::InsertParagraph;
  return performEdit(*this, *state_, c);
}

// --- undo ---------------------------------------------------------------------------------------------------------------

static bool undoOrRedo(Editor& editor, EditorState& s, bool undo, bool user) {
  if (s.applying) return false;
  contextOf(editor.frame(), s, false);
  std::vector<UndoStep>& from = undo ? s.undo : s.redo;
  while (!from.empty()) {
    dom::Element* target = from.back().control ? from.back().control.get() : from.back().host.get();
    if (target && target->isConnected()) break;
    from.pop_back();  // its element left the document: the step cannot apply
  }
  if (from.empty()) return false;
  RefPtr<dom::Element> target = from.back().control ? from.back().control : from.back().host;
  const char* inputType = undo ? "historyUndo" : "historyRedo";
  if (user && !fireInputEvent(*target, "beforeinput", inputType, String(), true)) return true;
  if (from.empty() || (from.back().control ? from.back().control : from.back().host) != target) return true;
  UndoStep step = std::move(from.back());
  from.pop_back();
  step.open = false;
  s.applying = true;
  if (step.control) {
    const editing::TextControlState now = editing::textControlState(*step.control);
    const String& value = undo ? step.valueBefore : step.valueAfter;
    editing::replaceTextControlRange(*step.control, 0, static_cast<unsigned>(now.value.length()), value);
    if (undo) setControlSelection(s, *step.control, step.startBefore, step.endBefore, step.backwardBefore);
    else setControlSelection(s, *step.control, step.startAfter, step.endAfter, false);
  } else if (dom::Document* doc = step.host->isConnected() ? &step.host->document() : nullptr) {
    editing::replayOps(step.ops, undo);
    const Position& a = undo ? step.anchorBefore : step.anchorAfter;
    const Position& f = undo ? step.focusBefore : step.focusAfter;
    if (isDocumentPosition(a, *doc) && isDocumentPosition(f, *doc)) setDocumentSelection(s, *doc, a, f);
  }
  s.applying = false;
  // email and number fired their own input event from the value setter (see the report's request for a silent one).
  const bool ownInput = step.control && firesOwnInput(*step.control);
  (undo ? s.redo : s.undo).push_back(std::move(step));
  if (target->isConnected() && !ownInput)
    fireInputEvent(*target, "input", inputType, String(), false);
  editor.revealSelection();
  return true;
}

bool Editor::undo() { return undoOrRedo(*this, *state_, true, true); }
bool Editor::redo() { return undoOrRedo(*this, *state_, false, true); }
bool Editor::canUndo() const { return !state_->undo.empty() && state_->document == frame_.document(); }
bool Editor::canRedo() const { return !state_->redo.empty() && state_->document == frame_.document(); }

// --- execCommand -----------------------------------------------------------------------------------------------------------

namespace {

std::optional<InlineStyle> styleCommand(const String& name) {
  if (name == "bold") return InlineStyle::Bold;
  if (name == "italic") return InlineStyle::Italic;
  if (name == "underline") return InlineStyle::Underline;
  if (name == "strikethrough") return InlineStyle::StrikeThrough;
  return std::nullopt;
}

bool isImplemented(const String& name) {
  static const char* const kCommands[] = {"inserttext", "delete", "forwarddelete", "insertparagraph", "insertlinebreak",
                                          "selectall", "bold", "italic", "underline", "strikethrough", "createlink",
                                          "unlink", "undo", "redo", "copy", "cut", "paste", "defaultparagraphseparator"};
  for (const char* c : kCommands)
    if (name == c) return true;
  return false;
}

}  // namespace

// The execCommand spec (with Chrome's results): editing commands need an editable selection (a focused mutable text
// control or an editing host); formatting commands need rich text. copy, cut and paste are refused without the
// clipboard permission a page does not have.
bool Editor::execCommand(const String& command, bool, const String& value) {
  EditorState& s = *state_;
  if (s.applying) return false;
  const String name = command.toLowerASCII();
  if (name == "selectall") {
    selectAll();
    return true;
  }
  if (name == "undo" || name == "redo") return undoOrRedo(*this, s, name == "undo", false);
  if (!isImplemented(name) || name == "copy" || name == "cut" || name == "paste" || name == "defaultparagraphseparator") return false;
  Context ctx = contextOf(frame_, s, true);
  const bool editable = (ctx.kind == Context::Kind::TextControl && editing::textControlIsMutable(*ctx.control)) ||
                        ctx.kind == Context::Kind::Rich;
  if (!editable) return false;
  Command c;
  c.user = false;
  if (name == "inserttext") {
    c.op = Op::InsertText;
    c.text = value.isNull() ? String::emptyString() : value;
    if (c.text.isEmpty()) c.op = Op::DeleteBackward;  // an empty insertion deletes the selection only
    if (c.text.isEmpty()) {
      if (ctx.kind == Context::Kind::TextControl) {
        editing::TextControlState st = controlState(s, *ctx.control);
        if (st.start == st.end) return true;
      } else if (documentSelection(s, *ctx.doc).collapsed()) {
        return true;
      }
    }
  } else if (name == "delete") {
    c.op = Op::DeleteBackward;
  } else if (name == "forwarddelete") {
    c.op = Op::DeleteForward;
  } else if (name == "insertparagraph") {
    c.op = Op::InsertParagraph;
  } else if (name == "insertlinebreak") {
    c.op = Op::InsertLineBreak;
  } else if (std::optional<InlineStyle> st = styleCommand(name)) {
    if (ctx.kind != Context::Kind::Rich || ctx.editability != Editability::RichText) return false;
    c.op = Op::Format;
    c.style = *st;
  } else if (name == "createlink") {
    if (ctx.kind != Context::Kind::Rich || ctx.editability != Editability::RichText || value.isEmpty()) return false;
    c.op = Op::CreateLink;
    c.text = value;
  } else if (name == "unlink") {
    if (ctx.kind != Context::Kind::Rich || ctx.editability != Editability::RichText) return false;
    c.op = Op::Unlink;
  } else {
    return false;
  }
  if (ctx.kind == Context::Kind::TextControl) editTextControl(*this, s, ctx, c);
  else editRich(*this, s, ctx, c);
  return true;
}

bool Editor::queryCommandEnabled(const String& command) {
  const String name = command.toLowerASCII();
  if (!isImplemented(name)) return false;
  if (name == "selectall") return true;
  if (name == "undo") return canUndo();
  if (name == "redo") return canRedo();
  if (name == "copy" || name == "cut" || name == "paste" || name == "defaultparagraphseparator") return false;
  Context ctx = contextOf(frame_, *state_, false);
  if (ctx.kind == Context::Kind::TextControl)
    return editing::textControlIsMutable(*ctx.control) && !styleCommand(name) && name != "createlink" && name != "unlink";
  if (ctx.kind != Context::Kind::Rich) return false;
  return ctx.editability == Editability::RichText || (!styleCommand(name) && name != "createlink" && name != "unlink");
}

bool Editor::queryCommandIndeterm(const String&) { return false; }

bool Editor::queryCommandState(const String& command) {
  std::optional<InlineStyle> st = styleCommand(command.toLowerASCII());
  if (!st) return false;
  Context ctx = contextOf(frame_, *state_, false);
  if (ctx.kind != Context::Kind::Rich || !ctx.doc) return false;
  for (const auto& [style, on] : state_->typingStyle)
    if (style == *st) return on;
  ctx.doc->updateStyleAndLayoutIfNeeded();
  DocSelection sel = documentSelection(*state_, *ctx.doc);
  return sel.valid && editing::rangeHasInlineStyle(*ctx.host, sel.start, sel.end, *st);
}

bool Editor::queryCommandSupported(const String& command) { return isImplemented(command.toLowerASCII()); }

String Editor::queryCommandValue(const String& command) {
  const String name = command.toLowerASCII();
  if (name == "defaultparagraphseparator") return "div";
  if (styleCommand(name)) return queryCommandState(command) ? "true" : "false";
  return String::emptyString();
}

// --- selection --------------------------------------------------------------------------------------------------------------

static void moveSelectionImpl(Editor& editor, EditorState& s, SelectionDirection direction, Granularity g, bool extend, bool reveal) {
  Context ctx = contextOf(editor.frame(), s, true);
  if (ctx.kind == Context::Kind::None || !ctx.doc) return;
  closeTyping(s);
  ctx.doc->updateStyleAndLayoutIfNeeded();
  if (direction == SelectionDirection::Up || direction == SelectionDirection::Down) {
    if (g == Granularity::Character || g == Granularity::Word) g = Granularity::Line;
  }
  auto forwardFor = [&](bool rtl) {
    switch (direction) {
      case SelectionDirection::Forward: case SelectionDirection::Down: return true;
      case SelectionDirection::Backward: case SelectionDirection::Up: return false;
      case SelectionDirection::Right: return !rtl;
      case SelectionDirection::Left: return rtl;
    }
    return true;
  };
  if (ctx.kind == Context::Kind::TextControl) {
    RefPtr<dom::Element> control = ctx.control;
    editing::TextControlState st = controlState(s, *control);
    const size_t anchor = st.backward ? st.end : st.start, focus = st.backward ? st.start : st.end;
    editing::TextModel model;
    model.text = &st.value;
    model.rectAt = [&](size_t i, bool up) { return editing::textControlCaretRect(*control, static_cast<unsigned>(i), up); };
    model.rtl = isRtl(control.get());
    const size_t to = movedFocus(s, model, anchor, focus, forwardFor(model.rtl), g, extend, control.get(), static_cast<unsigned>(focus));
    s.verticalNode = control;
    s.verticalOffset = static_cast<unsigned>(to);
    if (g != Granularity::Line) s.verticalNode = nullptr;
    if (extend) setControlSelection(s, *control, static_cast<unsigned>(std::min(anchor, to)), static_cast<unsigned>(std::max(anchor, to)), to < anchor);
    else setControlSelection(s, *control, static_cast<unsigned>(to), static_cast<unsigned>(to), false);
  } else {
    DocSelection sel = documentSelection(s, *ctx.doc);
    if (!sel.valid) return;
    dom::Element* root = ctx.kind == Context::Kind::Rich ? ctx.host.get() : bodyOrRoot(*ctx.doc);
    if (!root) return;
    FlatText flat;
    flat.build(*root);
    editing::TextModel model;
    model.text = &flat.text();
    model.rectAt = [&](size_t i, bool up) { return editing::caretRectAt(flat.positionAt(i), up); };
    model.rtl = isRtl(sel.focus.node.get());
    const size_t anchor = flat.indexOf(sel.anchor), focus = flat.indexOf(sel.focus);
    const size_t to = movedFocus(s, model, anchor, focus, forwardFor(model.rtl), g, extend, sel.focus.node.get(), sel.focus.offset);
    const Position target = flat.positionAt(to);
    if (extend) setDocumentSelection(s, *ctx.doc, sel.anchor, target);
    else setDocumentSelection(s, *ctx.doc, target, target);
    s.verticalNode = g == Granularity::Line ? target.node : nullptr;
    s.verticalOffset = target.offset;
  }
  if (reveal) editor.revealSelection();
}

void Editor::moveSelection(SelectionDirection direction, TextGranularity g, bool extend) {
  moveSelectionImpl(*this, *state_, direction, granularityOf(g), extend, true);
}

void Editor::modifySelection(const String& alterIn, const String& directionIn, const String& granularityIn) {
  const String alter = alterIn.toLowerASCII(), dir = directionIn.toLowerASCII(), gran = granularityIn.toLowerASCII();
  static const std::pair<const char*, Granularity> kGranularities[] = {
      {"character", Granularity::Character}, {"word", Granularity::Word}, {"sentence", Granularity::Sentence},
      {"line", Granularity::Line}, {"paragraph", Granularity::Paragraph}, {"lineboundary", Granularity::LineBoundary},
      {"sentenceboundary", Granularity::SentenceBoundary}, {"paragraphboundary", Granularity::ParagraphBoundary},
      {"documentboundary", Granularity::DocumentBoundary}};
  std::optional<Granularity> g;
  for (const auto& [name, value] : kGranularities)
    if (gran == name) g = value;
  if (!g || (alter != "move" && alter != "extend")) return;
  SelectionDirection d;
  if (dir == "forward") d = *g == Granularity::Line ? SelectionDirection::Down : SelectionDirection::Forward;
  else if (dir == "backward") d = *g == Granularity::Line ? SelectionDirection::Up : SelectionDirection::Backward;
  else if (dir == "left") d = *g == Granularity::Line ? SelectionDirection::Up : SelectionDirection::Left;
  else if (dir == "right") d = *g == Granularity::Line ? SelectionDirection::Down : SelectionDirection::Right;
  else return;
  moveSelectionImpl(*this, *state_, d, *g, alter == "extend", false);
}

void Editor::selectAll() {
  EditorState& s = *state_;
  Context ctx = contextOf(frame_, s, false);
  if (!ctx.doc) return;
  closeTyping(s);
  if (ctx.kind == Context::Kind::TextControl) {
    editing::TextControlState st = controlState(s, *ctx.control);
    setControlSelection(s, *ctx.control, 0, static_cast<unsigned>(st.value.length()), false);
    return;
  }
  RefPtr<dom::Element> root = ctx.kind == Context::Kind::Rich ? ctx.host.get() : bodyOrRoot(*ctx.doc);
  if (!root || !fireSelectStart(*root) || !root->isConnected()) return;
  ctx.doc->updateStyleAndLayoutIfNeeded();
  FlatText flat;
  flat.build(*root);
  if (flat.length() == 0) {
    setDocumentSelection(s, *ctx.doc, {root, 0}, {root, dom::nodeLength(*root)});
    return;
  }
  setDocumentSelection(s, *ctx.doc, flat.positionAt(0), flat.positionAt(flat.length()));
}

// The selected text as copy puts it on the clipboard (Blink's SelectedTextForClipboard: layout's text with block
// newlines, no-break spaces as spaces, no object replacement characters).
String Editor::selectedText() const {
  EditorState& s = *state_;
  dom::Document* doc = frame_.document();
  if (!doc) return String::emptyString();
  dom::Element* focused = doc->focusedElement();
  if (focused && editing::isTextControl(focused)) {
    editing::TextControlState st = controlState(*state_, *focused);
    return st.value.substring(st.start, st.end - st.start);
  }
  DocSelection sel = documentSelection(s, *doc);
  if (!sel.valid || sel.collapsed()) return String::emptyString();
  doc->updateStyleAndLayoutIfNeeded();
  dom::Node* common = dom::NodeTraversal::commonAncestor(*sel.start.node, *sel.end.node);
  if (common && !common->isElementNode() && common->parentNode()) common = common->parentNode();
  if (!common) return String::emptyString();
  // Block boundaries inside the common ancestor emit newlines; widen to the enclosing block so that an inline common
  // ancestor still sees the block it sits in.
  dom::Node* scope = editing::enclosingBlock(*common, nullptr);
  if (!scope) scope = common;
  FlatText flat;
  flat.build(*scope, false);
  const size_t a = flat.indexOf(sel.start), b = flat.indexOf(sel.end);
  if (b <= a) return String::emptyString();
  const String part = flat.text().substring(a, b - a);
  StringBuilder out;
  for (size_t i = 0; i < part.length(); ++i) {
    if (part[i] == FlatText::kObject) continue;
    out.append(part[i] == 0xA0 ? u' ' : part[i]);
  }
  return out.toString();
}

// --- clipboard -------------------------------------------------------------------------------------------------------------

namespace {

// Clipboard API §5.2 "fire a clipboard event": at the focused text control, else at the element holding the start of the
// selection, else the focused element or the body.
RefPtr<dom::Element> clipboardTarget(EditorState& s, dom::Document& doc) {
  dom::Element* focused = doc.focusedElement();
  if (focused && editing::isTextControl(focused)) return focused;
  DocSelection sel = documentSelection(s, doc);
  if (sel.valid) {
    dom::Node* n = sel.start.node.get();
    dom::Element* e = n->isElementNode() ? static_cast<dom::Element*>(n) : n->parentElement();
    if (e && e->isConnected()) return e;
  }
  if (focused) return focused;
  return bodyOrRoot(doc);
}

bool selectionIsPassword(dom::Document& doc) {
  dom::Element* focused = doc.focusedElement();
  return focused && editing::isTextControl(focused) && editing::isPasswordField(*focused);
}

}  // namespace

void Editor::copy() {
  dom::Document* doc = frame_.document();
  if (!doc) return;
  RefPtr<dom::Document> keep(doc);
  RefPtr<dom::Element> target = clipboardTarget(*state_, *doc);
  if (!target || !fireClipboardEvent(*target, "copy")) return;
  if (frame_.document() != doc || selectionIsPassword(*doc)) return;
  const String text = selectedText();
  if (!text.isEmpty()) setClipboardText(text);
}

void Editor::cut() {
  dom::Document* doc = frame_.document();
  if (!doc) return;
  RefPtr<dom::Document> keep(doc);
  RefPtr<dom::Element> target = clipboardTarget(*state_, *doc);
  if (!target || !fireClipboardEvent(*target, "cut")) return;
  if (frame_.document() != doc || selectionIsPassword(*doc)) return;
  Context ctx = contextOf(frame_, *state_, false);
  if (ctx.kind != Context::Kind::TextControl && ctx.kind != Context::Kind::Rich) return;
  const String text = selectedText();
  if (text.isEmpty()) return;
  setClipboardText(text);
  Command c;
  c.op = Op::DeleteByCut;
  performEdit(*this, *state_, c);
}

void Editor::paste() {
  dom::Document* doc = frame_.document();
  if (!doc) return;
  RefPtr<dom::Document> keep(doc);
  RefPtr<dom::Element> target = clipboardTarget(*state_, *doc);
  if (!target || !fireClipboardEvent(*target, "paste")) return;
  if (frame_.document() != doc || clipboard().isEmpty()) return;
  typeText(*this, *state_, clipboard(), Op::InsertFromPaste);
}

bool Editor::handleKeyboardShortcut(const String& key, uint32_t modifiers) {
  if (!(modifiers & (kModifierMeta | kModifierControl)) || (modifiers & kModifierAlt) || key.length() != 1) return false;
  const char16_t k = key[0] >= u'A' && key[0] <= u'Z' ? static_cast<char16_t>(key[0] + 32) : key[0];
  const bool shift = modifiers & kModifierShift;
  switch (k) {
    case u'c': copy(); return true;
    case u'x': cut(); return true;
    case u'v': paste(); return true;
    case u'a': selectAll(); return true;
    case u'z': shift ? redo() : undo(); return true;
    case u'y': redo(); return true;
    case u'b': case u'i': case u'u': {
      Context ctx = contextOf(frame_, *state_, false);
      if (ctx.kind != Context::Kind::Rich || ctx.editability != Editability::RichText) return false;
      Command c;
      c.op = Op::Format;
      c.style = k == u'b' ? InlineStyle::Bold : k == u'i' ? InlineStyle::Italic : InlineStyle::Underline;
      performEdit(*this, *state_, c);
      return true;
    }
    default:
      return false;
  }
}

// --- mouse selection --------------------------------------------------------------------------------------------------------

namespace {

std::optional<Position> positionAtPoint(dom::Document& doc, gfx::Point p) {
  RefPtr<dom::CaretPosition> cp = paint::caretPositionFromPoint(doc, p.x, p.y);
  if (!cp) return std::nullopt;
  return Position{&cp->offsetNode(), cp->offset()};
}

// The offset in a text control's value under a point; outside the control the nearest end of the value.
unsigned controlOffsetAt(dom::Document& doc, dom::Element& control, gfx::Point p, unsigned length) {
  if (std::optional<Position> pos = positionAtPoint(doc, p); pos && pos->node == &control) return std::min(pos->offset, length);
  if (const layout::LayoutObject* lo = control.layoutObject()) {
    std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(*lo);
    if (!quads.empty()) {
      const gfx::DoubleRect r = quads.front().boundingBox();
      if (p.y < r.y || (p.y <= r.bottom() && p.x < r.x)) return 0;
    }
  }
  return length;
}

bool startsSelection(const dom::Node* target) {
  const dom::Element* e = target && target->isElementNode() ? static_cast<const dom::Element*>(target) : target ? target->parentElement() : nullptr;
  const style::ComputedStyle* s = e ? e->computedStyle().get() : nullptr;
  return !s || s->userSelect() != style::EUserSelect::None || editing::isEditable(*e);
}

// The word (2) or paragraph (3) around a DOM position, in the text of its editing host or block.
std::pair<Position, Position> unitAround(const Position& pos, int granularity) {
  dom::Element* host = editing::editingHostOf(*pos.node);
  dom::Node* scope = host ? static_cast<dom::Node*>(host) : editing::enclosingBlock(*pos.node, nullptr);
  if (!scope) scope = pos.node->parentNode() ? pos.node->parentNode() : pos.node.get();
  FlatText flat;
  flat.build(*scope);
  const size_t i = flat.indexOf(pos);
  const std::pair<size_t, size_t> r = granularity == 2 ? editing::wordAround(flat.text(), i) : editing::paragraphAround(flat.text(), i);
  return {flat.positionAt(r.first), flat.positionAt(r.second)};
}

}  // namespace

void Editor::mousePressed(dom::Node* target, gfx::Point p, int clickCount, uint32_t modifiers) {
  EditorState& s = *state_;
  dom::Document* doc = frame_.document();
  if (!doc || s.applying) return;
  RefPtr<dom::Document> keep(doc);
  contextOf(frame_, s, false);
  closeTyping(s);
  s.mouseActive = false;
  doc->updateStyleAndLayoutIfNeeded();
  if (target && (!target->isConnected() || !startsSelection(target))) return;
  s.clickGranularity = std::clamp(clickCount, 1, 3);
  s.goalX = kNaN;
  s.verticalNode = nullptr;
  s.upstream = false;
  if (dom::Element* control = editing::enclosingTextControl(target)) {
    RefPtr<dom::Element> keepControl(control);
    if (!fireSelectStart(*control) || frame_.document() != doc || !control->isConnected()) return;
    editing::TextControlState st = controlState(s, *control);
    const unsigned len = static_cast<unsigned>(st.value.length());
    const unsigned at = controlOffsetAt(*doc, *control, p, len);
    unsigned a = at, b = at;
    if (s.clickGranularity == 2) {
      auto w = editing::wordAround(st.value, at);
      a = static_cast<unsigned>(w.first);
      b = static_cast<unsigned>(w.second);
    } else if (s.clickGranularity == 3) {
      auto w = editing::paragraphAround(st.value, at);
      a = static_cast<unsigned>(w.first);
      b = static_cast<unsigned>(w.second);
    }
    if (s.clickGranularity == 1 && (modifiers & kModifierShift) && s.pseudoControl == control) {
      const unsigned anchor = st.backward ? st.end : st.start;
      setControlSelection(s, *control, std::min(anchor, at), std::max(anchor, at), at < anchor);
      s.controlAnchorStart = s.controlAnchorEnd = anchor;
    } else {
      setControlSelection(s, *control, a, b, false);
      s.controlAnchorStart = a;
      s.controlAnchorEnd = b;
    }
    s.mouseControl = control;
    s.mouseActive = true;
    return;
  }
  s.mouseControl = nullptr;
  std::optional<Position> pos = positionAtPoint(*doc, p);
  if (!pos || !isDocumentPosition(*pos, *doc)) return;
  if (!fireSelectStart(*pos->node) || frame_.document() != doc || !isDocumentPosition(*pos, *doc)) return;
  if (s.clickGranularity == 1) {
    DocSelection sel = documentSelection(s, *doc);
    if ((modifiers & kModifierShift) && sel.valid) {
      setDocumentSelection(s, *doc, sel.anchor, *pos);
      s.anchorStart = s.anchorEnd = sel.anchor;
    } else {
      setDocumentSelection(s, *doc, *pos, *pos);
      s.anchorStart = s.anchorEnd = *pos;
    }
  } else {
    auto [a, b] = unitAround(*pos, s.clickGranularity);
    setDocumentSelection(s, *doc, a, b);
    s.anchorStart = a;
    s.anchorEnd = b;
  }
  s.mouseActive = true;
}

void Editor::mouseDragged(gfx::Point p) {
  EditorState& s = *state_;
  dom::Document* doc = frame_.document();
  if (!doc || !s.mouseActive || s.applying || s.document != doc) return;
  RefPtr<dom::Document> keep(doc);
  doc->updateStyleAndLayoutIfNeeded();
  if (RefPtr<dom::Element> control = s.mouseControl) {
    if (!control->isConnected()) return;
    editing::TextControlState st = controlState(s, *control);
    const unsigned len = static_cast<unsigned>(st.value.length());
    unsigned at = controlOffsetAt(*doc, *control, p, len);
    unsigned anchor = s.controlAnchorStart;
    if (s.clickGranularity > 1) {
      auto w = s.clickGranularity == 2 ? editing::wordAround(st.value, at) : editing::paragraphAround(st.value, at);
      if (at < s.controlAnchorStart) {
        anchor = s.controlAnchorEnd;
        at = static_cast<unsigned>(w.first);
      } else {
        at = static_cast<unsigned>(w.second);
      }
    }
    anchor = std::min(anchor, len);
    setControlSelection(s, *control, std::min(anchor, at), std::max(anchor, at), at < anchor);
    return;
  }
  std::optional<Position> pos = positionAtPoint(*doc, p);
  if (!pos || !isDocumentPosition(*pos, *doc) || !isDocumentPosition(s.anchorStart, *doc) || !isDocumentPosition(s.anchorEnd, *doc)) return;
  Position anchor = s.anchorStart, focus = *pos;
  if (s.clickGranularity > 1) {
    auto [a, b] = unitAround(*pos, s.clickGranularity);
    if (editing::comparePositions(*pos, s.anchorStart) < 0) {
      anchor = s.anchorEnd;
      focus = a;
    } else {
      focus = b;
    }
  }
  setDocumentSelection(s, *doc, anchor, focus);
}

void Editor::mouseReleased(gfx::Point) { state_->mouseActive = false; }

// --- painting and geometry --------------------------------------------------------------------------------------------------

const dom::Range* Editor::selectionForPainting() {
  EditorState& s = *state_;
  dom::Document* doc = frame_.document();
  if (!doc) return nullptr;
  dom::Element* focused = doc->focusedElement();
  if (focused && editing::isTextControl(focused)) {
    editing::TextControlState st = controlState(s, *focused);
    dom::Text* text = editing::innerEditorText(*focused);
    if (!text || st.start >= st.end) return nullptr;
    if (!s.paintRange || &s.paintRange->ownerDocument() != doc) s.paintRange = dom::Range::create(*doc);
    ExceptionState es;
    s.paintRange->setStart(*text, std::min(st.start, text->length()), es);
    s.paintRange->setEnd(*text, std::min(st.end, text->length()), es);
    return es.hadException() ? nullptr : s.paintRange.get();
  }
  RefPtr<dom::Selection> sel = activeSelection(s, *doc);
  dom::Range* range = sel ? sel->range() : nullptr;
  return range && !range->collapsed() ? range : nullptr;
}

std::vector<gfx::DoubleRect> Editor::selectionRectsInViewport() {
  const dom::Range* r = selectionForPainting();
  if (!r || !frame_.document()) return {};
  frame_.document()->updateStyleAndLayoutIfNeeded();
  return editing::rangeRects(r->start(), r->end());
}

CaretRect Editor::caretRectInViewport() const {
  EditorState& s = *state_;
  CaretRect out;
  dom::Document* doc = frame_.document();
  if (!doc) return out;
  doc->updateStyleAndLayoutIfNeeded();
  std::optional<gfx::DoubleRect> r;
  bool editable = false;
  dom::Element* focused = doc->focusedElement();
  if (focused && editing::isTextControl(focused)) {
    editing::TextControlState st = controlState(*state_, *focused);
    editable = editing::textControlIsMutable(*focused) && st.start == st.end;
    r = editing::textControlCaretRect(*focused, st.backward ? st.start : st.end, state_->upstream);
  } else {
    DocSelection sel = documentSelection(s, *doc);
    if (!sel.valid) return out;
    editable = sel.collapsed() && editing::isEditable(*sel.focus.node);
    r = editing::caretRectAt(sel.focus, state_->upstream);
  }
  if (!r) return out;
  out.rect = gfx::Rect(static_cast<float>(r->x), static_cast<float>(r->y), 1, static_cast<float>(r->height));
  out.visible = editable;
  // CSS Basic UI 4 §5.1 caret-color: auto is currentColor (Chrome).
  const dom::Node* at = focused && editing::isTextControl(focused) ? editing::innerEditor(*focused) : nullptr;
  if (!at) {
    if (RefPtr<dom::Selection> sel = activeSelection(s, *doc)) at = sel->focusNode();
  }
  const dom::Element* element = at && !at->isElementNode() ? at->parentElement() : static_cast<const dom::Element*>(at);
  if (const style::ComputedStyle* cs = element ? element->computedStyle().get() : nullptr) {
    const gfx::Color current = cs->visitedDependentColor(css::PropertyId::Color);
    out.color = cs->caretColor().isAuto ? current : cs->caretColor().color.resolve(current);
  }
  return out;
}

CaretRect Editor::caretRect() const {
  CaretRect out = caretRectInViewport();
  if (frame_.hasLayoutView()) {
    const gfx::Point scroll = frame_.layoutView().viewportScroller().scrollOffset();
    out.rect.move(scroll.x, scroll.y);
  }
  return out;
}

// Blink's FrameSelection::RevealSelection with ScrollAlignment::ToEdgeIfNeeded: each scroll container that holds the
// focus end scrolls the least that shows it, inner first, then the viewport.
void Editor::revealSelection() {
  EditorState& s = *state_;
  dom::Document* doc = frame_.document();
  if (!doc || !frame_.hasLayoutView()) return;
  RefPtr<dom::Document> keep(doc);
  doc->updateStyleAndLayoutIfNeeded();
  std::optional<gfx::DoubleRect> rect;
  dom::Node* node = nullptr;
  dom::Element* focused = doc->focusedElement();
  if (focused && editing::isTextControl(focused)) {
    editing::TextControlState st = controlState(*state_, *focused);
    rect = editing::textControlCaretRect(*focused, st.backward ? st.start : st.end, state_->upstream);
    node = editing::innerEditor(*focused) ? static_cast<dom::Node*>(editing::innerEditor(*focused)) : focused;
  } else {
    DocSelection sel = documentSelection(s, *doc);
    if (!sel.valid) return;
    rect = editing::caretRectAt(sel.focus, state_->upstream);
    node = sel.focus.node.get();
  }
  if (!rect || !node) return;
  const layout::LayoutObject* start = nullptr;
  for (dom::Node* n = node; n && !start; n = dom::FlatTreeTraversal::parent(*n)) start = n->layoutObject();
  ScrollManager& scroller = frame_.page().scrollManager();
  int guard = 0;
  for (const layout::LayoutObject* o = start; o && guard < 1024; o = o->parent(), ++guard) {
    if (!o->isBox()) continue;
    layout::ScrollableArea* area = static_cast<const layout::LayoutBox*>(o)->scrollableArea();
    if (!area) continue;
    gfx::DoubleRect port;
    if (o->isView()) {
      const gfx::IntSize size = frame_.frameViewportSize();
      port = gfx::DoubleRect(0, 0, size.width, size.height);
    } else {
      std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(*o, layout::kIncludeScroll | layout::kIncludeSticky | layout::kUsePaddingBox);
      if (quads.empty()) continue;
      port = quads.front().boundingBox();
    }
    double dx = 0, dy = 0;
    const double right = rect->x + 1;
    if (rect->x < port.x) dx = rect->x - port.x;
    else if (right > port.right()) dx = std::min(right - port.right(), rect->x - port.x);
    if (rect->y < port.y) dy = rect->y - port.y;
    else if (rect->bottom() > port.bottom()) dy = std::min(rect->bottom() - port.bottom(), rect->y - port.y);
    if (dx != 0 || dy != 0) {
      const gfx::Point before = area->scrollOffset();
      scroller.scrollTo(*area, gfx::Point(before.x + static_cast<float>(dx), before.y + static_cast<float>(dy)), ScrollBehavior::Instant);
      const gfx::Point after = area->scrollOffset();
      rect->move(-(after.x - before.x), -(after.y - before.y));
    }
    if (o->isView()) break;
  }
}

}  // namespace web::browser

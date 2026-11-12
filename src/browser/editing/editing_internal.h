// Shared internals of the Editor (docs/design/browser.md §7, ARCHITECTURE.md §13 "Selection and editing"):
//
//   editability.cpp   editing hosts and editable content (HTML §6.8.5), block containers, text controls
//   flat_text.cpp     FlatText, the rendered text of a subtree as caret movement sees it (Blink's TextIterator with
//                     block newlines), mapped back to DOM positions through layout's OffsetMapping; caret rectangles
//   movement.cpp      caret movement by grapheme / word / sentence / line / paragraph / boundaries (Selection.modify)
//   dom_edit.cpp      the DOM edit commands of rich text editing (insert text, delete, split and merge paragraphs,
//                     line breaks, inline styles, links), each primitive recorded (EditRecorder) and replayable for undo
//   editor.cpp        the Editor: contexts, beforeinput / input, typing, undo steps, clipboard, execCommand, mouse
//                     selection, painting data
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "dom/range.h"
#include "gfx/geometry.h"

namespace web::dom {
class Document;
class Element;
class Node;
class Text;
}  // namespace web::dom

namespace web::browser::editing {

using Position = dom::BoundaryPoint;

// --- editability (HTML §6.8.5) --------------------------------------------------------------------------------------

enum class Editability : uint8_t { None, RichText, PlaintextOnly };
// The editability of a node's content: the nearest contenteditable state on the element ancestors (true and "" are
// rich text, plaintext-only, false), else the document's designMode. Nodes in shadow trees stop at the shadow root.
Editability editabilityOf(const dom::Node&);
inline bool isEditable(const dom::Node& n) { return editabilityOf(n) != Editability::None; }
// HTML §6.8.5 editing host: the outermost element of the contiguous editable ancestry of the node (the body, or the
// root element without one, in designMode). Null when the node is not editable.
dom::Element* editingHostOf(const dom::Node&);
bool isHTMLTag(const dom::Node&, const char* name);
// Block-level boxes split paragraphs (CSS Display 3 §2.1: an outer display that is not inline); without a box the
// computed display decides, and without style the HTML element's usual display.
bool isBlockLevel(const dom::Node&);
// Elements that hold no editable content of their own: replaced elements, form controls, <br>, <hr>, iframes.
bool isAtomic(const dom::Node&);
// The nearest inclusive ancestor element of `node` that is block-level, not above `limit` (returned when reached).
dom::Element* enclosingBlock(const dom::Node& node, dom::Element* limit);
// Whether white space in the node's element collapses (CSS Text 3 white-space-collapse: collapse), so that editing
// keeps spaces visible with no-break spaces (Blink's rebalancing).
bool collapsesWhiteSpace(const dom::Node&);
bool preservesNewlines(const dom::Node&);
// Something a caret can be put before or after: non-empty text, <br> (unless `countBreaks` is false: a paragraph
// with only a placeholder <br> is empty), an atomic element.
bool hasVisibleContent(const dom::Node&, bool countBreaks = true);

// --- text controls (HTML §4.10.18.8) --------------------------------------------------------------------------------

// <textarea> or an <input> whose type takes typed text.
bool isTextControl(const dom::Element*);
bool isTextArea(const dom::Element*);
// The text control whose UA shadow tree holds `node` (or the node itself when it is one), else null.
dom::Element* enclosingTextControl(const dom::Node*);
struct TextControlState {
  String value;
  unsigned start = 0, end = 0;
  bool backward = false;
};
TextControlState textControlState(dom::Element&);
bool textControlIsMutable(dom::Element&);
long textControlMaxLength(dom::Element&);
bool isPasswordField(dom::Element&);
// Sets the selection (the control's setSelectionRange; a `select` event is queued, see the report's request).
void setTextControlSelection(dom::Element&, unsigned start, unsigned end, bool backward);
// Replaces [start, end) of the value with `text` and puts the caret after it (setRangeText, select mode "end"), or
// selects it when `selectInserted`. Fires no event; the caller fires beforeinput / input.
void replaceTextControlRange(dom::Element&, unsigned start, unsigned end, const String& text, bool selectInserted = false);
// The user-agent inner editor (#inner-editor) and its text node.
dom::Element* innerEditor(dom::Element& control);
dom::Text* innerEditorText(dom::Element& control);

// --- geometry ---------------------------------------------------------------------------------------------------------

// The caret rectangle at a DOM position in the viewport coordinates of its frame (zero width), from the text fragment
// the position falls in or the box next to it. `upstream` picks the end of a line over the start of the next where the
// two meet (a soft wrap). Null when nothing there is rendered.
std::optional<gfx::DoubleRect> caretRectAt(const Position&, bool upstream = false);
// The caret rectangle at an offset of a text control's value.
std::optional<gfx::DoubleRect> textControlCaretRect(dom::Element& control, unsigned offset, bool upstream = false);
// Highlight rectangles of a range (viewport coordinates): one per text fragment piece and per selected atomic box.
std::vector<gfx::DoubleRect> rangeRects(const Position& start, const Position& end);

// --- FlatText ----------------------------------------------------------------------------------------------------------

// The text a caret moves through inside `root`, as Blink's TextIterator emits it for editing: the rendered characters
// of text nodes (collapsed white space skipped through layout's OffsetMapping, collapsible newlines as spaces), "\n"
// for <br> and between blocks, U+FFFC for atomic elements; a <br> that ends its block adds nothing (it only holds the
// empty line open). Index i is the caret position before character i; it maps back to a DOM position.
class FlatText {
 public:
  static constexpr char16_t kObject = 0xFFFC;
  // With `editingBoundaries` and an editable root, non-editable content inside it (a contenteditable=false island
  // such as a mention chip, HTML §6.8.5) is one U+FFFC object with caret stops only before and after it (Blink's
  // editing boundaries). Without, its text is emitted as ordinary text (copy, read-only selections).
  void build(dom::Node& root, bool editingBoundaries = true);
  const String& text() const { return text_; }
  size_t length() const { return text_.length(); }
  dom::Node* root() const { return root_.get(); }
  Position positionAt(size_t index) const;
  // The index of a DOM position (the nearest emitted one for positions in collapsed white space or unrendered nodes).
  size_t indexOf(const Position&) const;
  // Whether character `i` is a synthetic block separator (no DOM character behind it).
  bool isBlockSeparator(size_t i) const;
  // The element behind character `i` when it is an object (U+FFFC: an atomic element or a non-editable island).
  dom::Node* objectAt(size_t i) const;
  bool truncated() const { return truncated_; }

 private:
  enum class Kind : uint8_t { Text, LineBreak, BlockSeparator, Object };
  struct Seg {
    Kind kind;
    RefPtr<dom::Node> node;            // Text: the text node; else the element (null for block separators)
    uint32_t domStart = 0, domEnd = 0;  // Text: DOM offsets of the piece
    uint32_t flatStart = 0, flatLength = 0;
    Position before, after;            // non-Text: the positions around the synthetic character
  };
  void walk(dom::Node& container, int depth, bool editable);
  void emitText(dom::Text&);
  void emitSynthetic(Kind, dom::Node* node, Position before, Position after, char16_t c);
  void blockStart(dom::Element&);
  void blockEnd();
  void dropTrailingBreak();
  void popLastBreak();
  void separate(const Position& next);
  Position segStart(const Seg&) const;
  Position segEnd(const Seg&) const;

  RefPtr<dom::Node> root_;
  String text_;
  std::vector<char16_t> buffer_;
  std::vector<Seg> segs_;
  std::unordered_map<const dom::Node*, std::vector<size_t>> textSegs_;  // text node -> its Text segments
  Position lastEnd_;   // the position after the last emitted content
  bool pendingBrEnd_ = false;  // the last character is a <br> newline that would end its block
  bool needsSeparator_ = false;  // a block boundary was crossed since the last character
  bool truncated_ = false;
  bool boundaries_ = false;  // islands of non-editable content are single objects
};

// --- caret movement ----------------------------------------------------------------------------------------------------

enum class Granularity : uint8_t { Character, Word, Sentence, Line, Paragraph, LineBoundary, SentenceBoundary,
                                   ParagraphBoundary, DocumentBoundary };
// A text and the caret rectangles of its indices (FlatText of a scope, or a text control's value).
struct TextModel {
  const String* text = nullptr;
  std::function<std::optional<gfx::DoubleRect>(size_t index, bool upstream)> rectAt;
  bool rtl = false;  // the base direction of the scope (Left / Right are mirrored)
};
// The index `from` moves to (Blink's SelectionModifier, macOS behaviours): forward / backward in logical order.
// `goalX` carries the horizontal position across successive line moves (NaN: take it from the caret).
size_t moveIndex(const TextModel&, size_t from, bool forward, Granularity, double& goalX);
// The word, sentence and paragraph around an index (double- and triple-click selection, word-granularity drags).
std::pair<size_t, size_t> wordAround(const String& text, size_t index);
std::pair<size_t, size_t> paragraphAround(const String& text, size_t index);
size_t graphemeBefore(const String& text, size_t index);
size_t graphemeAfter(const String& text, size_t index);

// --- recorded DOM operations (undo) -------------------------------------------------------------------------------------

struct DomOp {
  enum class Kind : uint8_t { Insert, Remove, SetText, SetAttribute };
  Kind kind = Kind::Insert;
  RefPtr<dom::Node> parent, node, next;  // Insert / Remove: `node` under `parent` before `next`
  String oldText, newText;               // SetText
  AtomicString name, oldValue, newValue;  // SetAttribute (null value: absent)
};

// Applies DOM changes through the DOM's own algorithms (mutation events, live ranges and observers see them) and logs
// each one so that an undo step can revert and reapply it.
class EditRecorder {
 public:
  explicit EditRecorder(std::vector<DomOp>& ops) : ops_(ops) {}
  // Inserts (or moves) `node` into `parent` before `next` (null: last). False when the DOM refused it.
  bool insertBefore(dom::Node& parent, dom::Node& node, dom::Node* next);
  bool remove(dom::Node& node);
  void setText(dom::Text& text, const String& data);
  void setAttribute(dom::Element&, const AtomicString& name, const AtomicString& value);  // null value removes
  // Splits `text` at `offset`: the part after it moves to a new Text node inserted after `text`.
  RefPtr<dom::Text> splitText(dom::Text& text, unsigned offset);
  // Moves the children of `element` before it and removes it.
  void unwrap(dom::Element& element);
  // Inserts `wrapper` before `first` and moves the siblings [first, last] into it.
  void wrap(dom::Node& first, dom::Node& last, dom::Element& wrapper);
  bool changed() const { return !ops_.empty(); }

 private:
  std::vector<DomOp>& ops_;
};

// Reverts (undo) or reapplies (redo) recorded operations; false when the DOM no longer allows it (script changed it).
bool replayOps(const std::vector<DomOp>& ops, bool undo);

// --- rich text commands (dom_edit.cpp) ---------------------------------------------------------------------------------

struct EditRange {
  Position start, end;
};
// Each command runs inside the editing host `host` and returns the selection that follows it.
Position deleteContents(EditRecorder&, dom::Element& host, const Position& start, const Position& end);
EditRange insertText(EditRecorder&, dom::Element& host, const Position& at, const String& text);
Position insertLineBreak(EditRecorder&, dom::Element& host, const Position& at);
Position insertParagraph(EditRecorder&, dom::Element& host, const Position& at);
// Rebalances the white space around a position (Blink's RebalanceWhitespaceAt).
void rebalanceWhitespace(EditRecorder&, const Position& at);

enum class InlineStyle : uint8_t { Bold, Italic, Underline, StrikeThrough };
bool hasInlineStyle(const dom::Node&, InlineStyle);
// Whether every text of the range (the caret's text for a collapsed one) has the style.
bool rangeHasInlineStyle(dom::Element& host, const Position& start, const Position& end, InlineStyle);
// Applies (`on`) or removes the style over the range; returns the range covering the same text afterwards.
EditRange applyInlineStyle(EditRecorder&, dom::Element& host, const Position& start, const Position& end, InlineStyle, bool on);
EditRange createLink(EditRecorder&, dom::Element& host, const Position& start, const Position& end, const String& url);
EditRange unlink(EditRecorder&, dom::Element& host, const Position& start, const Position& end);

// DOM §5.2 position order with a null-safe guard.
int comparePositions(const Position& a, const Position& b);
bool isValidPosition(const Position&);
unsigned childIndex(const dom::Node&);
// The outermost non-editable element (HTML §6.8.5: contenteditable=false, or a nested editing host's surroundings)
// that holds `node` inside `host`'s editable content, else null: an editing boundary edits never enter.
dom::Element* nonEditableIslandOf(const dom::Node& node, const dom::Element& host);
// Blink's AdjustSelectionToAvoidCrossingEditingBoundaries for a position on the start or end side of a selection based
// in `host`: outside the host it is capped at the host's start or end, inside an island it moves out of it (after the
// island for the start, before it for the end).
Position clampToEditingHost(const Position&, dom::Element& host, bool endSide);

}  // namespace web::browser::editing

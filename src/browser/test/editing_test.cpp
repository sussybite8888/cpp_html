// browser-editing tests (docs/design/browser.md §7 Editor): FlatText (the rendered text caret movement sees), caret
// movement by grapheme / word / line / boundaries in text controls and editable content, typing and deleting in
// <input>, <textarea> and contenteditable with the beforeinput / input sequence, paragraphs and line breaks, the
// execCommand subset, undo and redo, the clipboard events, mouse selection, Selection.modify, painting data, and
// robustness against listeners that tear the document apart (with a seeded random command sweep).
// JS-level tests are in tests/bindings/editing.
#include <algorithm>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/exception_state.h"
#include "browser/editing/editing_internal.h"
#include "browser/editing/editor.h"
#include "browser/engine.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/input/key_tables.h"
#include "browser/page.h"
#include "browser/rendering.h"
#include "canvas.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "dom/events/ui_events.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "framework/test.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/elements/scripting/document_apis.h"
#include "html/serializer.h"
#include "layout/cssom_view.h"
#include "paint/display_list.h"
#include "paint/raster.h"

using namespace web;
using namespace web::browser;

namespace {

url::URL blankURL() { return url::URL::parse(std::string_view("about:blank")); }

void runUntil(Page& page, const std::function<bool()>& done, int maxSteps = 200000) {
  EventLoop& loop = page.eventLoop();
  for (int i = 0; i < maxSteps && !done(); ++i) {
    if (loop.runOneTask()) continue;
    if (!loop.hasPendingWork() && page.isNetworkIdle()) return;
    loop.waitForWork(0.05);
  }
}

std::string utf8(const String& s) { return s.toUtf8(); }

struct EditDoc {
  Page page;
  std::vector<std::string> log;
  explicit EditDoc(const std::string& html, int w = 400, int h = 300, bool headless = true) : page(settings(w, h, headless), nullptr) {
    initializeEngine();
    page.loadHTML(String::fromUtf8("<!doctype html><style>body{margin:0;font:16px monospace}</style>" + html), blankURL());
    runUntil(page, [&] { return page.isLoadComplete(); });
    frame().updateStyleAndLayout();
  }
  static PageSettings settings(int w, int h, bool headless) {
    PageSettings s;
    s.headless = headless;
    s.viewportWidth = w;
    s.viewportHeight = h;
    return s;
  }
  Frame& frame() { return page.mainFrame(); }
  dom::Document& document() { return *frame().document(); }
  Editor& editor() { return frame().editor(); }
  dom::Element* byId(const char* id) { return document().getElementById(AtomicString(id)); }
  void focus(const char* id) {
    page.focusController().setFocusedElement(byId(id), FocusType::Script, FocusOptions());
  }
  std::string html(const char* id) { return utf8(html::innerHTML(*byId(id))); }
  std::string value(const char* id) {
    dom::Element* e = byId(id);
    if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(e)) return utf8(area->value());
    return utf8(static_cast<html::HTMLInputElement*>(e)->value());
  }
  editing::TextControlState control(const char* id) { return editing::textControlState(*byId(id)); }
  dom::Text* text(const char* id, int child = 0) {
    dom::Node* n = byId(id)->firstChild();
    for (int i = 0; i < child && n; ++i) n = n->nextSibling();
    return n && n->isTextNode() ? static_cast<dom::Text*>(n) : nullptr;
  }
  void caret(dom::Node* node, unsigned offset) {
    ExceptionState es;
    document().getSelection()->collapse(node, offset, es);
  }
  void select(dom::Node* a, unsigned ao, dom::Node* f, unsigned fo) {
    ExceptionState es;
    document().getSelection()->setBaseAndExtent(*a, ao, *f, fo, es);
  }
  std::string selection() { return utf8(document().getSelection()->toString()); }
  bool key(PlatformKeyEvent::Type type, const char* k, uint32_t mods = 0, const char* text = nullptr) {
    PlatformKeyEvent e;
    e.type = type;
    e.key = String::fromUtf8(k);
    const keys::KeyInfo* info = keys::infoForKey(e.key);
    e.code = info ? String(info->code) : String::emptyString();
    e.legacyKeyCode = keys::legacyKeyCodeFor(e.key, e.code);
    e.modifiers = mods;
    if (text) e.text = String::fromUtf8(text);
    bool r = frame().eventHandler().handleKey(e);
    page.eventLoop().performMicrotaskCheckpoint();
    return r;
  }
  void press(const char* k, uint32_t mods = 0, const char* text = nullptr) {
    key(PlatformKeyEvent::Down, k, mods, text);
    key(PlatformKeyEvent::Up, k, mods);
  }
  void type(const std::string& s) {
    for (char c : s) {
      const std::string one(1, c);
      press(one.c_str(), 0, one.c_str());
    }
  }
  void mouse(PlatformMouseEvent::Type type, float x, float y, int buttons, int clicks, uint32_t mods = 0) {
    PlatformMouseEvent e;
    e.type = type;
    e.position = gfx::Point(x, y);
    e.button = 0;
    e.buttons = buttons;
    e.clickCount = clicks;
    e.modifiers = mods;
    frame().eventHandler().handleMouse(e);
    page.eventLoop().performMicrotaskCheckpoint();
  }
  void click(float x, float y, int clicks = 1, uint32_t mods = 0) {
    mouse(PlatformMouseEvent::Move, x, y, 0, 0);
    mouse(PlatformMouseEvent::Down, x, y, 1, clicks, mods);
    mouse(PlatformMouseEvent::Up, x, y, 0, clicks, mods);
  }
  gfx::DoubleRect rect(const char* id) {
    frame().updateStyleAndLayout();
    RefPtr<dom::DOMRect> r = layout::getBoundingClientRect(*byId(id));
    return r ? gfx::DoubleRect(r->x(), r->y(), r->width(), r->height()) : gfx::DoubleRect();
  }
  // Records "type inputType data" of input-related events at the window, capturing.
  void record(const std::vector<std::string>& types) {
    for (const std::string& type : types) {
      document().windowEventTarget()->addEventListener(AtomicString(type.c_str()), makeRef<dom::NativeEventListener>([this](dom::Event& e) {
        std::string line = e.type().string().toUtf8();
        if (e.isInputEvent()) {
          auto& ie = static_cast<dom::InputEvent&>(e);
          line += " " + ie.inputType().toUtf8() + (ie.data().isNull() ? std::string(" null") : " '" + ie.data().toUtf8() + "'");
        }
        log.push_back(line);
      }), true);
    }
  }
  std::string take() {
    std::string s;
    for (const std::string& l : log) s += (s.empty() ? "" : ",") + l;
    log.clear();
    return s;
  }
  void on(dom::EventTarget* target, const char* type, std::function<void(dom::Event&)> fn) {
    target->addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>(std::move(fn)), false);
  }
};

const std::vector<std::string> kInputTypes = {"keydown", "keypress", "textInput", "beforeinput", "input", "keyup"};

}  // namespace

// --- FlatText ------------------------------------------------------------------------------------------------------------

TEST(EditingFlatText, CollapsedSpacesBlocksAndBreaks) {
  EditDoc d("<div id=e><p id=a>ab  cd</p><p id=b>e<br>f</p><div id=c><br></div></div>");
  editing::FlatText flat;
  flat.build(*d.byId("e"));
  EXPECT_EQ(utf8(flat.text()), std::string("ab cd\ne\nf\n"));
  dom::Text* t = d.text("a");
  EXPECT_TRUE(flat.positionAt(3) == (editing::Position{t, 4}));  // the second space collapsed
  EXPECT_EQ(flat.indexOf({t, 4}), 3u);
  EXPECT_EQ(flat.indexOf({t, 3}), 3u);
  EXPECT_TRUE(flat.isBlockSeparator(5));
  EXPECT_FALSE(flat.isBlockSeparator(7));
  // The empty block's line is the last caret stop.
  EXPECT_TRUE(flat.positionAt(flat.length()) == (editing::Position{d.byId("c"), 0}));
}

TEST(EditingFlatText, TrailingBreaksAndObjects) {
  EditDoc d("<div id=e>a<br><br></div><div id=f>x<img src=data:, width=5 height=5>y<span style=display:none>z</span></div>");
  editing::FlatText flat;
  flat.build(*d.byId("e"));
  EXPECT_EQ(utf8(flat.text()), std::string("a\n"));  // the last <br> only holds the empty line open
  EXPECT_TRUE(flat.positionAt(2) == (editing::Position{d.byId("e"), 2}));
  flat.build(*d.byId("f"));
  EXPECT_EQ(flat.text().length(), 3u);
  EXPECT_EQ(flat.text()[1], editing::FlatText::kObject);
}

TEST(EditingMovement, WordsSentencesAndParagraphs) {
  const String text("Hello, big world. Next one\nPara two");
  double goal = std::numeric_limits<double>::quiet_NaN();
  editing::TextModel m;
  m.text = &text;
  EXPECT_EQ(editing::moveIndex(m, 0, true, editing::Granularity::Word, goal), 5u);
  EXPECT_EQ(editing::moveIndex(m, 5, true, editing::Granularity::Word, goal), 10u);
  EXPECT_EQ(editing::moveIndex(m, 10, false, editing::Granularity::Word, goal), 7u);
  EXPECT_EQ(editing::moveIndex(m, 7, false, editing::Granularity::Word, goal), 0u);
  EXPECT_EQ(editing::moveIndex(m, 2, true, editing::Granularity::SentenceBoundary, goal), 18u);
  EXPECT_EQ(editing::moveIndex(m, 20, true, editing::Granularity::ParagraphBoundary, goal), 26u);
  EXPECT_EQ(editing::moveIndex(m, 30, false, editing::Granularity::ParagraphBoundary, goal), 27u);
  EXPECT_EQ(editing::moveIndex(m, 3, true, editing::Granularity::DocumentBoundary, goal), text.length());
  const String emoji = String::fromUtf8("a\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "b");  // thumbs up with a skin tone
  m.text = &emoji;
  EXPECT_EQ(editing::moveIndex(m, 1, true, editing::Granularity::Character, goal), 5u);
  EXPECT_EQ(editing::moveIndex(m, 5, false, editing::Granularity::Character, goal), 1u);
  auto w = editing::wordAround(text, 9);
  EXPECT_EQ(w.first, 7u);
  EXPECT_EQ(w.second, 10u);
  w = editing::wordAround(text, 10);  // just past "big": that word
  EXPECT_EQ(w.first, 7u);
}

// --- text controls ---------------------------------------------------------------------------------------------------------

TEST(EditingTextControl, TypingFiresTheInputSequence) {
  EditDoc d("<input id=i>");
  d.focus("i");
  d.record(kInputTypes);
  d.type("ab");
  EXPECT_EQ(d.value("i"), std::string("ab"));
  EXPECT_EQ(d.take(), std::string("keydown,keypress,textInput,beforeinput insertText 'a',input insertText 'a',keyup,"
                                  "keydown,keypress,textInput,beforeinput insertText 'b',input insertText 'b',keyup"));
  d.press("ArrowLeft");
  d.type("X");
  EXPECT_EQ(d.value("i"), std::string("aXb"));
  EXPECT_EQ(d.control("i").start, 2u);
  d.log.clear();
  d.press("Backspace");
  EXPECT_EQ(d.value("i"), std::string("ab"));
  EXPECT_EQ(d.take(), std::string("keydown,beforeinput deleteContentBackward null,input deleteContentBackward null,keyup"));
  d.press("Delete");
  EXPECT_EQ(d.value("i"), std::string("a"));
  d.press("Home");
  d.press("Backspace");  // nothing before the caret: no beforeinput
  EXPECT_EQ(d.value("i"), std::string("a"));
}

TEST(EditingTextControl, CancelledBeforeinputAndTextInputKeepTheValue) {
  EditDoc d("<input id=i value=x>");
  d.focus("i");
  bool cancelBefore = true;
  d.on(d.byId("i"), "beforeinput", [&](dom::Event& e) { if (cancelBefore) e.preventDefault(); });
  d.type("a");
  EXPECT_EQ(d.value("i"), std::string("x"));
  cancelBefore = false;
  d.on(d.byId("i"), "textInput", [&](dom::Event& e) { e.preventDefault(); });
  d.type("b");
  EXPECT_EQ(d.value("i"), std::string("x"));
}

TEST(EditingTextControl, MaxlengthReadonlyAndLineBreaks) {
  EditDoc d("<input id=i maxlength=3><input id=r readonly value=r><textarea id=t></textarea>");
  d.focus("i");
  d.type("abcd");
  EXPECT_EQ(d.value("i"), std::string("abc"));
  d.focus("r");
  d.type("z");
  EXPECT_EQ(d.value("r"), std::string("r"));
  d.focus("t");
  d.record({"input"});
  d.type("a");
  d.press("Enter", 0, "\r");
  d.type("b");
  EXPECT_EQ(d.value("t"), std::string("a\nb"));
  EXPECT_EQ(d.take(), std::string("input insertText 'a',input insertLineBreak null,input insertText 'b'"));
  // A pasted line break stays in a textarea and goes from a single-line field.
  Editor::setClipboardText(String("x\r\ny"));
  d.editor().paste();
  EXPECT_EQ(d.value("t"), std::string("a\nbx\ny"));
  d.focus("i");
  d.editor().selectAll();
  d.editor().paste();
  EXPECT_EQ(d.value("i"), std::string("xy"));
}

TEST(EditingTextControl, WordDeletionAndSelectionExtension) {
  EditDoc d("<input id=i value='hello big world'>");
  d.focus("i");
  d.editor().moveSelection(SelectionDirection::Forward, TextGranularity::DocumentBoundary, false);
  d.editor().deleteBackward(TextGranularity::Word);
  EXPECT_EQ(d.value("i"), std::string("hello big "));
  d.editor().moveSelection(SelectionDirection::Backward, TextGranularity::Word, true);
  EXPECT_EQ(d.control("i").start, 6u);
  EXPECT_EQ(d.control("i").end, 10u);
  EXPECT_TRUE(d.control("i").backward);
  EXPECT_EQ(utf8(d.editor().selectedText()), std::string("big "));
  d.press("ArrowRight");  // a range collapses to its end
  EXPECT_EQ(d.control("i").start, 10u);
  EXPECT_EQ(d.control("i").end, 10u);
}

TEST(EditingTextControl, LineMovesInATextarea) {
  EditDoc d("<textarea id=t cols=20 rows=4>abc\ndefgh\nij</textarea>");
  d.focus("t");
  html::HTMLTextAreaElement* t = static_cast<html::HTMLTextAreaElement*>(d.byId("t"));
  ExceptionState es;
  t->setSelectionRange(2, 2, std::nullopt, es);
  d.press("ArrowDown");
  EXPECT_EQ(d.control("t").start, 6u);  // under "c": between "de" and "fgh"
  d.press("ArrowDown");
  EXPECT_EQ(d.control("t").start, 12u);  // the last line is shorter: its end
  d.press("ArrowUp");
  EXPECT_EQ(d.control("t").start, 6u);  // the goal x came back
  d.press("End");
  EXPECT_EQ(d.control("t").start, 9u);
  d.press("Home");
  EXPECT_EQ(d.control("t").start, 4u);
  d.press("ArrowUp", kModifierShift);
  EXPECT_EQ(d.control("t").start, 0u);
  EXPECT_EQ(d.control("t").end, 4u);
}

TEST(EditingTextControl, UndoRedoCoalescesTyping) {
  EditDoc d("<input id=i>");
  d.focus("i");
  d.type("abc");
  d.press("ArrowLeft");
  d.type("X");
  EXPECT_EQ(d.value("i"), std::string("abXc"));
  d.record({"beforeinput", "input"});
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.value("i"), std::string("abc"));
  EXPECT_EQ(d.take(), std::string("beforeinput historyUndo null,input historyUndo null"));
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.value("i"), std::string(""));
  EXPECT_FALSE(d.editor().undo());
  EXPECT_TRUE(d.editor().redo());
  EXPECT_EQ(d.value("i"), std::string("abc"));
  EXPECT_TRUE(d.editor().handleKeyboardShortcut(String("z"), kModifierMeta | kModifierShift));
  EXPECT_EQ(d.value("i"), std::string("abXc"));
  EXPECT_FALSE(d.editor().canRedo());
}

TEST(EditingTextControl, EmailAndNumberKeepTheirOwnCaret) {
  EditDoc d("<input id=e type=email><input id=n type=number>");
  d.focus("e");
  d.type("a@b");
  EXPECT_EQ(d.value("e"), std::string("a@b"));
  d.press("ArrowLeft");
  d.type("c");
  EXPECT_EQ(d.value("e"), std::string("a@cb"));
  d.focus("n");
  d.type("42");
  d.press("Backspace");
  EXPECT_EQ(d.value("n"), std::string("4"));
}

TEST(EditingTextControl, UndoInEmailFiresOneInputEvent) {
  EditDoc d("<input id=e type=email>");
  d.focus("e");
  d.type("ab");
  d.record({"input"});
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.value("e"), std::string(""));
  const std::string log = d.take();
  EXPECT_EQ(std::count(log.begin(), log.end(), ','), 0);
  EXPECT_TRUE(log.rfind("input ", 0) == 0);
}

// --- contenteditable --------------------------------------------------------------------------------------------------------

TEST(EditingContentEditable, TypingSpacesAndInputEvents) {
  EditDoc d("<div id=e contenteditable></div>");
  d.focus("e");
  d.record({"beforeinput", "input"});
  d.type("a ");
  EXPECT_EQ(d.html("e"), std::string("a&nbsp;"));  // a trailing space stays visible
  d.type("b");
  EXPECT_EQ(d.html("e"), std::string("a b"));
  EXPECT_EQ(d.take(), std::string("beforeinput insertText 'a',input insertText 'a',beforeinput insertText ' ',"
                                  "input insertText ' ',beforeinput insertText 'b',input insertText 'b'"));
  d.type("  c");
  EXPECT_EQ(d.html("e"), std::string("a b &nbsp;c"));
}

TEST(EditingContentEditable, BeforeinputTargetRanges) {
  EditDoc d("<div id=e contenteditable>abc</div>");
  d.focus("e");
  d.caret(d.text("e"), 2);
  std::string ranges;
  d.on(d.byId("e"), "beforeinput", [&](dom::Event& e) {
    for (const auto& r : static_cast<dom::InputEvent&>(e).getTargetRanges())
      ranges += std::to_string(r->startOffset()) + "-" + std::to_string(r->endOffset()) + ";";
  });
  d.press("Backspace");
  EXPECT_EQ(ranges, std::string("1-2;"));
  EXPECT_EQ(d.html("e"), std::string("ac"));
}

TEST(EditingContentEditable, ParagraphsSplitAndMerge) {
  EditDoc d("<div id=e contenteditable><p>abcd</p></div>");
  d.focus("e");
  d.caret(d.byId("e")->firstChild()->firstChild(), 2);
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("<p>ab</p><p>cd</p>"));
  d.type("X");
  EXPECT_EQ(d.html("e"), std::string("<p>ab</p><p>Xcd</p>"));
  d.press("Backspace");
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("<p>abcd</p>"));
  d.press("End");
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("<p>abcd</p><p><br></p>"));
  d.type("e");
  EXPECT_EQ(d.html("e"), std::string("<p>abcd</p><p>e</p>"));
  d.press("Backspace");
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("<p>abcd</p>"));
}

TEST(EditingContentEditable, EnterInTheHostMakesDivs) {
  EditDoc d("<div id=e contenteditable>abc</div>");
  d.focus("e");
  d.caret(d.text("e"), 3);
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("abc<div><br></div>"));
  d.type("d");
  EXPECT_EQ(d.html("e"), std::string("abc<div>d</div>"));
  d.caret(d.text("e"), 1);
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("a<div>bc</div><div>d</div>"));
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("abc<div>d</div>"));
}

TEST(EditingContentEditable, LineBreaksAndPlaceholders) {
  EditDoc d("<div id=e contenteditable>ab</div><div id=p contenteditable=plaintext-only>x</div>");
  d.focus("e");
  d.caret(d.text("e"), 2);
  d.press("Enter", kModifierShift, "\r");
  EXPECT_EQ(d.html("e"), std::string("ab<br><br>"));
  d.type("c");
  EXPECT_EQ(d.html("e"), std::string("ab<br>c"));
  d.press("Backspace");
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("ab"));
  d.focus("p");
  d.caret(d.text("p"), 1);
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("p"), std::string("x<br><br>"));
  EXPECT_FALSE(d.editor().execCommand(String("bold"), false, String()));
}

TEST(EditingContentEditable, DeleteAcrossBlocksAndInlineMarkup) {
  EditDoc d("<div id=e contenteditable><p>a<b>bc</b>d</p><ul><li>ef</li><li>gh</li></ul></div>");
  d.focus("e");
  dom::Node* bc = d.byId("e")->firstChild()->firstChild()->nextSibling()->firstChild();
  dom::Node* gh = d.byId("e")->lastChild()->lastChild()->firstChild();
  d.select(bc, 1, gh, 1);
  d.press("Delete");
  EXPECT_EQ(d.html("e"), std::string("<p>a<b>b</b>h</p>"));
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.html("e"), std::string("<p>a<b>bc</b>d</p><ul><li>ef</li><li>gh</li></ul>"));
  EXPECT_TRUE(d.editor().redo());
  EXPECT_EQ(d.html("e"), std::string("<p>a<b>b</b>h</p>"));
}

TEST(EditingContentEditable, EmptyListItemEndsTheList) {
  EditDoc d("<div id=e contenteditable><ul><li>a</li></ul></div>");
  d.focus("e");
  d.caret(d.byId("e")->firstChild()->firstChild()->firstChild(), 1);
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("<ul><li>a</li><li><br></li></ul>"));
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), std::string("<ul><li>a</li></ul><div><br></div>"));
}

// HTML §6.8.5: a contenteditable=false island inside the host is an editing boundary. The caret steps over it, deletion
// removes it whole, its own text is never edited, and a selection reaching into it is pulled back to the boundary.
TEST(EditingContentEditable, NonEditableIslandsAreEditingBoundaries) {
  const char* kHtml = "<div id=e contenteditable>ab<span id=s contenteditable=false>XYZ</span>cd</div>";
  const std::string kOriginal = "ab<span id=\"s\" contenteditable=\"false\">XYZ</span>cd";
  EditDoc d(kHtml);
  d.focus("e");
  dom::Node* ab = d.text("e", 0);
  dom::Node* cd = d.text("e", 2);
  RefPtr<dom::Selection> sel = d.document().getSelection();
  d.caret(cd, 1);
  d.press("ArrowLeft");
  d.press("ArrowLeft");
  EXPECT_FALSE(d.byId("s")->contains(sel->anchorNode()));
  EXPECT_TRUE(sel->anchorNode() == d.byId("e") && sel->anchorOffset() == 1u);
  d.press("ArrowLeft");
  EXPECT_TRUE(sel->anchorNode() == ab && sel->anchorOffset() == 1u);
  d.press("ArrowRight");
  EXPECT_TRUE(sel->anchorNode() == d.byId("e") && sel->anchorOffset() == 1u);
  d.press("ArrowRight");
  EXPECT_TRUE(sel->anchorNode() == cd && sel->anchorOffset() == 0u);
  // Backspace after the island removes it whole; the next one deletes the character before it.
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("abcd"));
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("acd"));
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.html("e"), kOriginal);
  // Delete before it.
  d.caret(d.text("e", 0), 2);
  d.press("Delete");
  EXPECT_EQ(d.html("e"), std::string("abcd"));
  EXPECT_TRUE(d.editor().undo());
  EXPECT_EQ(d.html("e"), kOriginal);
  // A caret inside the island is not editable: typing, Backspace and Enter do nothing (no caret jump to the start).
  d.caret(d.byId("s")->firstChild(), 1);
  d.type("Q");
  d.press("Backspace");
  d.press("Enter", 0, "\r");
  EXPECT_EQ(d.html("e"), kOriginal);
  // A selection from editable text into the island deletes up to the boundary only.
  d.select(d.text("e", 0), 1, d.byId("s")->firstChild(), 1);
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("a<span id=\"s\" contenteditable=\"false\">XYZ</span>cd"));
  // A selection over the island removes it whole.
  d.select(d.text("e", 0), 0, d.text("e", 2), 1);
  d.press("Delete");
  EXPECT_EQ(d.html("e"), std::string("d"));
  // Copy keeps the island's text.
  EditDoc c(kHtml);
  c.focus("e");
  c.select(c.text("e", 0), 1, c.text("e", 2), 1);
  EXPECT_EQ(utf8(c.editor().selectedText()), std::string("bXYZc"));
}

TEST(EditingContentEditable, BlockIslandsAndHostsNestedInIslands) {
  const char* kHtml = "<div id=e contenteditable><p id=a>one</p><div id=s contenteditable=false>BL<b>O</b>CK</div><p id=b>two</p></div>";
  const std::string kOriginal =
      "<p id=\"a\">one</p><div id=\"s\" contenteditable=\"false\">BL<b>O</b>CK</div><p id=\"b\">two</p>";
  const std::string kWithout = "<p id=\"a\">one</p><p id=\"b\">two</p>";
  // Delete at the end of the paragraph before a block island removes the island whole and keeps the caret; its content
  // never joins the editable paragraph (Chrome).
  {
    EditDoc d(kHtml);
    d.focus("e");
    d.caret(d.text("a"), 3);
    d.press("Delete");
    EXPECT_EQ(d.html("e"), kWithout);
    EXPECT_TRUE(d.document().getSelection()->anchorNode() == d.text("a") && d.document().getSelection()->anchorOffset() == 3u);
    EXPECT_TRUE(d.editor().undo());
    EXPECT_EQ(d.html("e"), kOriginal);
    d.caret(d.text("a"), 3);
    EXPECT_TRUE(d.editor().execCommand(String("forwardDelete"), false, String()));
    EXPECT_EQ(d.html("e"), kWithout);
  }
  // Backspace at the start of the paragraph after it, and execCommand('delete'), do the same.
  {
    EditDoc d(kHtml);
    d.focus("e");
    d.caret(d.text("b"), 0);
    d.press("Backspace");
    EXPECT_EQ(d.html("e"), kWithout);
    EXPECT_TRUE(d.document().getSelection()->anchorNode() == d.text("b") && d.document().getSelection()->anchorOffset() == 0u);
    EXPECT_TRUE(d.editor().undo());
    EXPECT_EQ(d.html("e"), kOriginal);
    d.caret(d.text("b"), 0);
    EXPECT_TRUE(d.editor().execCommand(String("delete"), false, String()));
    EXPECT_EQ(d.html("e"), kWithout);
  }
  // A <p contenteditable=false> island, and a trailing island.
  {
    EditDoc d("<div id=e contenteditable><p id=a>one</p><p id=s contenteditable=false>BLOCK</p><p id=b>two</p></div>");
    d.focus("e");
    d.caret(d.text("a"), 3);
    d.press("Delete");
    EXPECT_EQ(d.html("e"), kWithout);
    EditDoc t("<div id=e contenteditable><p id=a>one</p><div id=s contenteditable=false>BLOCK</div></div>");
    t.focus("e");
    t.caret(t.text("a"), 3);
    t.press("Delete");
    EXPECT_EQ(t.html("e"), std::string("<p id=\"a\">one</p>"));
    t.press("Delete");
    EXPECT_EQ(t.html("e"), std::string("<p id=\"a\">one</p>"));
  }
  // A selection from an editable paragraph into the island deletes up to the island, which stays untouched.
  {
    EditDoc d(kHtml);
    d.focus("e");
    d.select(d.text("a"), 1, d.byId("s")->firstChild(), 2);
    d.press("Backspace");
    EXPECT_EQ(d.html("e"), std::string("<p id=\"a\">o</p><div id=\"s\" contenteditable=\"false\">BL<b>O</b>CK</div><p id=\"b\">two</p>"));
    d.select(d.text("a"), 1, d.byId("s")->firstChild(), 1);
    d.press("Delete");
    EXPECT_EQ(d.html("s"), std::string("BL<b>O</b>CK"));
  }
  // The host nested inside the island is its own editing host.
  EditDoc n("<div id=e contenteditable>a<span id=s contenteditable=false>X<b id=n contenteditable>in</b></span>b</div>");
  n.focus("n");
  n.caret(n.text("n"), 2);
  n.type("Q");
  EXPECT_EQ(n.html("n"), std::string("inQ"));
  // Select all over a host that starts with an island, then delete.
  EditDoc a("<div id=e contenteditable><span contenteditable=false>X</span>ab</div>");
  a.focus("e");
  a.caret(a.text("e", 1), 1);
  a.editor().selectAll();
  a.press("Backspace");
  EXPECT_EQ(a.html("e"), std::string(""));  // as for a host of text only
  // An inline island in the next paragraph moves whole with it when the paragraphs merge.
  EditDoc m("<div id=e contenteditable><p id=a>one</p><p>x<span id=s contenteditable=false>Y</span>z</p></div>");
  m.focus("e");
  m.caret(m.text("a"), 3);
  m.press("Delete");
  EXPECT_EQ(m.html("e"), std::string("<p id=\"a\">onex<span id=\"s\" contenteditable=\"false\">Y</span>z</p>"));
}

TEST(EditingContentEditable, SelectAllChildrenThenDeleteKeepsAParagraph) {
  EditDoc d("<div id=e contenteditable><p>one</p><p>two</p></div>");
  d.focus("e");
  d.select(d.byId("e"), 0, d.byId("e"), 2);
  d.press("Backspace");
  EXPECT_EQ(d.html("e"), std::string("<p><br></p>"));
  d.type("x");
  EXPECT_EQ(d.html("e"), std::string("<p>x</p>"));
}

TEST(EditingContentEditable, ArrowKeysMoveThroughBlocks) {
  EditDoc d("<div id=e contenteditable><p>ab</p><p>cd</p></div>");
  d.focus("e");
  dom::Node* ab = d.byId("e")->firstChild()->firstChild();
  dom::Node* cd = d.byId("e")->lastChild()->firstChild();
  d.caret(ab, 2);
  d.press("ArrowRight");
  EXPECT_EQ(d.document().getSelection()->focusNode(), cd);
  EXPECT_EQ(d.document().getSelection()->focusOffset(), 0u);
  d.press("ArrowUp");
  EXPECT_EQ(d.document().getSelection()->focusNode(), ab);
  EXPECT_EQ(d.document().getSelection()->focusOffset(), 0u);
  d.press("ArrowDown", kModifierShift);
  EXPECT_EQ(d.selection(), std::string("ab"));  // Range.toString (no newline between the paragraphs)
  EXPECT_EQ(utf8(d.editor().selectedText()), std::string("ab\n"));
}

// --- execCommand ------------------------------------------------------------------------------------------------------------

TEST(EditingExecCommand, BoldItalicUnderlineToggle) {
  EditDoc d("<div id=e contenteditable>abcd</div>");
  d.focus("e");
  d.select(d.text("e"), 1, d.text("e"), 3);
  d.record({"beforeinput", "input"});
  ExceptionState es;
  EXPECT_TRUE(html::execCommand(d.document(), String("bold"), false, String(), es));
  EXPECT_EQ(d.html("e"), std::string("a<b>bc</b>d"));
  EXPECT_EQ(d.take(), std::string("input formatBold null"));  // execCommand fires no beforeinput
  EXPECT_TRUE(d.editor().queryCommandState(String("bold")));
  EXPECT_EQ(utf8(d.editor().queryCommandValue(String("bold"))), std::string("true"));
  EXPECT_EQ(d.selection(), std::string("bc"));
  EXPECT_TRUE(html::execCommand(d.document(), String("Bold"), false, String(), es));
  EXPECT_EQ(d.html("e"), std::string("abcd"));
  EXPECT_FALSE(d.editor().queryCommandState(String("bold")));
  EXPECT_TRUE(d.editor().execCommand(String("italic"), false, String()));
  EXPECT_TRUE(d.editor().execCommand(String("underline"), false, String()));
  EXPECT_EQ(d.html("e"), std::string("a<i><u>bc</u></i>d"));
  EXPECT_TRUE(d.editor().execCommand(String("italic"), false, String()));
  EXPECT_EQ(d.html("e"), std::string("a<u>bc</u>d"));
}

TEST(EditingExecCommand, TypingStyleAppliesToTheNextText) {
  EditDoc d("<div id=e contenteditable>ab</div>");
  d.focus("e");
  d.caret(d.text("e"), 2);
  EXPECT_TRUE(d.editor().handleKeyboardShortcut(String("b"), kModifierMeta));
  EXPECT_TRUE(d.editor().queryCommandState(String("bold")));
  d.type("cd");
  EXPECT_EQ(d.html("e"), std::string("ab<b>cd</b>"));
}

TEST(EditingExecCommand, LinksAndUnlink) {
  EditDoc d("<div id=e contenteditable>one two</div>");
  d.focus("e");
  d.select(d.text("e"), 4, d.text("e"), 7);
  EXPECT_TRUE(d.editor().execCommand(String("createLink"), false, String("https://x.test/")));
  EXPECT_EQ(d.html("e"), std::string("one <a href=\"https://x.test/\">two</a>"));
  EXPECT_FALSE(d.editor().execCommand(String("createLink"), false, String()));
  EXPECT_TRUE(d.editor().execCommand(String("unlink"), false, String()));
  EXPECT_EQ(d.html("e"), std::string("one two"));
  d.caret(d.text("e"), 0);
  EXPECT_TRUE(d.editor().execCommand(String("createLink"), false, String("u")));
  EXPECT_EQ(d.html("e"), std::string("<a href=\"u\">u</a>one two"));
}

TEST(EditingExecCommand, UnlinkLeavesLinksInsideIslands) {
  EditDoc d("<div id=e contenteditable>ab<span id=s contenteditable=false>X<a href=h>Y</a>Z</span>c<a href=k>d</a></div>");
  d.focus("e");
  ExceptionState es;
  d.document().getSelection()->selectAllChildren(*d.byId("e"), es);
  EXPECT_TRUE(d.editor().execCommand(String("unlink"), false, String()));
  EXPECT_EQ(d.html("e"), std::string("ab<span id=\"s\" contenteditable=\"false\">X<a href=\"h\">Y</a>Z</span>cd"));
}

TEST(EditingExecCommand, InsertTextDeleteAndEnablement) {
  EditDoc d("<div id=e contenteditable>abc</div><p id=p>static</p><input id=i value=xy>");
  ExceptionState es;
  d.caret(d.text("p"), 2);
  EXPECT_FALSE(html::execCommand(d.document(), String("insertText"), false, String("Q"), es));
  EXPECT_FALSE(d.editor().queryCommandEnabled(String("insertText")));
  EXPECT_TRUE(d.editor().queryCommandEnabled(String("selectAll")));
  d.caret(d.text("e"), 1);
  EXPECT_TRUE(d.editor().queryCommandEnabled(String("insertText")));
  EXPECT_TRUE(html::execCommand(d.document(), String("insertText"), false, String("Q"), es));
  EXPECT_EQ(d.html("e"), std::string("aQbc"));
  EXPECT_TRUE(html::execCommand(d.document(), String("delete"), false, String(), es));
  EXPECT_TRUE(html::execCommand(d.document(), String("forwardDelete"), false, String(), es));
  EXPECT_EQ(d.html("e"), std::string("ac"));
  EXPECT_TRUE(html::execCommand(d.document(), String("insertParagraph"), false, String(), es));
  EXPECT_EQ(d.html("e"), std::string("a<div>c</div>"));
  EXPECT_TRUE(html::execCommand(d.document(), String("undo"), false, String(), es));
  EXPECT_EQ(d.html("e"), std::string("ac"));
  EXPECT_FALSE(html::execCommand(d.document(), String("paste"), false, String(), es));
  EXPECT_EQ(utf8(d.editor().queryCommandValue(String("defaultParagraphSeparator"))), std::string("div"));
  d.focus("i");
  EXPECT_TRUE(html::execCommand(d.document(), String("selectAll"), false, String(), es));
  EXPECT_TRUE(html::execCommand(d.document(), String("insertText"), false, String("z"), es));
  EXPECT_EQ(d.value("i"), std::string("z"));
  EXPECT_FALSE(html::execCommand(d.document(), String("bold"), false, String(), es));
}

TEST(EditingExecCommand, DesignMode) {
  EditDoc d("<p id=p>hi</p>");
  html::setDesignMode(d.document(), String("on"));
  d.caret(d.text("p"), 2);
  d.type("!");
  EXPECT_EQ(d.html("p"), std::string("hi!"));
  html::setDesignMode(d.document(), String("off"));
  EXPECT_FALSE(d.editor().insertText(String("?")));
  EXPECT_EQ(d.html("p"), std::string("hi!"));
}

// --- clipboard --------------------------------------------------------------------------------------------------------------

TEST(EditingClipboard, CopyCutPasteEvents) {
  EditDoc d("<p id=p>copy me</p><div id=e contenteditable>xyz</div>");
  d.record({"copy", "cut", "paste", "beforeinput", "input"});
  d.select(d.text("p"), 0, d.text("p"), 4);
  Editor::setClipboardText(String("old"));
  d.editor().copy();
  EXPECT_EQ(utf8(Editor::clipboardText()), std::string("copy"));
  d.focus("e");
  d.select(d.text("e"), 1, d.text("e"), 2);
  d.editor().cut();
  EXPECT_EQ(utf8(Editor::clipboardText()), std::string("y"));
  EXPECT_EQ(d.html("e"), std::string("xz"));
  d.editor().paste();
  EXPECT_EQ(d.html("e"), std::string("xyz"));
  EXPECT_EQ(d.take(), std::string("copy,cut,beforeinput deleteByCut null,input deleteByCut null,paste,"
                                  "beforeinput insertFromPaste null,input insertFromPaste null"));
  // A cancelled copy leaves the clipboard to the page; a cancelled paste inserts nothing.
  d.on(d.document().windowEventTarget(), "copy", [](dom::Event& e) { e.preventDefault(); });
  d.on(d.document().windowEventTarget(), "paste", [](dom::Event& e) { e.preventDefault(); });
  d.select(d.text("e"), 0, d.text("e"), 3);
  d.editor().copy();
  EXPECT_EQ(utf8(Editor::clipboardText()), std::string("y"));
  d.editor().paste();
  EXPECT_EQ(d.html("e"), std::string("xyz"));
}

// Command (or Control) shortcuts reach the editor from the keyboard: select all, copy, cut, paste, undo, redo, bold.
TEST(EditingClipboard, KeyboardShortcuts) {
  EditDoc d("<input id=i value=abc><div id=e contenteditable>xyz</div>");
  d.focus("i");
  Editor::setClipboardText(String("old"));
  d.press("a", kModifierMeta);
  d.press("c", kModifierMeta);
  EXPECT_EQ(utf8(Editor::clipboardText()), std::string("abc"));
  d.press("x", kModifierMeta);
  EXPECT_EQ(d.value("i"), std::string(""));
  d.press("v", kModifierMeta);
  d.press("v", kModifierControl);
  EXPECT_EQ(d.value("i"), std::string("abcabc"));
  d.press("z", kModifierMeta);
  EXPECT_EQ(d.value("i"), std::string("abc"));
  d.press("Z", kModifierMeta | kModifierShift);
  EXPECT_EQ(d.value("i"), std::string("abcabc"));
  d.focus("e");
  d.select(d.text("e"), 0, d.text("e"), 2);
  d.press("b", kModifierMeta);
  EXPECT_EQ(d.html("e"), std::string("<b>xy</b>z"));
  // A page that cancels the keydown keeps the shortcut from running.
  d.on(d.document().windowEventTarget(), "keydown", [](dom::Event& e) { e.preventDefault(); });
  d.press("i", kModifierMeta);
  EXPECT_EQ(d.html("e"), std::string("<b>xy</b>z"));
}

TEST(EditingClipboard, MultiLinePasteMakesParagraphsAndPasswordsDoNotCopy) {
  EditDoc d("<div id=e contenteditable>a</div><input id=pw type=password value=secret>");
  d.focus("e");
  d.caret(d.text("e"), 1);
  Editor::setClipboardText(String("1\n2"));
  d.editor().paste();
  EXPECT_EQ(d.html("e"), std::string("a1<div>2</div>"));
  d.focus("pw");
  d.editor().selectAll();
  Editor::setClipboardText(String("keep"));
  d.editor().copy();
  d.editor().cut();
  EXPECT_EQ(utf8(Editor::clipboardText()), std::string("keep"));
  EXPECT_EQ(d.value("pw"), std::string("secret"));
}

// --- selection --------------------------------------------------------------------------------------------------------------

// Script focus() puts the caret in an editing host at once (Blink's UpdateSelectionOnFocus), so a selection script makes
// afterwards outside the host makes typing do nothing; one already inside the host stays.
TEST(EditingSelection, ScriptFocusPlacesTheCaretAtOnce) {
  EditDoc d("<div id=e contenteditable>abc</div><p id=o>outside</p>");
  d.frame().requestFocusChange(d.byId("e"));
  RefPtr<dom::Selection> sel = d.document().getSelection();
  EXPECT_TRUE(sel->anchorNode() == d.text("e") && sel->anchorOffset() == 0u);
  d.caret(d.text("o"), 2);
  d.type("Q");
  EXPECT_EQ(d.html("e"), std::string("abc"));
  EXPECT_EQ(d.html("o"), std::string("outside"));
  d.caret(d.text("e"), 2);
  d.frame().requestFocusWithOptions(d.byId("e"), false, std::nullopt);
  EXPECT_TRUE(sel->anchorNode() == d.text("e") && sel->anchorOffset() == 2u);
  d.type("Q");
  EXPECT_EQ(d.html("e"), std::string("abQc"));
}

TEST(EditingSelection, ModifyByWordCharacterAndBoundaries) {
  EditDoc d("<p id=p>hello world foo</p>");
  d.caret(d.text("p"), 0);
  d.editor().modifySelection(String("move"), String("forward"), String("word"));
  EXPECT_EQ(d.document().getSelection()->focusOffset(), 5u);
  d.editor().modifySelection(String("Move"), String("Forward"), String("Word"));
  EXPECT_EQ(d.document().getSelection()->focusOffset(), 11u);
  d.editor().modifySelection(String("extend"), String("backward"), String("character"));
  EXPECT_EQ(d.selection(), std::string("d"));
  d.editor().modifySelection(String("extend"), String("forward"), String("lineboundary"));
  EXPECT_EQ(d.selection(), std::string(" foo"));
  d.editor().modifySelection(String("move"), String("backward"), String("documentboundary"));
  EXPECT_EQ(d.document().getSelection()->focusOffset(), 0u);
  EXPECT_TRUE(d.document().getSelection()->isCollapsed());
  // Through the DOM entry point (validation there, movement here).
  d.document().getSelection()->modify(String("extend"), String("right"), String("word"));
  EXPECT_EQ(d.selection(), std::string("hello"));
  d.document().getSelection()->modify(String("bogus"), String("right"), String("word"));
  EXPECT_EQ(d.selection(), std::string("hello"));
}

TEST(EditingSelection, MouseClickDoubleClickTripleClickAndDrag) {
  EditDoc d("<p id=p style='margin:0'>one <span id=w>two</span> three</p><p id=q>second para</p><input id=i value='alpha beta'>");
  gfx::DoubleRect w = d.rect("w");
  d.click(static_cast<float>(w.x + 2), static_cast<float>(w.y + w.height / 2));
  EXPECT_TRUE(d.document().getSelection()->isCollapsed());
  EXPECT_EQ(utf8(d.document().getSelection()->type()), std::string("Caret"));
  d.click(static_cast<float>(w.x + w.width / 2), static_cast<float>(w.y + w.height / 2), 2);
  EXPECT_EQ(d.selection(), std::string("two"));
  d.click(static_cast<float>(w.x + w.width / 2), static_cast<float>(w.y + w.height / 2), 3);
  EXPECT_EQ(d.selection(), std::string("one two three"));
  // A drag from "one" to "two" selects across.
  gfx::DoubleRect p = d.rect("p");
  d.mouse(PlatformMouseEvent::Move, static_cast<float>(p.x + 1), static_cast<float>(p.y + 5), 0, 0);
  d.mouse(PlatformMouseEvent::Down, static_cast<float>(p.x + 1), static_cast<float>(p.y + 5), 1, 1);
  d.mouse(PlatformMouseEvent::Move, static_cast<float>(w.right() - 1), static_cast<float>(w.y + 5), 1, 0);
  d.mouse(PlatformMouseEvent::Up, static_cast<float>(w.right() - 1), static_cast<float>(w.y + 5), 0, 1);
  EXPECT_EQ(d.selection(), std::string("one two"));
  // Shift+click extends.
  gfx::DoubleRect q = d.rect("q");
  d.click(static_cast<float>(q.x + 1), static_cast<float>(q.y + 5), 1, kModifierShift);
  EXPECT_EQ(d.selection().substr(0, 7), std::string("one two"));
  // In a text control the selection is the control's.
  gfx::DoubleRect i = d.rect("i");
  d.click(static_cast<float>(i.right() - 4), static_cast<float>(i.y + i.height / 2), 2);
  EXPECT_EQ(d.control("i").start, 6u);
  EXPECT_EQ(d.control("i").end, 10u);
}

TEST(EditingSelection, UserSelectNoneDoesNotStartASelection) {
  EditDoc d("<p id=p>keep</p><p id=n style='user-select:none'>none</p>");
  d.select(d.text("p"), 0, d.text("p"), 4);
  gfx::DoubleRect n = d.rect("n");
  d.click(static_cast<float>(n.x + 2), static_cast<float>(n.y + 5));
  EXPECT_EQ(d.selection(), std::string("keep"));
}

TEST(EditingSelection, SelectAllScopes) {
  EditDoc d("<p id=p>page</p><div id=e contenteditable><p>in</p><p>side</p></div>");
  d.caret(d.text("p"), 1);
  d.editor().selectAll();
  EXPECT_EQ(utf8(d.editor().selectedText()), std::string("page\nin\nside"));
  d.focus("e");
  d.caret(d.byId("e")->firstChild()->firstChild(), 1);
  d.editor().selectAll();
  EXPECT_EQ(utf8(d.editor().selectedText()), std::string("in\nside"));
}

TEST(EditingSelection, PaintingDataAndCaret) {
  EditDoc d("<div id=e contenteditable style='width:200px'>abc</div><input id=i value=hello>");
  d.focus("e");
  d.caret(d.text("e"), 1);
  CaretRect c = d.editor().caretRect();
  EXPECT_TRUE(c.visible);
  EXPECT_GT(c.rect.x, 0.f);
  EXPECT_GT(c.rect.height, 0.f);
  EXPECT_TRUE(d.editor().selectionForPainting() == nullptr);
  d.select(d.text("e"), 0, d.text("e"), 2);
  const dom::Range* r = d.editor().selectionForPainting();
  ASSERT_TRUE(r != nullptr);
  EXPECT_EQ(r->endOffset(), 2u);
  EXPECT_EQ(d.editor().selectionRectsInViewport().size(), 1u);
  EXPECT_FALSE(d.editor().caretRect().visible);
  d.focus("i");
  d.editor().selectAll();
  r = d.editor().selectionForPainting();
  ASSERT_TRUE(r != nullptr);
  EXPECT_TRUE(r->startContainer()->isInShadowTree());
  EXPECT_EQ(r->endOffset(), 5u);
}

// Interactive mode paints what the editor reports: the typed text and the caret of the focused field, and the ::selection
// highlight of a selected range (headless dumps never show the caret).
TEST(EditingSelection, TypedTextCaretAndSelectionArePainted) {
  EditDoc d("<input id=i style='position:absolute;left:10px;top:10px;width:200px;height:30px;font:20px monospace;border:0;"
            "padding:0;outline:none;color:black;background:white'>"
            "<div id=e contenteditable style='position:absolute;left:10px;top:60px;font:20px monospace;outline:none'>select me</div>",
            300, 120, false);
  auto render = [&] {
    d.frame().invalidatePaint();
    d.frame().updateLifecycle(LifecycleTarget::Paint);
    ::Canvas canvas = ::Canvas::createVirtual(300, 120);
    gfx::ExtCanvas ext(canvas);
    if (RefPtr<const paint::DisplayList> list = d.frame().displayList()) paint::rasterize(*list, ext, paint::RasterOptions());
    return ext.readPixels(gfx::IntRect(0, 0, 300, 120));
  };
  auto count = [](const RefPtr<gfx::Bitmap>& b, gfx::IntRect r, auto match) {
    int n = 0;
    for (int y = std::max(0, r.y); b && y < std::min(b->height(), r.y + r.height); ++y)
      for (int x = std::max(0, r.x); x < std::min(b->width(), r.x + r.width); ++x)
        if (match(b->row(y) + x * 4)) ++n;
    return n;
  };
  auto inked = [](const uint8_t* p) { return p[0] < 200 && p[1] < 200 && p[2] < 200; };
  d.focus("i");
  d.type("hello");
  EXPECT_EQ(d.value("i"), std::string("hello"));
  const CaretRect caret = d.editor().caretRectInViewport();
  ASSERT_TRUE(caret.visible);
  RefPtr<gfx::Bitmap> focused = render();
  EXPECT_GT(count(focused, gfx::IntRect(10, 10, static_cast<int>(caret.rect.x) - 12, 30), inked), 60);  // the text
  const gfx::IntRect column(static_cast<int>(caret.rect.x) - 1, static_cast<int>(caret.rect.y) + 2, 3, static_cast<int>(caret.rect.height) - 4);
  d.page.focusController().unfocus(d.frame());
  RefPtr<gfx::Bitmap> blurred = render();
  EXPECT_GE(count(focused, column, inked) - count(blurred, column, inked), column.height);  // the caret bar
  // A selected range shows the selection color (the active or the inactive platform highlight).
  d.focus("e");
  d.select(d.text("e"), 0, d.text("e"), 6);
  RefPtr<gfx::Bitmap> selected = render();
  auto highlight = [](const uint8_t* p) {
    auto near = [p](int red, int green, int blue) { return std::abs(p[0] - red) <= 4 && std::abs(p[1] - green) <= 4 && std::abs(p[2] - blue) <= 4; };
    return near(179, 215, 255) || near(220, 220, 220);
  };
  // (the unselected text's antialiasing has some grey of its own)
  EXPECT_GT(count(selected, gfx::IntRect(10, 60, 80, 24), highlight) - count(blurred, gfx::IntRect(10, 60, 80, 24), highlight), 200);
}

TEST(EditingSelection, TypingRevealsTheCaretInAScroller) {
  EditDoc d("<textarea id=t rows=2 cols=10></textarea>");
  d.focus("t");
  for (int i = 0; i < 8; ++i) {
    d.type("x");
    d.press("Enter", 0, "\r");
  }
  d.frame().updateStyleAndLayout();
  EXPECT_GT(layout::scrollTop(*d.byId("t")), 0.0);
}

// --- robustness -------------------------------------------------------------------------------------------------------------

TEST(EditingRobustness, ListenersThatRemoveTheEditedElement) {
  EditDoc d("<div id=e contenteditable>abc</div><input id=i value=v>");
  d.focus("e");
  d.caret(d.text("e"), 3);
  d.on(d.byId("e"), "beforeinput", [&](dom::Event&) { d.byId("e")->remove(); });
  d.type("x");
  d.press("Backspace");
  d.press("Enter", 0, "\r");
  EXPECT_TRUE(d.byId("e") == nullptr);
  d.focus("i");
  d.on(d.byId("i"), "input", [&](dom::Event&) {
    if (dom::Element* i = d.byId("i")) i->remove();
  });
  d.type("ab");
  d.editor().undo();
  d.editor().redo();
  d.editor().moveSelection(SelectionDirection::Down, TextGranularity::Line, true);
  SUCCEED();
}

TEST(EditingRobustness, RandomCommandSweep) {
  std::mt19937 rng(20261112);
  for (int round = 0; round < 3; ++round) {
    EditDoc d("<div id=e contenteditable><p>al<b>pha</b> beta</p><ul><li>one</li><li>t<i>w</i>o</li></ul>"
              "<div>x<br>y<img src=data:, width=4 height=4>z</div><table><tr><td>c1</td><td>c2</td></tr></table>"
              "<p contenteditable=false>locked</p><pre>p  re\nline</pre></div>");
    d.focus("e");
    for (int step = 0; step < 250; ++step) {
      dom::Element* host = d.byId("e");
      ASSERT_TRUE(host != nullptr);
      switch (rng() % 16) {
        case 0: d.type("q"); break;
        case 1: d.type(" "); break;
        case 2: d.press("Backspace"); break;
        case 3: d.press("Delete"); break;
        case 4: d.press("Enter", 0, "\r"); break;
        case 5: d.press("Enter", kModifierShift, "\r"); break;
        case 6: d.press(rng() % 2 ? "ArrowLeft" : "ArrowRight", rng() % 2 ? kModifierShift : 0); break;
        case 7: d.press(rng() % 2 ? "ArrowUp" : "ArrowDown", rng() % 2 ? kModifierShift : 0); break;
        case 8: d.editor().execCommand(String(rng() % 2 ? "bold" : "italic"), false, String()); break;
        case 9: d.editor().undo(); break;
        case 10: d.editor().redo(); break;
        case 11: d.editor().execCommand(String(rng() % 2 ? "createLink" : "unlink"), false, String("l")); break;
        case 12: {
          // A random selection inside the host.
          std::vector<dom::Node*> nodes;
          for (dom::Node* n = host; n; n = dom::NodeTraversal::next(*n, host)) nodes.push_back(n);
          dom::Node* a = nodes[rng() % nodes.size()];
          dom::Node* b = nodes[rng() % nodes.size()];
          d.select(a, static_cast<unsigned>(rng() % (dom::nodeLength(*a) + 1)), b, static_cast<unsigned>(rng() % (dom::nodeLength(*b) + 1)));
          break;
        }
        case 13: d.press("Backspace", kModifierAlt); break;
        case 14: d.editor().cut(); d.editor().paste(); break;
        case 15: {
          // Script removes a random descendant.
          std::vector<dom::Node*> nodes;
          for (dom::Node* n = host->firstChild(); n; n = dom::NodeTraversal::next(*n, host)) nodes.push_back(n);
          if (!nodes.empty() && rng() % 3 == 0) nodes[rng() % nodes.size()]->remove();
          break;
        }
      }
      RefPtr<dom::Selection> sel = d.document().getSelection();
      if (sel->rangeCount()) {
        EXPECT_TRUE(editing::isValidPosition({sel->anchorNode(), sel->anchorOffset()}));
      }
    }
    while (d.editor().undo()) {
    }
    SUCCEED();
  }
}

TEST(EditingRobustness, DeepNestingAndLongText) {
  std::string deep = "<div id=e contenteditable>";
  for (int i = 0; i < 600; ++i) deep += "<span>";
  deep += "x";
  for (int i = 0; i < 600; ++i) deep += "</span>";
  deep += "</div><textarea id=t></textarea>";
  EditDoc d(deep);
  d.focus("e");
  d.editor().moveSelection(SelectionDirection::Forward, TextGranularity::DocumentBoundary, false);
  d.type("ab");
  d.press("Enter", 0, "\r");
  d.press("Backspace");
  d.press("ArrowUp");
  d.editor().selectAll();
  d.editor().execCommand(String("bold"), false, String());
  while (d.editor().undo()) {
  }
  EXPECT_TRUE(d.byId("e") != nullptr);
  // A long single line: movement stays bounded.
  std::string longText(60000, 'w');
  for (size_t i = 7; i < longText.size(); i += 8) longText[i] = ' ';
  static_cast<html::HTMLTextAreaElement*>(d.byId("t"))->setValue(String::fromUtf8(longText));
  d.focus("t");
  d.press("ArrowDown");
  d.press("End");
  d.press("ArrowUp", kModifierShift);
  d.press("Backspace", kModifierAlt);
  EXPECT_GT(d.value("t").size(), 50000u);
}

TEST(EditingRobustness, FlatTextRoundTripsOnRandomTrees) {
  std::mt19937 rng(7);
  const char* const kTags[] = {"b", "div", "p", "span", "br", "i", "li", "img"};
  for (int round = 0; round < 20; ++round) {
    std::string markup = "<div id=r>";
    int open = 0;
    for (int i = 0; i < 40; ++i) {
      const int pick = static_cast<int>(rng() % 10);
      if (pick < 4) {
        markup += rng() % 3 ? "ab" : "  c\n d ";
      } else if (pick < 8) {
        const char* tag = kTags[rng() % 8];
        markup += std::string("<") + tag + ">";
        if (std::string(tag) != "br" && std::string(tag) != "img") ++open;
      } else if (open > 0) {
        markup += "</span>";
        --open;
      }
    }
    EditDoc d(markup + "</div>");
    editing::FlatText flat;
    flat.build(*d.byId("r"));
    for (size_t i = 0; i <= flat.length(); ++i) {
      const editing::Position p = flat.positionAt(i);
      ASSERT_TRUE(editing::isValidPosition(p));
      const size_t back = flat.indexOf(p);
      EXPECT_LE(back, flat.length());
      // A position maps back to its index, or to a neighbour that names the same place (around a separator).
      EXPECT_LE(back > i ? back - i : i - back, 1u);
    }
    // Every DOM position has an index.
    for (dom::Node* n = d.byId("r"); n; n = dom::NodeTraversal::next(*n, d.byId("r")))
      for (unsigned o = 0; o <= dom::nodeLength(*n); ++o) EXPECT_LE(flat.indexOf({n, o}), flat.length());
  }
}

// HTMLDocument-level APIs owned by html (HTML §8.4 dynamic markup insertion glue, §6.8.? designMode, execCommand
// routing) for the Document partial of html_interactive.json. document.open/write/close themselves are the parser's
// (html/parser/html_parser.h); browser editing installs the execCommand handler.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "dom/document.h"

namespace web::html {

// document.open(unused1, unused2): HTML §8.4.1 "document open steps" (the entry document is the document itself:
// bindings do not pass the entry realm).
dom::Document* openDocument(dom::Document& document, const String& unused1, const String& unused2, ExceptionState& es);
// document.open(url, name, features): "If this is not fully active, throw InvalidAccessError; return the result of
// running the window open steps" through the browser's hook (null without one).
dom::EventTarget* openDocument(dom::Document& document, const String& url, const String& name, const String& features,
                               ExceptionState& es);
using WindowOpenHook = dom::EventTarget* (*)(dom::Document&, const String& url, const String& name, const String& features,
                                            ExceptionState& es);
void setWindowOpenHook(WindowOpenHook hook);
// document.close(): HTML §8.4.2.
void closeDocument(dom::Document& document, ExceptionState& es);
// document.write(...text) / writeln(...text) (the TrustedHTML union collapses to DOMString).
// document.currentScript (HTML §4.12.1.1 "the currently executing script"): the classic script element being run (an SVG
// script element is not exposed), or null.
dom::Element* currentScript(dom::Document& document);
void writeDocument(dom::Document& document, const std::vector<String>& text, ExceptionState& es);
void writelnDocument(dom::Document& document, const std::vector<String>& text, ExceptionState& es);

// designMode (HTML §6.8.? / Blink Document::setDesignMode): "on" and "off" (ASCII case-insensitive) switch the
// mode; other values are ignored.
String designMode(dom::Document& document);
void setDesignMode(dom::Document& document, const String& value);

// execCommand and the queryCommand* family (the execCommand spec): routed to browser editing.
class EditingCommandHandler {
 public:
  virtual ~EditingCommandHandler() = default;
  virtual bool execCommand(dom::Document&, const String& command, bool showUI, const String& value) = 0;
  virtual bool queryCommandEnabled(dom::Document&, const String& command) = 0;
  virtual bool queryCommandIndeterm(dom::Document&, const String& command) = 0;
  virtual bool queryCommandState(dom::Document&, const String& command) = 0;
  virtual String queryCommandValue(dom::Document&, const String& command) = 0;
};
void setEditingCommandHandler(EditingCommandHandler* handler);
bool execCommand(dom::Document& document, const String& command, bool showUI, const String& value, ExceptionState& es);
bool queryCommandEnabled(dom::Document& document, const String& command, ExceptionState& es);
bool queryCommandIndeterm(dom::Document& document, const String& command, ExceptionState& es);
bool queryCommandState(dom::Document& document, const String& command, ExceptionState& es);
// True for the commands of the execCommand spec (and Chrome's extra ones), with or without an editing handler.
bool queryCommandSupported(dom::Document& document, const String& command, ExceptionState& es);
String queryCommandValue(dom::Document& document, const String& command, ExceptionState& es);

}  // namespace web::html

// Document APIs owned by html: dynamic markup insertion glue, designMode, execCommand routing.
#include "html/elements/scripting/document_apis.h"

#include "html/parser/html_parser.h"

namespace web::html {

namespace {
WindowOpenHook g_windowOpen = nullptr;
EditingCommandHandler* g_editing = nullptr;
int g_execCommandDepth = 0;

// The execCommand spec's command table (plus Chrome's "justifyNone", "unselect", "print", "transpose").
bool isSupportedCommand(const String& command) {
  static const char16_t* const kCommands[] = {
      u"backColor",         u"bold",          u"contentReadOnly",      u"copy",           u"createLink",
      u"cut",               u"decreaseFontSize", u"defaultParagraphSeparator", u"delete", u"fontName",
      u"fontSize",          u"foreColor",     u"formatBlock",          u"forwardDelete",  u"hiliteColor",
      u"increaseFontSize",  u"indent",        u"insertBrOnReturn",     u"insertHorizontalRule", u"insertHTML",
      u"insertImage",       u"insertLineBreak", u"insertOrderedList",  u"insertParagraph", u"insertText",
      u"insertUnorderedList", u"italic",      u"justifyCenter",        u"justifyFull",    u"justifyLeft",
      u"justifyNone",       u"justifyRight",  u"outdent",              u"paste",          u"print",
      u"redo",              u"removeFormat",  u"selectAll",            u"strikeThrough",  u"styleWithCSS",
      u"subscript",         u"superscript",   u"transpose",            u"underline",      u"undo",
      u"unlink",            u"unselect",      u"useCSS"};
  for (const char16_t* c : kCommands)
    if (command.equalsIgnoringASCIICase(c)) return true;
  return false;
}

// "If this's type is not "html", throw an InvalidStateError" (Chrome also accepts XHTML documents).
bool checkHTMLDocument(dom::Document& document, const char* method, ExceptionState& es) {
  if (document.isHTMLDocument() || document.contentType() == "application/xhtml+xml") return true;
  es.throwDOMException(DOMExceptionCode::InvalidStateError, String(method) + " is only supported on HTML documents.");
  return false;
}
}  // namespace

dom::Document* openDocument(dom::Document& document, const String&, const String&, ExceptionState& es) {
  return documentOpen(document, nullptr, es);
}

dom::EventTarget* openDocument(dom::Document& document, const String& url, const String& name, const String& features,
                               ExceptionState& es) {
  if (!document.host()) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "Cannot open a window from a document that is not fully active.");
    return nullptr;
  }
  return g_windowOpen ? g_windowOpen(document, url, name, features, es) : nullptr;
}

void setWindowOpenHook(WindowOpenHook hook) { g_windowOpen = hook; }

void closeDocument(dom::Document& document, ExceptionState& es) { documentClose(document, es); }

dom::Element* currentScript(dom::Document& document) { return document.currentScript(); }

void writeDocument(dom::Document& document, const std::vector<String>& text, ExceptionState& es) {
  documentWrite(document, text, false, nullptr, es);
}

void writelnDocument(dom::Document& document, const std::vector<String>& text, ExceptionState& es) {
  documentWrite(document, text, true, nullptr, es);
}

String designMode(dom::Document& document) { return document.designMode(); }

void setDesignMode(dom::Document& document, const String& value) {
  bool on;
  if (value.equalsIgnoringASCIICase(u"on"))
    on = true;
  else if (value.equalsIgnoringASCIICase(u"off"))
    on = false;
  else
    return;
  if ((document.designMode() == "on") == on) return;
  document.setDesignMode(on ? "on" : "off");
  if (dom::Element* root = document.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void setEditingCommandHandler(EditingCommandHandler* handler) { g_editing = handler; }

bool execCommand(dom::Document& document, const String& command, bool showUI, const String& value, ExceptionState& es) {
  if (!checkHTMLDocument(document, "execCommand", es)) return false;
  // Blink: a nested execCommand (from an event an earlier one fired) does nothing.
  if (!g_editing || g_execCommandDepth > 0 || !isSupportedCommand(command)) return false;
  ++g_execCommandDepth;
  RefPtr<dom::Document> keep(&document);
  bool result = g_editing->execCommand(document, command, showUI, value);
  --g_execCommandDepth;
  return result;
}

bool queryCommandEnabled(dom::Document& document, const String& command, ExceptionState& es) {
  if (!checkHTMLDocument(document, "queryCommandEnabled", es)) return false;
  return g_editing && isSupportedCommand(command) && g_editing->queryCommandEnabled(document, command);
}

bool queryCommandIndeterm(dom::Document& document, const String& command, ExceptionState& es) {
  if (!checkHTMLDocument(document, "queryCommandIndeterm", es)) return false;
  return g_editing && isSupportedCommand(command) && g_editing->queryCommandIndeterm(document, command);
}

bool queryCommandState(dom::Document& document, const String& command, ExceptionState& es) {
  if (!checkHTMLDocument(document, "queryCommandState", es)) return false;
  return g_editing && isSupportedCommand(command) && g_editing->queryCommandState(document, command);
}

bool queryCommandSupported(dom::Document& document, const String& command, ExceptionState& es) {
  if (!checkHTMLDocument(document, "queryCommandSupported", es)) return false;
  return isSupportedCommand(command);
}

String queryCommandValue(dom::Document& document, const String& command, ExceptionState& es) {
  if (!checkHTMLDocument(document, "queryCommandValue", es)) return String::emptyString();
  if (!g_editing || !isSupportedCommand(command)) return String::emptyString();
  return g_editing->queryCommandValue(document, command);
}

}  // namespace web::html

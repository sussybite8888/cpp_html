// Event handler content attributes (HTML §8.1.8.1, docs/design/js.md §7):
// the uncompiled handler, compiled lazily on first use ("getting the current
// value of the event handler") in sloppy mode as
//   (function(){with(this[0])with(this[1])with(this[2])return function onclick(event) {
//   BODY
//   }})
// where this = [document, form owner, element] (Blink's scope chain: element,
// then form owner, then document, then the global), called once; the result
// becomes a JSEventHandler. Window-reflecting body/frameset handlers have no
// element scope (the event target is the Window) and onerror on them takes
// (event, source, lineno, colno, error).
#if CPP_HTML_ENABLE_JS

#include "dom/element.h"
#include "dom/tree_scope.h"
#include "js/callback.h"
#include "js/exceptions.h"
#include "js/realm.h"
#include "js/script/script_internal.h"
#include "js/script/specifier_scanner.h"
#include "js/wrapper.h"
#include "url/url.h"

namespace web::js {

namespace {

// HTML §8.1.8.2: the Window-reflecting body element event handler set and
// the WindowEventHandlers members.
bool isWindowReflectingHandler(const dom::Element& element, const AtomicString& type) {
  if (!element.isHTMLElement() || (element.localName() != "body" && element.localName() != "frameset")) return false;
  static const char* const kTypes[] = {
      "blur",        "error",          "focus",          "load",      "resize",     "scroll",   "afterprint",
      "beforeprint", "beforeunload",   "hashchange",     "languagechange", "message", "messageerror", "offline",
      "online",      "pageswap",       "pagehide",       "pagereveal", "pageshow",  "popstate", "rejectionhandled",
      "storage",     "unhandledrejection", "unload"};
  for (const char* t : kTypes)
    if (type == t) return true;
  return false;
}

// HTML §4.10.17.3 "reset the form owner" for the form-associated elements
// (button fieldset input object output select textarea img): the element
// named by a `form` attribute if it is a form, else the nearest form
// ancestor. A resolver installed with setFormOwnerResolver (the forms
// implementation's own pointer) takes precedence.
dom::Element* formOwnerOf(dom::Element& element) {
  if (FormOwnerResolver resolver = formOwnerResolver()) return resolver(element);
  static const char* const kFormAssociated[] = {"button", "fieldset", "input", "object",
                                                "output", "select",   "textarea", "img"};
  bool associated = false;
  for (const char* name : kFormAssociated)
    if (element.isHTMLElement() && element.localName() == name) associated = true;
  if (!associated) return nullptr;
  const AtomicString& formId = element.getAttribute(AtomicString("form"));
  if (!formId.isNull() && element.localName() != "img") {
    if (!element.isConnected()) return nullptr;
    dom::Element* target = element.treeScope().getElementById(formId);
    return target && target->isHTMLElement() && target->localName() == "form" ? target : nullptr;
  }
  for (dom::Element* e = element.parentElement(); e; e = e->parentElement())
    if (e->isHTMLElement() && e->localName() == "form") return e;
  return nullptr;
}

class LazyEventHandler final : public dom::EventListener {
 public:
  LazyEventHandler(dom::Element& element, const AtomicString& type, const String& body, const url::URL& url, int line)
      : window_(isWindowReflectingHandler(element, type)),
        element_(window_ ? nullptr : &element),
        document_(window_ ? RefPtr<dom::Document>(&element.document()) : nullptr),
        type_(type), body_(body), url_(url), line_(line) {}

  void handleEvent(dom::EventTarget& currentTarget, dom::Event& event) override {
    if (JSEventHandler* handler = compiled()) handler->handleEvent(currentTarget, event);
  }
  bool isAttributeHandler() const override { return true; }
  void traceJS(JSTracer& tracer) const override {
    if (handler_) handler_->traceJS(tracer);
  }

  // HTML §8.1.8.1 "getting the current value of the event handler", step 3.
  JSEventHandler* compiled() {
    if (handler_ || failed_) return handler_.get();
    dom::Document& doc = element_ ? element_->document() : *document_;
    Realm* realm = Realm::forDocument(doc);
    if (!realm || !realm->isAlive() || !doc.scriptingEnabled()) return nullptr;  // step 3.3
    // Compiling is not running script: no Realm::Scope (whose exit would run a
    // microtask checkpoint between compilation and the handler's invocation).
    JSContext* ctx = context(*realm);
    bool onerror = window_ && type_ == "error";
    // Steps 3.7-3.9: the scope objects, outermost first.
    JSValue scopes[3] = {JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED};
    if (element_) {
      scopes[0] = toJS(*realm, &doc);
      if (dom::Element* form = formOwnerOf(*element_)) scopes[1] = toJS(*realm, form);
      scopes[2] = toJS(*realm, element_);
    }
    std::string name = "on" + type_.string().toUtf8();
    std::string source = "(function(){";
    for (int i = 0; i < 3; ++i)
      if (JS_IsObject(scopes[i])) source += "with(this[" + std::to_string(i) + "])";
    // Chrome's function text: "function onclick(event) {\nBODY\n}".
    source += "return function " + name + (onerror ? "(event, source, lineno, colno, error) {\n" : "(event) {\n");
    std::string body = body_.toUtf8();
    source += body + "\n}})";
    std::string filename = url_.isValid() ? url_.serialize() : doc.url().serialize();
    JSValue function = JS_EXCEPTION;
    // The body must parse as a FunctionBody on its own: one that closes the
    // wrapper's braces is a SyntaxError, never code run at compile time.
    if (!isSelfContainedFunctionBody(body)) {
      JS_ThrowSyntaxError(ctx, "Unexpected token in the %s event handler", name.c_str());
    } else {
      JSEvalOptions options{};
      options.version = JS_EVAL_OPTIONS_VERSION;
      options.eval_flags = JS_EVAL_TYPE_GLOBAL;  // sloppy: `with` is allowed
      options.filename = filename.c_str();
      options.line_num = line_ > 1 ? line_ - 1 : 0;  // the prologue line precedes the body's first line
      JSValue outer = JS_Eval2(ctx, source.c_str(), source.size(), &options);
      if (!JS_IsException(outer)) {
        JSValue self = JS_NewArray(ctx);
        for (uint32_t i = 0; i < 3; ++i) JS_SetPropertyUint32(ctx, self, i, JS_DupValue(ctx, scopes[i]));
        function = JS_Call(ctx, outer, self, 0, nullptr);
        JS_FreeValue(ctx, self);
      }
      JS_FreeValue(ctx, outer);
    }
    for (JSValue& v : scopes) JS_FreeValue(ctx, v);
    if (JS_IsException(function)) {
      // Step 3.10: report the error and the handler's value becomes null.
      failed_ = true;
      reportPendingException(ctx);
      return nullptr;
    }
    JSEventHandler::Kind kind = onerror                                  ? JSEventHandler::Kind::OnError
                                : window_ && type_ == "beforeunload" ? JSEventHandler::Kind::OnBeforeUnload
                                                                     : JSEventHandler::Kind::Normal;
    handler_ = JSEventHandler::create(*realm, ctx, function, kind);
    JS_FreeValue(ctx, function);
    if (!handler_) failed_ = true;
    return handler_.get();
  }

 private:
  bool window_;
  dom::Element* element_;            // owns this listener (null for window handlers)
  RefPtr<dom::Document> document_;   // window handlers: the body's document
  AtomicString type_;
  String body_;
  url::URL url_;
  int line_;
  RefPtr<JSEventHandler> handler_;
  bool failed_ = false;
};

}  // namespace

RefPtr<dom::EventListener> createLazyEventHandler(dom::Element& element, const AtomicString& eventType,
                                                  const String& body, const url::URL& sourceURL, int line) {
  return adoptRef(new LazyEventHandler(element, eventType, body, sourceURL, line));
}

JSValue eventHandlerValue(JSContext* ctx, dom::EventListener* listener) {
  if (auto* lazy = dynamic_cast<LazyEventHandler*>(listener)) {
    JSEventHandler* handler = lazy->compiled();
    return handler ? dupSlot(ctx, handler->callable()) : JS_NULL;
  }
  if (auto* callback = dynamic_cast<CallbackBase*>(listener)) return dupSlot(ctx, callback->callable());
  return JS_NULL;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS

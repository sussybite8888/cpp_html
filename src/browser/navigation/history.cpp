// HTML §7.2.5 the History interface. Owner: browser-navigation.
#include "browser/navigation/history.h"

#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/navigation_policy.h"
#include "browser/window.h"
#include "dom/document.h"
#include "js/realm.h"
#include "js/structured_clone.h"

namespace web::browser {

// HTML §7.2.5: "If this's relevant global object's associated Document is not fully active, throw a SecurityError".
Frame* History::fullyActiveFrame(ExceptionState& es) const {
  Frame* frame = window_ ? window_->frame() : nullptr;
  if (frame && !frame->isDetached() && frame->document() == window_->document()) return frame;
  es.throwSecurityError(String("May not use a History object associated with a Document that is not fully active"));
  return nullptr;
}

unsigned History::length(ExceptionState& es) const {
  Frame* frame = fullyActiveFrame(es);
  return frame ? frame->loader().sessionHistory().length() : 0;
}

ScrollRestoration History::scrollRestoration(ExceptionState& es) const {
  Frame* frame = fullyActiveFrame(es);
  SessionHistoryEntry* entry = frame ? frame->loader().currentEntry() : nullptr;
  return entry ? entry->scrollRestoration : ScrollRestoration::Auto;
}

void History::setScrollRestoration(ScrollRestoration restoration, ExceptionState& es) {
  Frame* frame = fullyActiveFrame(es);
  if (!frame) return;
  if (SessionHistoryEntry* entry = frame->loader().currentEntry()) entry->scrollRestoration = restoration;
}

// HTML §7.4.4.1 "restore the history object state": the same object until the entry's serialized state changes.
js::ScriptValue History::state(ExceptionState& es) {
  Frame* frame = fullyActiveFrame(es);
  if (!frame) return js::ScriptValue::null();
  SessionHistoryEntry* entry = frame->loader().currentEntry();
  js::SerializedScriptValue* serialized = entry ? entry->classicState.get() : nullptr;
  if (!serialized) return js::ScriptValue::null();
  if (!stateRead_ || stateOf_ != serialized) {
    js::Realm* realm = frame->realm();
    if (!realm || !realm->isAlive()) return js::ScriptValue::null();
    ExceptionState ignored;
    js::ScriptValue value = js::StructuredSerializer::deserialize(*realm, *serialized, ignored);
    if (ignored.hadException()) value = js::ScriptValue::null();
    state_.set(*this, value);
    stateOf_ = serialized;
    stateHolder_ = serialized;
    stateRead_ = true;
  }
  return state_.get();
}

// HTML §7.2.5 go(delta): 0 reloads, anything else is a traversal; both happen in later tasks.
void History::go(int delta, ExceptionState& es) {
  Frame* frame = fullyActiveFrame(es);
  if (!frame) return;
  if (delta == 0) frame->loader().reload();
  else frame->loader().traverseByDelta(delta);
}

void History::back(ExceptionState& es) {
  if (Frame* frame = fullyActiveFrame(es)) frame->loader().traverseByDelta(-1);
}

void History::forward(ExceptionState& es) {
  if (Frame* frame = fullyActiveFrame(es)) frame->loader().traverseByDelta(1);
}

// HTML §7.2.5 "shared history push/replace state steps".
void History::updateState(const js::ScriptValue& data, const std::optional<String>& value, bool push, const char*, ExceptionState& es) {
  Frame* frame = fullyActiveFrame(es);
  if (!frame) return;
  dom::Document& document = *frame->document();
  // Step 4: StructuredSerializeForStorage; it throws DataCloneError.
  RefPtr<js::SerializedScriptValue> serialized;
  if (js::Realm* realm = frame->realm(); realm && realm->isAlive() && !data.isNull()) {
    serialized = js::StructuredSerializer::serializeForStorage(*realm, data, es);
    if (es.hadException()) return;
  }
  // Steps 5-6: the URL, parsed against the relevant settings object's API base URL.
  url::URL newURL = document.url();
  if (value) {
    newURL = url::URL::parse(value->toWellFormed().view(), &document.baseURL());
    if (!newURL.isValid() || !canRewriteURL(document, newURL)) {
      es.throwSecurityError(String("A history state object with URL '") + (newURL.isValid() ? newURL.toString() : *value) +
                            "' cannot be created in a document with origin '" + String::fromUtf8(document.origin()) + "' and URL '" +
                            document.url().toString() + "'.");
      return;
    }
  }
  frame->loader().updateURLAndHistory(newURL, std::move(serialized), !push);
}

void History::pushState(const js::ScriptValue& data, const String&, const std::optional<String>& url, ExceptionState& es) {
  updateState(data, url, true, "pushState", es);
}

void History::replaceState(const js::ScriptValue& data, const String&, const std::optional<String>& url, ExceptionState& es) {
  updateState(data, url, false, "replaceState", es);
}

}  // namespace web::browser

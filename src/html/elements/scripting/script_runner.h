// ScriptRunner: the script element's processing model (HTML §4.12.1.1),
// the meeting point of the parser driver and <script> (ARCHITECTURE.md
// §3.10). One per Document; it owns the "list of scripts that will execute
// when the document has finished parsing", the "list of scripts that will
// execute in order as soon as possible", the "set of scripts that will
// execute as soon as possible" and the "pending parsing-blocking script".
// Scripts run through dom::ScriptHost.
//
// Owner after wave 0: html-interactive-scripting; html-parser calls it.
// Wave-0 behaviour: inline classic scripts run immediately; external
// classic scripts are fetched with ResourceFetcher::fetchSync and run
// immediately (result ExecutedImmediately); inline import maps are
// registered; module scripts are not run yet.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "base/ref_counted.h"
#include "dom/element.h"

namespace web::url {
class URL;
}

namespace web::html {

struct TextPosition {
  uint32_t line = 1, column = 1;  // 1-based, of the script's first character
};

class PendingScript : public RefCounted<PendingScript> {
 public:
  static RefPtr<PendingScript> create(dom::Element& element) { return adoptRef(new PendingScript(element)); }
  dom::Element& element() const { return *element_; }
  bool isReady() const { return ready_; }  // fetched (or inline) and ready to execute
  // Fires once, as a task, when the script is (or becomes) ready.
  void setReadyCallback(std::function<void()> callback);
  // "The script is ready" (fetch completed or the script was inline).
  void markReady();

 private:
  explicit PendingScript(dom::Element& element) : element_(&element) {}
  void scheduleCallback();
  RefPtr<dom::Element> element_;
  bool ready_ = false;
  std::function<void()> callback_;
};

class ScriptRunner final : public RefCounted<ScriptRunner> {
 public:
  static ScriptRunner& of(dom::Document& document);
  ~ScriptRunner() override;

  enum class PrepareResult : uint8_t { None, ParsingBlocking, Deferred, Async, InOrderAsap, ExecutedImmediately };
  // "Prepare the script element" for an HTML <script>.
  PrepareResult prepareScriptElement(dom::Element& script, bool parserInserted, TextPosition position);
  // The parser waits on this.
  PendingScript* pendingParsingBlockingScript() const { return parsingBlocking_.get(); }
  // After the pending parsing-blocking script is ready and no script-blocking
  // style sheet is pending: executes it and clears it.
  void executePendingParsingBlockingScript();
  // The defer list, at "the end" (HTML §13.2.7 step 3); `done` runs after the
  // last one (immediately when the list is empty).
  void executeScriptsWaitingForParsing(std::function<void()> done);
  // The async set and the in-order-asap list are non-empty (they delay the
  // load event).
  bool hasPendingAsapScripts() const { return !asapScripts_.empty() || !inOrderAsapScripts_.empty(); }

 private:
  explicit ScriptRunner(dom::Document& document) : document_(&document) {}
  void executeClassicScript(dom::Element& script, const String& source, const url::URL& sourceURL, int startLine, bool external,
                            bool mutedErrors);
  void queueErrorEvent(dom::Element& script);

  dom::Document* document_;
  std::vector<RefPtr<dom::Element>> started_;  // "already started" elements
  RefPtr<PendingScript> parsingBlocking_;
  std::vector<RefPtr<PendingScript>> deferred_, inOrderAsapScripts_, asapScripts_;
};

}  // namespace web::html

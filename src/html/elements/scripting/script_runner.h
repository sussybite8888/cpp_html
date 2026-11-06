// ScriptRunner: the script element's processing model (HTML §4.12.1.1),
// the meeting point of the parser driver and <script> (ARCHITECTURE.md
// §3.10). One per Document; it owns the "list of scripts that will execute
// when the document has finished parsing", the "list of scripts that will
// execute in order as soon as possible", the "set of scripts that will
// execute as soon as possible" and the "pending parsing-blocking script".
// Scripts run through dom::ScriptHost (classic scripts with
// runClassicScript, module graphs with fetchModuleGraph and
// evaluateModuleScript, import maps with registerImportMap).
//
// Owner: html-interactive-scripting; html-parser calls it.
//
// Classic external scripts are fetched asynchronously through the
// document's ResourceFetcher (no-cors, or CORS with the crossorigin
// attribute's credentials mode), checked against the Fetch "should response
// to request be blocked due to its MIME type" rule and Subresource Integrity
// (subresource_integrity.h), and decoded with the BOM, the response charset,
// the charset attribute and the document's encoding in that order (HTML
// §8.1.5.2 "fetch a classic script"). speculationrules scripts are parsed
// as nothing and ignored (documented deviation: no prefetching).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "base/ref_counted.h"
#include "dom/element.h"

namespace web::url {
class URL;
}

namespace web::html {

class HTMLScriptElement;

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
  // "Prepare the script element" for an HTML <script>. `parserInserted`
  // is the parser's statement that it created the element (the element's
  // own parser document decides; the argument is kept for the wave-0
  // contract). `position` is the line of the script's first character.
  PrepareResult prepareScriptElement(dom::Element& script, bool parserInserted, TextPosition position);
  // The parser waits on this.
  PendingScript* pendingParsingBlockingScript() const { return parsingBlocking_.get(); }
  // After the pending parsing-blocking script is ready and no script-blocking
  // style sheet is pending: executes it and clears it.
  void executePendingParsingBlockingScript();
  // document.open() replacing the parser (HTML §8.4.1 step 16 with Blink's
  // per-parser pending script): drops the pending parsing-blocking script
  // without executing it.
  void abandonPendingParsingBlockingScript();
  // The defer list, at "the end" (HTML §13.2.7 step 3); `done` runs after the
  // last one (immediately when the list is empty).
  void executeScriptsWaitingForParsing(std::function<void()> done);
  // The async set and the in-order-asap list are non-empty (they delay the
  // load event).
  bool hasPendingAsapScripts() const { return !asapScripts_.empty() || !inOrderAsapScripts_.empty(); }
  // Runs `callback` (once, synchronously after the last one executes, or
  // now) when both asap collections become empty (HTML §13.2.7 step 7).
  void whenAsapScriptsDone(std::function<void()> callback);

  // --- used by HTMLScriptElement and the document glue ---------------------------------------------------------
  // HTML §4.12.1.1 "execute the script element".
  void executeScriptElement(HTMLScriptElement& script);
  // HTML §4.12.1.1 "mark as ready" el given result.
  void markAsReady(HTMLScriptElement& script);
  dom::Document& document() const { return *document_; }
  // Number of scripts prepared by this runner (tests, statistics).
  size_t preparedCount() const { return prepared_; }

 private:
  explicit ScriptRunner(dom::Document& document);
  void startClassicFetch(HTMLScriptElement& el, const url::URL& url, const String& charset);
  void startModuleFetch(HTMLScriptElement& el, const url::URL* url, const String& inlineText, int startLine);
  void runInOrderAsapScripts();
  void runDeferredScripts();
  void notifyAsapDone();
  void blockRendering(HTMLScriptElement& el);
  void unblockRendering(HTMLScriptElement& el);
  void setDelayingLoadEvent(HTMLScriptElement& el, bool delaying);
  void queueErrorEvent(dom::Element& script);
  void eraseFrom(std::vector<RefPtr<HTMLScriptElement>>& list, HTMLScriptElement& el);

  dom::Document* document_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  size_t prepared_ = 0;
  RefPtr<PendingScript> parsingBlocking_;
  std::vector<RefPtr<HTMLScriptElement>> deferred_, inOrderAsapScripts_, asapScripts_;
  std::function<void()> deferredDone_;
  bool runningDeferred_ = false;
  std::vector<std::function<void()>> asapDoneCallbacks_;
};

}  // namespace web::html

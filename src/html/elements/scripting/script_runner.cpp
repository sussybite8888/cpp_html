// HTML §4.12.1.1 script processing. Owner: html-interactive-scripting.
// Wave-0 version (w0-existing): see the header comment for the subset.
#include "html/elements/scripting/script_runner.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/shadow_root.h"
#include "generated/dom/attribute_names.h"
#include "loader/resource_loader.h"

namespace web::html {

using dom::QualifiedName;

// --- PendingScript ------------------------------------------------------------------------

void PendingScript::setReadyCallback(std::function<void()> callback) {
  callback_ = std::move(callback);
  if (ready_) scheduleCallback();
}

void PendingScript::markReady() {
  if (ready_) return;
  ready_ = true;
  scheduleCallback();
}

void PendingScript::scheduleCallback() {
  if (!callback_) return;
  std::function<void()> callback = std::move(callback_);
  callback_ = nullptr;
  dom::Document& doc = element_->document();
  doc.eventLoop().postTask(TaskSource::Networking, std::move(callback), &doc.taskGroup());
}

// --- ScriptRunner -------------------------------------------------------------------------

namespace {
const char kScriptRunnerKey = 0;

enum class ScriptType : uint8_t { None, Classic, Module, ImportMap };

// HTML §4.12.1.1 steps 8-9: the script block's type string and the type.
ScriptType scriptTypeOf(const dom::Element& el) {
  const AtomicString& type = el.getAttribute(QualifiedName::attribute(attr_names::kType));
  const AtomicString& language = el.getAttribute(QualifiedName::attribute(attr_names::kLanguage));
  String typeString;
  if ((!type.isNull() && type.isEmpty()) || (type.isNull() && !language.isNull() && language.isEmpty()) ||
      (type.isNull() && language.isNull()))
    typeString = "text/javascript";
  else if (!type.isNull())
    typeString = type.string().stripWhitespace();
  else
    typeString = "text/" + language.string();
  // "JavaScript MIME type essence match" (MIME Sniffing §4.6).
  static const char* const kJavaScriptTypes[] = {
      "application/ecmascript", "application/javascript", "application/x-ecmascript", "application/x-javascript",
      "text/ecmascript",        "text/javascript",        "text/javascript1.0",       "text/javascript1.1",
      "text/javascript1.2",     "text/javascript1.3",     "text/javascript1.4",       "text/javascript1.5",
      "text/jscript",           "text/livescript",        "text/x-ecmascript",        "text/x-javascript"};
  for (const char* t : kJavaScriptTypes)
    if (typeString.equalsIgnoringASCIICase(String(t).view())) return ScriptType::Classic;
  if (typeString.equalsIgnoringASCIICase(u"module")) return ScriptType::Module;
  if (typeString.equalsIgnoringASCIICase(u"importmap")) return ScriptType::ImportMap;
  return ScriptType::None;
}

// DOM "child text content".
String childTextContent(const dom::Element& el) {
  StringBuilder sb;
  for (dom::Node* c = el.firstChild(); c; c = c->nextSibling())
    if (c->isTextNode()) sb.append(static_cast<const dom::CharacterData*>(c)->data());
  return sb.releaseString();
}
}  // namespace

ScriptRunner& ScriptRunner::of(dom::Document& document) {
  if (RefCountedBase* data = document.supplement(&kScriptRunnerKey)) return static_cast<ScriptRunner&>(*data);
  RefPtr<ScriptRunner> runner = adoptRef(new ScriptRunner(document));
  ScriptRunner& result = *runner;
  document.setSupplement(&kScriptRunnerKey, std::move(runner));
  return result;
}

ScriptRunner::~ScriptRunner() = default;

ScriptRunner::PrepareResult ScriptRunner::prepareScriptElement(dom::Element& el, bool parserInserted, TextPosition position) {
  RefPtr<dom::Element> keep(&el);
  // Step 1: already started.
  if (std::find(started_.begin(), started_.end(), &el) != started_.end()) return PrepareResult::None;
  // Steps 5-7.
  const AtomicString& src = el.getAttribute(QualifiedName::attribute(attr_names::kSrc));
  String sourceText = childTextContent(el);
  if (src.isNull() && sourceText.isEmpty()) return PrepareResult::None;
  if (!el.isConnected()) return PrepareResult::None;
  // Steps 8-9.
  ScriptType type = scriptTypeOf(el);
  if (type == ScriptType::None) return PrepareResult::None;
  // Step 11.
  started_.push_back(&el);
  // Step 15: scripting disabled. Step 16: nomodule classic scripts.
  if (!document_->scriptingEnabled() || !document_->scriptHost()) return PrepareResult::None;
  if (type == ScriptType::Classic && el.hasAttribute(QualifiedName::attribute(attr_names::kNomodule))) return PrepareResult::None;

  dom::ScriptHost& host = *document_->scriptHost();
  if (type == ScriptType::ImportMap) {
    // Step 31: external import maps are an error; inline ones register now.
    if (!src.isNull()) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    host.registerImportMap(*document_, sourceText, document_->baseURL());
    return PrepareResult::ExecutedImmediately;
  }
  if (type == ScriptType::Module) return PrepareResult::None;  // wave 0: owner adds module graphs

  if (!src.isNull()) {
    // Step 31 (src): empty or unparsable URL -> queue an error event.
    String srcValue = src.string();
    if (srcValue.isEmpty()) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    url::URL scriptURL = url::URL::parse(srcValue.view(), &document_->baseURL());
    if (!scriptURL.isValid()) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    loader::ResourceRequest request;
    request.url = scriptURL;
    request.type = loader::ResourceType::Script;
    request.referrer = document_->url();
    request.origin = document_->origin();
    RefPtr<loader::Resource> resource = document_->fetcher().fetchSync(request);
    if (!resource || !resource->isLoaded()) {
      // "Execute the script element" with a null result: fire error.
      el.dispatchSimpleEvent(AtomicString("error"));
      return PrepareResult::ExecutedImmediately;
    }
    const AtomicString& charset = el.getAttribute(QualifiedName::attribute(attr_names::kCharset));
    String source = resource->decodedText(charset.isEmpty() ? document_->characterSet().toUtf8() : charset.string().toUtf8());
    bool muted = !scriptURL.isSameOrigin(document_->url());
    executeClassicScript(el, source, scriptURL, 1, true, muted);
    return PrepareResult::ExecutedImmediately;
  }
  executeClassicScript(el, sourceText, document_->url(), static_cast<int>(position.line), false, false);
  (void)parserInserted;
  return PrepareResult::ExecutedImmediately;
}

// HTML §4.12.1.1 "execute the script element" for classic scripts.
void ScriptRunner::executeClassicScript(dom::Element& el, const String& source, const url::URL& sourceURL, int startLine, bool external,
                                        bool mutedErrors) {
  RefPtr<dom::Element> keep(&el);
  RefPtr<dom::Document> doc(document_);
  // Step 1: moved to another document since preparation.
  if (&el.document() != document_) return;
  dom::ScriptHost* host = doc->scriptHost();
  if (!host) return;
  // Step 5: the ignore-destructive-writes counter for external scripts.
  if (external) doc->incrementIgnoreDestructiveWritesCounter();
  // Step 6 (classic): currentScript is el unless el is in a shadow tree.
  RefPtr<dom::Element> previous = doc->currentScript();
  doc->setCurrentScript(el.containingShadowRoot() ? nullptr : &el);
  host->runClassicScript(*doc, source, sourceURL, startLine, mutedErrors);
  doc->setCurrentScript(previous.get());
  if (external) doc->decrementIgnoreDestructiveWritesCounter();
  // Step 8: external scripts fire load.
  if (external) el.dispatchSimpleEvent(AtomicString("load"));
}

void ScriptRunner::queueErrorEvent(dom::Element& el) {
  RefPtr<dom::Element> target(&el);
  document_->eventLoop().postTask(
      TaskSource::DOMManipulation, [target] { target->dispatchSimpleEvent(AtomicString("error")); }, &document_->taskGroup());
}

void ScriptRunner::executePendingParsingBlockingScript() {
  // HTML §13.2.6.4.4 "an end tag whose tag name is script", substeps for the
  // pending parsing-blocking script.
  RefPtr<PendingScript> script = std::move(parsingBlocking_);
  parsingBlocking_ = nullptr;
  (void)script;  // wave 0 never creates one
}

void ScriptRunner::executeScriptsWaitingForParsing(std::function<void()> done) {
  // Wave 0 never defers a script, so the list is empty.
  deferred_.clear();
  if (done) done();
}

}  // namespace web::html

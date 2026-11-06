// HTML §4.12.1.1 script processing model: "prepare the script element", "mark as ready", "execute the script
// element", the four script collections of a Document, and HTML §8.1.5.2 "fetch a classic script".
#include "html/elements/scripting/script_runner.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/document.h"
#include "dom/shadow_root.h"
#include "encoding/encoding.h"
#include "html/elements/interactive/interactive_names.h"
#include "html/elements/scripting/html_script_element.h"
#include "html/elements/scripting/script_fetch.h"
#include "html/elements/scripting/subresource_integrity.h"
#include "html/parser/html_parser.h"
#include "loader/resource_loader.h"

namespace web::html {

// --- PendingScript ------------------------------------------------------------------------------------------------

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

// --- helpers ------------------------------------------------------------------------------------------------------

namespace {

const char kScriptRunnerKey = 0;

// HTML §4.12.1.1 steps 8-9: the script block's type string and the script's type. "JavaScript MIME type essence
// match" is MIME Sniffing §4.6.
ScriptType scriptTypeOf(const dom::Element& el) {
  const AtomicString& type = el.getAttribute(names::type());
  const AtomicString& language = el.getAttribute(names::language());
  String typeString;
  if ((!type.isNull() && type.isEmpty()) || (type.isNull() && !language.isNull() && language.isEmpty()) ||
      (type.isNull() && language.isNull()))
    typeString = "text/javascript";
  else if (!type.isNull())
    typeString = type.string().stripWhitespace();
  else
    typeString = "text/" + language.string();
  if (loader::isJavaScriptMimeType(typeString.toLowerASCII().toUtf8())) return ScriptType::Classic;
  if (typeString.equalsIgnoringASCIICase(u"module")) return ScriptType::Module;
  if (typeString.equalsIgnoringASCIICase(u"importmap")) return ScriptType::ImportMap;
  if (typeString.equalsIgnoringASCIICase(u"speculationrules")) return ScriptType::SpeculationRules;
  return ScriptType::None;
}

// HTML §2.5.4 CORS settings attribute state: nullopt = No CORS; otherwise the credentials mode.
std::optional<loader::CredentialsMode> corsSetting(const dom::Element& el) {
  const AtomicString& v = el.getAttribute(names::crossorigin());
  if (v.isNull()) return std::nullopt;
  return v.equalsIgnoringASCIICase(u"use-credentials") ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
}

// Referrer Policy §3 attribute state (invalid and missing: the empty policy, i.e. the default).
loader::ReferrerPolicy referrerPolicyOf(const dom::Element& el) {
  static const struct {
    const char16_t* name;
    loader::ReferrerPolicy policy;
  } kPolicies[] = {{u"no-referrer", loader::ReferrerPolicy::NoReferrer},
                   {u"no-referrer-when-downgrade", loader::ReferrerPolicy::NoReferrerWhenDowngrade},
                   {u"same-origin", loader::ReferrerPolicy::SameOrigin},
                   {u"origin", loader::ReferrerPolicy::Origin},
                   {u"strict-origin", loader::ReferrerPolicy::StrictOrigin},
                   {u"origin-when-cross-origin", loader::ReferrerPolicy::OriginWhenCrossOrigin},
                   {u"strict-origin-when-cross-origin", loader::ReferrerPolicy::StrictOriginWhenCrossOrigin},
                   {u"unsafe-url", loader::ReferrerPolicy::UnsafeUrl}};
  const AtomicString& v = el.getAttribute(names::referrerpolicy());
  for (const auto& p : kPolicies)
    if (v.equalsIgnoringASCIICase(p.name)) return p.policy;
  return loader::ReferrerPolicy::Default;
}

// HTML §2.5.9 fetch priority -> the loader's priority for a script (Chrome: high for parser-blocking, low for
// async/defer unless fetchpriority says otherwise).
loader::Priority priorityOf(const HTMLScriptElement& el, bool blocking) {
  String p = el.fetchPriority();
  if (p == "high") return loader::Priority::High;
  if (p == "low") return loader::Priority::Low;
  return blocking ? loader::Priority::High : loader::Priority::Low;
}

// Fetch §4.? "should response to request be blocked due to its MIME type?" for the script destination.
bool blockedByMimeType(const std::string& essence) {
  return essence.rfind("audio/", 0) == 0 || essence.rfind("image/", 0) == 0 || essence.rfind("video/", 0) == 0 ||
         essence == "text/csv";
}

bool okStatus(int status) { return status == 0 || (status >= 200 && status <= 299); }

}  // namespace

// --- ScriptFetch --------------------------------------------------------------------------------------------------

ScriptFetch::ScriptFetch(HTMLScriptElement& element, ScriptRunner& runner, std::shared_ptr<bool> runnerAlive,
                         String fallbackCharset, bool corsMode, std::string integrity)
    : element_(&element), runner_(&runner), runnerAlive_(runnerAlive), fallbackCharset_(std::move(fallbackCharset)),
      cors_(corsMode), integrity_(std::move(integrity)) {}

ScriptFetch::~ScriptFetch() {
  if (resource_) resource_->removeClient(this);
}

void ScriptFetch::start(const loader::ResourceRequest& request) {
  resource_ = element_->document().fetcher().fetch(request, this);
}

void ScriptFetch::loadFinished(loader::Resource& resource) { finish(&resource); }
void ScriptFetch::loadFailed(loader::Resource&, loader::LoadError) { finish(nullptr); }

// HTML §8.1.5.2 "fetch a classic script" processResponseConsumeBody: a network error, a non-ok status, a blocked MIME
// type or an integrity mismatch give null; otherwise the body decoded (BOM, response charset, the charset
// attribute or the document's encoding) is a classic script whose errors are muted for a CORS-cross-origin
// response.
void ScriptFetch::finish(loader::Resource* resource) {
  RefPtr<HTMLScriptElement> el(element_);
  RefPtr<loader::Resource> keep(resource_);
  if (resource_) resource_->removeClient(this);
  resource_ = nullptr;
  ScriptResult result;
  result.kind = ScriptResult::Kind::Null;
  if (resource && okStatus(resource->response().status) && !blockedByMimeType(resource->response().mimeType) &&
      scriptIntegrityMatches(integrity_, resource->dataSpan())) {
    result.kind = ScriptResult::Kind::Classic;
    result.source = resource->decodedText(fallbackCharset_.toUtf8());
    result.url = resource->response().url.isValid() ? resource->response().url : resource->request().url;
    // Fetch §4.1 main fetch step 12: same-origin and data: responses are basic; any other no-cors response is
    // opaque, which mutes the script's errors.
    result.mutedErrors = !cors_ && result.url.scheme() != "data" && !result.url.isSameOrigin(el->document().url());
  }
  std::shared_ptr<bool> alive = runnerAlive_.lock();
  ScriptRunner* runner = alive && *alive ? runner_ : nullptr;
  el->result_ = std::move(result);
  std::unique_ptr<ScriptFetch> self = std::move(el->fetch_);  // destroyed when this function returns
  if (runner) runner->markAsReady(*el);
}

// --- ScriptRunner -------------------------------------------------------------------------------------------------

ScriptRunner& ScriptRunner::of(dom::Document& document) {
  if (RefCountedBase* data = document.supplement(&kScriptRunnerKey)) return static_cast<ScriptRunner&>(*data);
  RefPtr<ScriptRunner> runner = adoptRef(new ScriptRunner(document));
  ScriptRunner& result = *runner;
  document.setSupplement(&kScriptRunnerKey, std::move(runner));
  return result;
}

ScriptRunner::ScriptRunner(dom::Document& document) : document_(&document) {}

ScriptRunner::~ScriptRunner() {
  *alive_ = false;
  // The document is going away: pending fetches stop and the elements forget their steps.
  for (auto* list : {&deferred_, &inOrderAsapScripts_, &asapScripts_})
    for (const RefPtr<HTMLScriptElement>& el : *list) {
      el->fetch_.reset();
      el->steps_ = HTMLScriptElement::Steps::None;
    }
  if (parsingBlocking_ && parsingBlocking_->element().isHTMLElement()) {
    auto& el = static_cast<HTMLScriptElement&>(parsingBlocking_->element());
    el.fetch_.reset();
    el.steps_ = HTMLScriptElement::Steps::None;
  }
}

ScriptRunner::PrepareResult ScriptRunner::prepareScriptElement(dom::Element& element, bool parserInserted, TextPosition position) {
  (void)parserInserted;  // the element's parser document is authoritative
  // SVG scripts are processed by the svg module (HTML §13.2.6.5); other elements are not scripts.
  if (!element.isHTMLElement() || !static_cast<HTMLElement&>(element).isScriptElement()) return PrepareResult::None;
  auto& el = static_cast<HTMLScriptElement&>(element);
  if (&el.document() != document_) return ScriptRunner::of(el.document()).prepareScriptElement(el, parserInserted, position);
  RefPtr<HTMLScriptElement> keep(&el);
  RefPtr<dom::Document> keepDocument(document_);
  // Step 1.
  if (el.alreadyStarted_) return PrepareResult::None;
  // Steps 2-4.
  dom::Document* parserDocument = el.parserDocument_;
  const bool wasParserInserted = el.parserInserted_;
  el.setParserDocument(nullptr);
  if (wasParserInserted && !el.hasAttribute(names::async())) el.forceAsync_ = true;
  // Steps 5-7.
  String sourceText = el.text();
  const bool hasSrc = el.hasAttribute(names::src());
  if (!hasSrc && sourceText.isEmpty()) return PrepareResult::None;
  if (!el.isConnected()) return PrepareResult::None;
  // Steps 8-9.
  ScriptType type = scriptTypeOf(el);
  if (type == ScriptType::None) return PrepareResult::None;
  el.type_ = type;
  // Step 10.
  if (wasParserInserted) {
    el.parserDocument_ = parserDocument;
    el.parserInserted_ = true;
    el.forceAsync_ = false;
  }
  // Steps 11-13.
  el.alreadyStarted_ = true;
  ++prepared_;
  if (wasParserInserted && parserDocument != document_) return PrepareResult::None;
  // Step 14: scripting is disabled for el.
  if (!document_->scriptingEnabled() || !document_->scriptHost()) return PrepareResult::None;
  // Step 15. (Step 16, Content Security Policy for inline scripts, is not enforced: ARCHITECTURE.md §19.)
  if (type == ScriptType::Classic && el.hasAttribute(names::nomodule())) return PrepareResult::None;
  // Step 17: the legacy event/for attributes.
  if (type == ScriptType::Classic && el.hasAttribute(names::event()) && el.hasAttribute(names::forAttr())) {
    String forValue = el.getAttribute(names::forAttr()).string().stripWhitespace();
    String eventValue = el.getAttribute(names::event()).string().stripWhitespace();
    if (!forValue.equalsIgnoringASCIICase(u"window")) return PrepareResult::None;
    if (!eventValue.equalsIgnoringASCIICase(u"onload") && !eventValue.equalsIgnoringASCIICase(u"onload()"))
      return PrepareResult::None;
  }
  // Step 18: the encoding (a valid charset attribute, else the document's).
  String charset = document_->characterSet();
  if (const AtomicString& label = el.getAttribute(names::charset()); !label.isNull())
    if (auto enc = encoding::encodingForLabel(label.view())) charset = encoding::encodingName(*enc);
  // Steps 19-27: the fetch options.
  std::optional<loader::CredentialsMode> cors = corsSetting(el);
  dom::ModuleFetchOptions moduleOptions;
  moduleOptions.credentials = cors.value_or(loader::CredentialsMode::SameOrigin);
  moduleOptions.integrity = el.getAttribute(names::integrity()).string();
  moduleOptions.nonce = el.getAttribute(names::nonce()).string();
  moduleOptions.referrerPolicy = referrerPolicyOf(el);
  moduleOptions.parserInserted = el.parserInserted_;
  dom::ScriptHost& host = *document_->scriptHost();

  if (hasSrc) {
    // Step 28.
    if (type == ScriptType::ImportMap || type == ScriptType::SpeculationRules) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    String src = el.getAttribute(names::src()).string();
    if (src.isEmpty()) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    el.fromExternalFile_ = true;
    url::URL url = url::URL::parse(src.view(), &document_->baseURL());
    if (!url.isValid()) {
      queueErrorEvent(el);
      return PrepareResult::None;
    }
    if (el.isPotentiallyRenderBlocking()) blockRendering(el);
    setDelayingLoadEvent(el, true);
    if (type == ScriptType::Classic)
      startClassicFetch(el, url, charset);
    else
      startModuleFetch(el, &url, String(), 1);
  } else {
    // Step 29.
    switch (type) {
      case ScriptType::Classic:
        el.result_.kind = ScriptResult::Kind::Classic;
        el.result_.source = sourceText;
        el.result_.url = document_->url();
        el.result_.startLine = static_cast<int>(position.line);
        el.result_.mutedErrors = false;
        break;
      case ScriptType::Module:
        setDelayingLoadEvent(el, true);
        if (el.isPotentiallyRenderBlocking()) blockRendering(el);
        startModuleFetch(el, nullptr, sourceText, static_cast<int>(position.line));
        break;
      case ScriptType::ImportMap:
        el.result_.kind = ScriptResult::Kind::ImportMap;
        el.result_.source = sourceText;
        el.result_.url = document_->baseURL();
        break;
      default:  // speculationrules: parsed as nothing (no prefetching)
        el.result_.kind = ScriptResult::Kind::SpeculationRules;
        el.result_.source = sourceText;
        break;
    }
  }

  // Step 30: external classic scripts and module scripts wait in a collection.
  if ((type == ScriptType::Classic && hasSrc) || type == ScriptType::Module) {
    if (el.hasAttribute(names::async()) || el.forceAsync_) {
      asapScripts_.push_back(&el);
      el.steps_ = HTMLScriptElement::Steps::Asap;
      if (el.result_.kind != ScriptResult::Kind::Uninitialized) markAsReady(el);
      return PrepareResult::Async;
    }
    if (!el.parserInserted_) {
      inOrderAsapScripts_.push_back(&el);
      el.steps_ = HTMLScriptElement::Steps::InOrder;
      return PrepareResult::InOrderAsap;
    }
    if (el.hasAttribute(names::defer()) || type == ScriptType::Module) {
      deferred_.push_back(&el);
      el.steps_ = HTMLScriptElement::Steps::Deferred;
      return PrepareResult::Deferred;
    }
    el.pending_ = PendingScript::create(el);
    parsingBlocking_ = el.pending_;
    el.steps_ = HTMLScriptElement::Steps::ParsingBlocking;
    return PrepareResult::ParsingBlocking;
  }
  // Step 31: inline classic scripts, import maps and speculation rules.
  if (type == ScriptType::Classic && el.parserInserted_ && document_->scriptBlockingStyleSheetCount() > 0) {
    HTMLDocumentParser* parser = activeParser(*document_);
    if (!parser || parser->scriptNestingLevel() <= 1) {
      el.readyToBeParserExecuted_ = true;
      el.pending_ = PendingScript::create(el);
      el.pending_->markReady();
      parsingBlocking_ = el.pending_;
      return PrepareResult::ParsingBlocking;
    }
  }
  (void)host;
  executeScriptElement(el);
  return PrepareResult::ExecutedImmediately;
}

void ScriptRunner::startClassicFetch(HTMLScriptElement& el, const url::URL& url, const String& charset) {
  // HTML §8.1.5.2 "fetch a classic script": a "script" request, mode from the CORS setting (no-cors without one),
  // credentials from it (include for no-cors), the parser metadata, referrer policy, priority and integrity.
  std::optional<loader::CredentialsMode> cors = corsSetting(el);
  loader::ResourceRequest request;
  request.url = url;
  request.type = loader::ResourceType::Script;
  request.mode = cors ? loader::RequestMode::Cors : loader::RequestMode::NoCors;
  request.credentials = cors.value_or(loader::CredentialsMode::Include);
  request.referrerPolicy = referrerPolicyOf(el);
  request.referrer = document_->url();
  request.origin = document_->origin();
  const bool blocking = el.parserInserted_ && !el.hasAttribute(names::async()) && !el.hasAttribute(names::defer());
  request.priority = priorityOf(el, blocking);
  std::string integrity = el.getAttribute(names::integrity()).string().toUtf8();
  request.integrity = integrity;
  el.fetch_ = std::make_unique<ScriptFetch>(el, *this, alive_, charset, cors.has_value(), std::move(integrity));
  el.fetch_->start(request);
}

void ScriptRunner::startModuleFetch(HTMLScriptElement& el, const url::URL* url, const String& inlineText, int startLine) {
  // HTML §8.1.5.3 "fetch an external module script graph" / "fetch an inline module script graph" through the
  // script host; the result arrives in a task (the inline case's "queue an element task on the networking task
  // source" is the host's task).
  dom::ModuleSource source;
  if (url) source.url = *url;
  source.inlineText = inlineText;
  source.startLine = startLine;
  source.baseURL = document_->baseURL();
  dom::ModuleFetchOptions options;
  std::optional<loader::CredentialsMode> cors = corsSetting(el);
  options.credentials = cors.value_or(loader::CredentialsMode::SameOrigin);
  options.integrity = el.getAttribute(names::integrity()).string();
  options.nonce = el.getAttribute(names::nonce()).string();
  options.referrerPolicy = referrerPolicyOf(el);
  options.parserInserted = el.parserInserted_;
  RefPtr<HTMLScriptElement> target(&el);
  std::weak_ptr<bool> alive = alive_;
  ScriptRunner* runner = this;
  document_->scriptHost()->fetchModuleGraph(*document_, source, options, [target, alive, runner](RefPtr<dom::ModuleScript> module) {
    auto life = alive.lock();
    if (!life || !*life || target->steps_ == HTMLScriptElement::Steps::None) return;
    target->result_.kind = module ? ScriptResult::Kind::Module : ScriptResult::Kind::Null;
    target->result_.module = std::move(module);
    runner->markAsReady(*target);
  });
}

// HTML §4.12.1.1 "mark as ready": record the result (done by the caller), run the steps to run when the result is
// ready, then stop delaying the load event.
void ScriptRunner::markAsReady(HTMLScriptElement& el) {
  RefPtr<HTMLScriptElement> keep(&el);
  RefPtr<dom::Document> keepDocument(document_);
  HTMLScriptElement::Steps steps = el.steps_;
  switch (steps) {
    case HTMLScriptElement::Steps::Asap:
      // Step 30.2.3: execute the script element, then remove it from the set.
      el.steps_ = HTMLScriptElement::Steps::None;
      executeScriptElement(el);
      eraseFrom(asapScripts_, el);
      notifyAsapDone();
      break;
    case HTMLScriptElement::Steps::InOrder:
      el.steps_ = HTMLScriptElement::Steps::None;
      runInOrderAsapScripts();
      break;
    case HTMLScriptElement::Steps::Deferred:
      el.steps_ = HTMLScriptElement::Steps::None;
      el.readyToBeParserExecuted_ = true;
      if (runningDeferred_ && !deferred_.empty() && deferred_.front() == &el) runDeferredScripts();
      break;
    case HTMLScriptElement::Steps::ParsingBlocking:
      el.steps_ = HTMLScriptElement::Steps::None;
      el.readyToBeParserExecuted_ = true;
      if (el.pending_) el.pending_->markReady();
      break;
    case HTMLScriptElement::Steps::None:
      break;
  }
  setDelayingLoadEvent(el, false);
}

// Step 30.3.3: "If scripts[0] is not el, then abort these steps. While scripts is not empty, and scripts[0]'s result
// is not uninitialized: execute the script element scripts[0], remove scripts[0]."
void ScriptRunner::runInOrderAsapScripts() {
  while (!inOrderAsapScripts_.empty() && inOrderAsapScripts_.front()->result_.kind != ScriptResult::Kind::Uninitialized &&
         inOrderAsapScripts_.front()->steps_ == HTMLScriptElement::Steps::None) {
    RefPtr<HTMLScriptElement> first = inOrderAsapScripts_.front();
    executeScriptElement(*first);
    eraseFrom(inOrderAsapScripts_, *first);
  }
  notifyAsapDone();
}

// HTML §4.12.1.1 "execute the script element".
void ScriptRunner::executeScriptElement(HTMLScriptElement& el) {
  RefPtr<HTMLScriptElement> keep(&el);
  RefPtr<dom::Document> doc(document_);
  ScriptResult result = el.result_;
  // Step 1-2: the element moved to another document since preparation.
  if (&el.document() != document_) return;
  // Step 3.
  unblockRendering(el);
  // Step 4.
  if (result.kind == ScriptResult::Kind::Null || result.kind == ScriptResult::Kind::Uninitialized) {
    el.dispatchSimpleEvent(names::errorEvent());
    return;
  }
  dom::ScriptHost* host = doc->scriptHost();
  if (!host) return;
  // Step 5.
  const bool counted = el.fromExternalFile_ || el.type_ == ScriptType::Module;
  if (counted) doc->incrementIgnoreDestructiveWritesCounter();
  // Step 6.
  switch (result.kind) {
    case ScriptResult::Kind::Classic: {
      RefPtr<dom::Element> old = doc->currentScript();
      doc->setCurrentScript(el.containingShadowRoot() ? nullptr : &el);
      host->runClassicScript(*doc, result.source, result.url, result.startLine, result.mutedErrors);
      doc->setCurrentScript(old.get());
      break;
    }
    case ScriptResult::Kind::Module: {
      RefPtr<dom::Element> old = doc->currentScript();  // asserted null by the spec; restored for robustness
      doc->setCurrentScript(nullptr);
      if (result.module) host->evaluateModuleScript(*doc, *result.module);
      doc->setCurrentScript(old.get());
      break;
    }
    case ScriptResult::Kind::ImportMap:
      host->registerImportMap(*doc, result.source, result.url);
      break;
    default:  // speculation rules: nothing to register
      break;
  }
  // Step 7.
  if (counted) doc->decrementIgnoreDestructiveWritesCounter();
  // Step 8.
  if (el.fromExternalFile_ || el.type_ == ScriptType::Module) el.dispatchSimpleEvent(names::loadEvent());
}

void ScriptRunner::executePendingParsingBlockingScript() {
  // HTML §13.2.6.4.4 "an end tag whose tag name is script", steps for the pending parsing-blocking script: let the
  // script be it, set it to null, ..., execute the script element.
  RefPtr<PendingScript> script = std::move(parsingBlocking_);
  parsingBlocking_ = nullptr;
  if (!script || !script->element().isHTMLElement()) return;
  auto& el = static_cast<HTMLScriptElement&>(script->element());
  if (el.pending_ == script) el.pending_ = nullptr;
  executeScriptElement(el);
}

void ScriptRunner::abandonPendingParsingBlockingScript() {
  RefPtr<PendingScript> script = std::move(parsingBlocking_);
  parsingBlocking_ = nullptr;
  if (!script) return;
  auto& el = static_cast<HTMLScriptElement&>(script->element());
  el.fetch_.reset();
  el.steps_ = HTMLScriptElement::Steps::None;
  el.pending_ = nullptr;
  unblockRendering(el);
  setDelayingLoadEvent(el, false);
}

// HTML §13.2.7 "the end" step 5: "While the list of scripts that will execute when the document has finished parsing
// is not empty: spin the event loop until the first script in the list has its ready to be parser-executed set to
// true and the parser's Document has no style sheet that is blocking scripts; execute the first script; remove it."
void ScriptRunner::executeScriptsWaitingForParsing(std::function<void()> done) {
  deferredDone_ = std::move(done);
  runningDeferred_ = true;
  runDeferredScripts();
}

void ScriptRunner::runDeferredScripts() {
  RefPtr<dom::Document> keepDocument(document_);
  std::weak_ptr<bool> alive = alive_;
  while (runningDeferred_ && !deferred_.empty()) {
    RefPtr<HTMLScriptElement> first = deferred_.front();
    if (!first->readyToBeParserExecuted_) return;  // markAsReady resumes
    if (document_->scriptBlockingStyleSheetCount() > 0) {
      document_->whenScriptBlockingStyleSheetsLoaded([this, alive] {
        if (alive.expired()) return;
        document_->eventLoop().postTask(
            TaskSource::Networking,
            [this, alive] {
              if (!alive.expired()) runDeferredScripts();
            },
            &document_->taskGroup());
      });
      return;
    }
    deferred_.erase(deferred_.begin());
    executeScriptElement(*first);
    if (alive.expired()) return;
  }
  if (!runningDeferred_) return;
  runningDeferred_ = false;
  std::function<void()> done = std::move(deferredDone_);
  deferredDone_ = nullptr;
  if (done) done();
}

void ScriptRunner::whenAsapScriptsDone(std::function<void()> callback) {
  if (!callback) return;
  if (!hasPendingAsapScripts()) return callback();
  asapDoneCallbacks_.push_back(std::move(callback));
}

void ScriptRunner::notifyAsapDone() {
  if (hasPendingAsapScripts() || asapDoneCallbacks_.empty()) return;
  std::vector<std::function<void()>> callbacks = std::move(asapDoneCallbacks_);
  asapDoneCallbacks_.clear();
  for (auto& cb : callbacks) cb();
}

// HTML §2.5.8 "block rendering" on el: only while the document allows adding render-blocking elements (an HTML
// document whose body element is null).
void ScriptRunner::blockRendering(HTMLScriptElement& el) {
  if (el.renderBlocking_ || !document_->isHTMLDocument() || document_->body()) return;
  el.renderBlocking_ = true;
  document_->addRenderBlockingResource();
}

void ScriptRunner::unblockRendering(HTMLScriptElement& el) {
  if (!el.renderBlocking_) return;
  el.renderBlocking_ = false;
  el.document().removeRenderBlockingResource();
}

// "While el's delaying the load event is true, the element delays the load event of its preparation-time document."
void ScriptRunner::setDelayingLoadEvent(HTMLScriptElement& el, bool delaying) {
  if (el.delayingLoadEvent_ == delaying) return;
  el.delayingLoadEvent_ = delaying;
  if (delaying)
    document_->incrementLoadEventDelayCount();
  else
    document_->decrementLoadEventDelayCount();
}

void ScriptRunner::queueErrorEvent(dom::Element& el) {
  // "Queue an element task on the DOM manipulation task source given el to fire an event named error at el."
  RefPtr<dom::Element> target(&el);
  document_->eventLoop().postTask(
      TaskSource::DOMManipulation, [target] { target->dispatchSimpleEvent(names::errorEvent()); }, &document_->taskGroup());
}

void ScriptRunner::eraseFrom(std::vector<RefPtr<HTMLScriptElement>>& list, HTMLScriptElement& el) {
  auto it = std::find_if(list.begin(), list.end(), [&](const RefPtr<HTMLScriptElement>& p) { return p.get() == &el; });
  if (it != list.end()) list.erase(it);
}

}  // namespace web::html

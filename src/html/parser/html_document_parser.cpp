// HTMLDocumentParser (HTML §13.2), fragment parsing (§13.4) and dynamic
// markup insertion (§8.4).
#include <algorithm>

#include "base/time.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/elements/scripting/script_runner.h"
#include "html/parser/html_parser.h"
#include "html/parser/parser_hooks.h"
#include "html/parser/template_content.h"

namespace web::html {

namespace {

// Bytes kept for "change the encoding" while the confidence is tentative;
// beyond this a late <meta> is ignored (confidence becomes certain).
constexpr size_t kMaxBufferedBytes = 4u << 20;

// Blink's kCMaxWriteRecursionDepth (document.cc): document.write() nested
// deeper than this does nothing until the outermost call returns.
constexpr int kMaxWriteRecursionDepth = 21;

// Per-document parser state (a Document supplement): the active parser, the
// owner of script-created parsers, "active parser was aborted" (§8.4) and the
// write recursion guard. Parsers point at it without a reference (it owns
// the script-created ones) and check documentAlive before using it.
struct DocumentParserState final : RefCountedBase {
  ~DocumentParserState() override {
    *documentAlive = false;
    scriptCreated.reset();
    retired.clear();
  }
  std::shared_ptr<bool> documentAlive = std::make_shared<bool>(true);
  HTMLDocumentParser* active = nullptr;
  std::unique_ptr<HTMLDocumentParser> scriptCreated;
  std::vector<std::unique_ptr<HTMLDocumentParser>> retired;
  bool activeParserWasAborted = false;
  // The pending parsing-blocking script of a parser that document.open()
  // detached: ScriptRunner keeps one per document, Blink one per parser, so
  // the parsers that follow ignore it.
  RefPtr<PendingScript> abandonedScript;
  int writeRecursionDepth = 0;
  bool writeRecursionTooDeep = false;
};

const char kParserStateKey = 0;

DocumentParserState& parserState(dom::Document& document) {
  if (RefCountedBase* data = document.supplement(&kParserStateKey)) return static_cast<DocumentParserState&>(*data);
  RefPtr<DocumentParserState> state = adoptRef(new DocumentParserState());
  DocumentParserState& result = *state;
  document.setSupplement(&kParserStateKey, std::move(state));
  return result;
}

// HTML §13.2.7 steps 7-8: the load event waits while the async and in-order
// sets have scripts. ScriptRunner offers no completion callback, so the
// document polls it from a 1 ms timer of its own task group.
void pollAsapScripts(dom::Document* document) {
  document->eventLoop().postDelayedTask(
      TaskSource::Networking, 0.001,
      [document] {
        if (ScriptRunner::of(*document).hasPendingAsapScripts())
          pollAsapScripts(document);
        else
          document->decrementLoadEventDelayCount();
      },
      &document->taskGroup());
}

}  // namespace

struct HTMLDocumentParser::Impl final : TreeBuilderClient {
  Impl(HTMLDocumentParser& owner, dom::Document& document, const Options& opts);

  HTMLDocumentParser& self;
  dom::Document& doc;
  Options options;
  TreeBuilderOptions builderOptions;
  DocumentParserState* state = nullptr;  // valid while *documentAlive
  std::shared_ptr<bool> documentAlive;
  InputStream input;
  std::unique_ptr<Tokenizer> tokenizer;
  std::unique_ptr<TreeBuilder> builder;

  // Encoding (§13.2.3).
  std::unique_ptr<encoding::TextDecoder> decoder;
  encoding::EncodingId encoding = encoding::EncodingId::Utf8;
  SniffedEncoding::Confidence confidence = SniffedEncoding::Confidence::Tentative;
  bool decided = false;
  Bytes raw;  // bytes received while the confidence is tentative
  bool keepRaw = true;
  bool restartRequested = false;
  encoding::EncodingId restartEncoding = encoding::EncodingId::Utf8;

  // Parser state.
  bool inputFinished = false;  // finish() / explicit EOF
  bool ended = false;          // "the end" has run
  bool aborted = false;
  int scriptNesting = 0;  // the script nesting level
  bool pauseFlag = false;  // the parser pause flag
  bool blocked = false;    // waiting for the pending parsing-blocking script
  bool continuationScheduled = false;
  int pumping = 0;
  int writeDepth = 0;
  bool scriptsMayHaveRun = false;
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);

  void createStages();
  bool decideEncoding(bool final);
  void setEncoding(encoding::EncodingId id, SniffedEncoding::Confidence c);
  void decodeAndAppend(ByteSpan bytes, bool stream);
  void bufferRaw(ByteSpan bytes);
  void pumpFromInput();
  void runTokenizer(bool nested);
  void runScript();
  void runParsingBlockingScripts();
  void resumeAfterBlock();
  void scheduleContinuation();
  void theEnd();
  void abort();
  void detach();
  void writeInput(StringView text);
  // The document's pending parsing-blocking script unless a detached parser
  // left it behind.
  PendingScript* pendingScript() const {
    PendingScript* p = ScriptRunner::of(doc).pendingParsingBlockingScript();
    return p && p == state->abandonedScript.get() ? nullptr : p;
  }
  void performRestart();
  bool sameInterpretation(encoding::EncodingId from, encoding::EncodingId to) const;

  // TreeBuilderClient
  void encodingDeclared(encoding::EncodingId id) override;
  void microtaskCheckpointIfIdle() override;
};

HTMLDocumentParser::Impl::Impl(HTMLDocumentParser& owner, dom::Document& document, const Options& opts)
    : self(owner), doc(document), options(opts) {
  state = &parserState(document);
  documentAlive = state->documentAlive;
  bool executes = options.scriptingEnabled && document.scriptingEnabled();
  builderOptions.scriptingEnabled = options.scriptingFlag ? *options.scriptingFlag : executes;
  builderOptions.executeScripts = executes;
  builderOptions.allowDeclarativeShadowRoots = options.allowDeclarativeShadowRoots;
  builderOptions.isSrcdoc = options.isSrcdoc;
  builderOptions.reportErrors = options.reportErrors;
  builderOptions.client = this;
  if (options.scriptCreated) {
    decided = true;
    confidence = SniffedEncoding::Confidence::Irrelevant;
    keepRaw = false;
  }
  createStages();
}

void HTMLDocumentParser::Impl::createStages() {
  tokenizer = std::make_unique<Tokenizer>(input);
  builder = std::make_unique<TreeBuilder>(doc, *tokenizer, builderOptions);
}

HTMLDocumentParser::HTMLDocumentParser(dom::Document& document, const Options& options) : document_(&document) {
  registerHTMLElements();
  ensureTemplateElementClass();
  impl_ = std::make_unique<Impl>(*this, document, options);
  document.setParsing(true);
  document.setParserPointer(this);
  impl_->state->active = this;
}

HTMLDocumentParser::~HTMLDocumentParser() {
  *impl_->alive = false;
  if (!*impl_->documentAlive) return;
  if (impl_->state->active == this) impl_->state->active = nullptr;
  if (document_->parserPointer() == this) document_->setParserPointer(nullptr);
}

// --- encoding (§13.2.3.2-§13.2.3.4) ------------------------------------------------------------

void HTMLDocumentParser::Impl::setEncoding(encoding::EncodingId id, SniffedEncoding::Confidence c) {
  encoding = id;
  confidence = c;
  decoder = std::make_unique<encoding::TextDecoder>(id, encoding::TextDecoder::ErrorMode::Replacement, false);
  doc.setCharacterSet(String(encoding::encodingName(id)));
}

// "Determining the character encoding". Waits (returns false) until enough
// bytes arrived: 3 for a BOM, 1024 for the prescan, 4096 for the UTF-8
// heuristic, or the end of the input.
bool HTMLDocumentParser::Impl::decideEncoding(bool final) {
  if (raw.size() < 3 && !final) return false;
  size_t bomLength = 0;
  if (auto bom = encoding::sniffBOM(raw, &bomLength)) {
    setEncoding(*bom, SniffedEncoding::Confidence::Certain);
  } else if (options.transportEncoding) {
    setEncoding(*options.transportEncoding, SniffedEncoding::Confidence::Certain);
  } else {
    if (raw.size() < 1024 && !final) return false;
    if (auto meta = prescanForEncoding(raw)) {
      setEncoding(*meta, SniffedEncoding::Confidence::Tentative);
    } else if (options.parentEncoding) {
      setEncoding(*options.parentEncoding, SniffedEncoding::Confidence::Tentative);
    } else {
      if (raw.size() < 4096 && !final) return false;
      bool utf8 = looksLikeUTF8(ByteSpan(raw).subspan(0, std::min<size_t>(raw.size(), 4096)));
      setEncoding(utf8 ? encoding::EncodingId::Utf8 : encoding::EncodingId::Windows1252, SniffedEncoding::Confidence::Tentative);
    }
  }
  decided = true;
  if (confidence != SniffedEncoding::Confidence::Tentative) keepRaw = false;
  return true;
}

void HTMLDocumentParser::Impl::decodeAndAppend(ByteSpan bytes, bool stream) {
  if (!decoder) return;
  StringBuilder sb;
  decoder->decode(bytes, sb, stream);
  if (!sb.isEmpty()) input.append(sb.view());
}

void HTMLDocumentParser::Impl::bufferRaw(ByteSpan bytes) {
  if (!keepRaw) return;
  if (raw.size() + bytes.size() > kMaxBufferedBytes) {
    keepRaw = false;
    raw.clear();
    raw.shrink_to_fit();
    if (confidence == SniffedEncoding::Confidence::Tentative) confidence = SniffedEncoding::Confidence::Certain;
    return;
  }
  raw.insert(raw.end(), bytes.begin(), bytes.end());
}

bool HTMLDocumentParser::Impl::sameInterpretation(encoding::EncodingId from, encoding::EncodingId to) const {
  encoding::TextDecoder a(from), b(to);
  StringBuilder sa, sb;
  a.decode(raw, sa, true);
  b.decode(raw, sb, true);
  return sa.view() == sb.view();
}

// §13.2.3.4 "change the encoding".
void HTMLDocumentParser::Impl::encodingDeclared(encoding::EncodingId id) {
  if (confidence != SniffedEncoding::Confidence::Tentative || restartRequested) return;
  using encoding::EncodingId;
  if (encoding == EncodingId::Utf16be || encoding == EncodingId::Utf16le) {  // step 1
    confidence = SniffedEncoding::Confidence::Certain;
    return;
  }
  if (id == EncodingId::Utf16be || id == EncodingId::Utf16le) id = EncodingId::Utf8;  // step 2
  if (id == EncodingId::XUserDefined) id = EncodingId::Windows1252;                   // step 3
  if (id == encoding) {                                                                // step 4
    confidence = SniffedEncoding::Confidence::Certain;
    keepRaw = false;
    raw.clear();
    return;
  }
  if (keepRaw && sameInterpretation(encoding, id)) {  // step 5: change the converter on the fly
    std::unique_ptr<encoding::TextDecoder> next = std::make_unique<encoding::TextDecoder>(id, encoding::TextDecoder::ErrorMode::Replacement, false);
    StringBuilder discard;
    next->decode(raw, discard, !inputFinished);
    decoder = std::move(next);
    encoding = id;
    confidence = SniffedEncoding::Confidence::Certain;
    doc.setCharacterSet(String(encoding::encodingName(id)));
    keepRaw = false;
    raw.clear();
    return;
  }
  // Step 6 restarts the navigation with the new encoding, reparsing from
  // memory. The document is reparsed in place when nothing observable
  // happened yet (no script ran); otherwise the new encoding is ignored, as
  // the standard allows when the bytes cannot be refetched.
  if (keepRaw && !scriptsMayHaveRun) {
    restartRequested = true;
    restartEncoding = id;
    return;
  }
  confidence = SniffedEncoding::Confidence::Certain;
}

void HTMLDocumentParser::Impl::performRestart() {
  restartRequested = false;
  builder.reset();
  tokenizer.reset();
  input = InputStream();
  doc.replaceAllChildren(nullptr);
  doc.setMode(dom::DocumentMode::NoQuirks);
  setEncoding(restartEncoding, SniffedEncoding::Confidence::Certain);
  createStages();
  Bytes bytes = std::move(raw);
  raw.clear();
  keepRaw = false;
  decodeAndAppend(bytes, !inputFinished);
  if (inputFinished) input.markEndOfFile();
}

void HTMLDocumentParser::Impl::microtaskCheckpointIfIdle() {
  // "If the JavaScript execution context stack is empty": no script runs
  // below the parser (not nested in a script or a document.write call).
  if (scriptNesting == 0 && writeDepth == 0 && builderOptions.executeScripts) doc.eventLoop().performMicrotaskCheckpoint();
}

// --- input -------------------------------------------------------------------------------------

void HTMLDocumentParser::appendBytes(ByteSpan bytes) {
  Impl& s = *impl_;
  if (s.aborted || s.ended || s.inputFinished || s.options.scriptCreated) return;
  if (!s.decided) {
    s.raw.insert(s.raw.end(), bytes.begin(), bytes.end());
    if (!s.decideEncoding(false)) return;
    Bytes pending = s.keepRaw ? s.raw : std::move(s.raw);
    if (!s.keepRaw) s.raw.clear();
    s.decodeAndAppend(pending, true);
  } else {
    s.bufferRaw(bytes);
    s.decodeAndAppend(bytes, true);
  }
  s.pumpFromInput();
}

void HTMLDocumentParser::append(StringView text) {
  Impl& s = *impl_;
  if (s.aborted || s.ended || s.inputFinished) return;
  if (!s.decided) {
    // Pre-decoded input: the encoding is irrelevant.
    s.decided = true;
    s.confidence = SniffedEncoding::Confidence::Irrelevant;
    s.keepRaw = false;
  }
  s.input.append(text);
  s.pumpFromInput();
}

bool HTMLDocumentParser::insert(StringView text) {
  Impl& s = *impl_;
  if (!hasInsertionPoint()) return false;
  s.writeInput(text);
  return true;
}

void HTMLDocumentParser::finish() {
  Impl& s = *impl_;
  if (s.aborted || s.ended || s.inputFinished) return;
  if (!s.decided) {
    s.decideEncoding(true);
    Bytes pending = std::move(s.raw);
    if (s.keepRaw) s.raw = pending;
    s.decodeAndAppend(pending, false);
  } else if (s.decoder) {
    s.decodeAndAppend(ByteSpan(), false);
  }
  s.inputFinished = true;
  s.input.markEndOfFile();
  s.pumpFromInput();
}

bool HTMLDocumentParser::isFinished() const { return impl_->ended || impl_->aborted; }
bool HTMLDocumentParser::isPaused() const { return impl_->blocked || impl_->pauseFlag; }
void HTMLDocumentParser::pump() { impl_->pumpFromInput(); }
void HTMLDocumentParser::stop() { impl_->abort(); }
bool HTMLDocumentParser::hasInsertionPoint() const {
  const Impl& s = *impl_;
  if (s.aborted || s.ended) return false;
  return s.input.hasInsertionPoint() || (s.options.scriptCreated && !s.input.endOfFileMarked());
}
int HTMLDocumentParser::scriptNestingLevel() const { return impl_->scriptNesting; }
encoding::EncodingId HTMLDocumentParser::encoding() const { return impl_->encoding; }
bool HTMLDocumentParser::isScriptCreated() const { return impl_->options.scriptCreated; }
size_t HTMLDocumentParser::errorCount() const { return impl_->tokenizer->errorCount() + impl_->builder->errorCount(); }

// --- the tokenizer loop ----------------------------------------------------------------------------

void HTMLDocumentParser::Impl::pumpFromInput() {
  if (aborted || ended || blocked || pumping > 0) return;
  runTokenizer(false);
}

void HTMLDocumentParser::Impl::scheduleContinuation() {
  if (continuationScheduled) return;
  continuationScheduled = true;
  std::weak_ptr<bool> weak = alive;
  doc.eventLoop().postTask(
      TaskSource::Networking,
      [this, weak] {
        if (weak.expired()) return;
        continuationScheduled = false;
        pumpFromInput();
      },
      &doc.taskGroup());
}

// Runs the tokenizer and tree builder until the input up to the insertion
// point is consumed, a script blocks the parser, the end is reached or (for
// the outermost invocation of a document with a host) the time budget for
// this task is spent.
void HTMLDocumentParser::Impl::runTokenizer(bool nested) {
  std::weak_ptr<bool> weak = alive;  // scripts may destroy the parser
  ++pumping;
  double start = doc.host() && !nested ? monotonicNow() : 0;
  unsigned tokens = 0;
  while (!aborted && !ended) {
    if (blocked || (nested && pauseFlag)) break;
    Token token = tokenizer->next();
    TreeBuilder::Result result = builder->processToken(token);
    if (weak.expired()) return;
    if (restartRequested && !nested) {
      performRestart();
      continue;
    }
    if (result == TreeBuilder::Result::NeedMoreInput) break;
    if (result == TreeBuilder::Result::Finished) {
      theEnd();
      break;
    }
    if (result == TreeBuilder::Result::PausedForScript) {
      runScript();
      if (weak.expired()) return;
      continue;
    }
    if (start && (++tokens & 255) == 0 && monotonicNow() - start > options.timeBudget) {
      scheduleContinuation();
      break;
    }
  }
  --pumping;
}

// §13.2.6.4.8 "an end tag whose tag name is script", steps 5-10 (and the SVG
// script steps of §13.2.6.5).
void HTMLDocumentParser::Impl::runScript() {
  bool svg = builder->scriptToProcessIsSVG();
  TextPosition position{static_cast<uint32_t>(builder->scriptStartLine()), static_cast<uint32_t>(builder->scriptStartColumn())};
  RefPtr<dom::Element> script = builder->takeScriptToProcess();
  if (!script) return;
  std::weak_ptr<bool> weak = alive;
  input.beginInsertionPoint();  // step 5
  ++scriptNesting;              // step 6
  scriptsMayHaveRun = true;
  if (svg) {
    pauseFlag = true;
    if (SVGScriptProcessor processor = svgScriptProcessor()) processor(*script);
  } else {
    ScriptRunner::of(doc).prepareScriptElement(*script, true, position);  // step 7
  }
  if (weak.expired()) return;  // a script destroyed the parser
  --scriptNesting;             // step 8
  if (scriptNesting == 0) pauseFlag = false;
  input.endInsertionPoint();  // step 9
  if (aborted || svg) return;
  // Step 10.
  if (pendingScript()) {
    if (scriptNesting != 0) {
      pauseFlag = true;  // abort the nested invocations; the outer one continues
      return;
    }
    runParsingBlockingScripts();
  }
}

void HTMLDocumentParser::Impl::runParsingBlockingScripts() {
  ScriptRunner& runner = ScriptRunner::of(doc);
  std::weak_ptr<bool> weak = alive;
  while (PendingScript* pending = pendingScript()) {
    if (!pending->isReady() || doc.scriptBlockingStyleSheetCount() > 0) {
      // "Spin the event loop until the parser's Document has no style sheet
      // that is blocking scripts and the script's ready to be
      // parser-executed": the tokenizer is blocked and resumes from a task.
      blocked = true;
      if (!pending->isReady()) {
        pending->setReadyCallback([this, weak] {
          if (!weak.expired()) resumeAfterBlock();
        });
      } else {
        doc.whenScriptBlockingStyleSheetsLoaded([this, weak] {
          if (weak.expired()) return;
          doc.eventLoop().postTask(
              TaskSource::Networking,
              [this, weak] {
                if (!weak.expired()) resumeAfterBlock();
              },
              &doc.taskGroup());
        });
      }
      return;
    }
    blocked = false;
    input.beginInsertionPoint();
    ++scriptNesting;
    runner.executePendingParsingBlockingScript();
    if (weak.expired()) return;  // the script destroyed the parser
    --scriptNesting;
    if (scriptNesting == 0) pauseFlag = false;
    input.endInsertionPoint();
    if (aborted) return;
  }
  blocked = false;
}

void HTMLDocumentParser::Impl::resumeAfterBlock() {
  if (aborted || ended) return;
  std::weak_ptr<bool> weak = alive;
  blocked = false;
  runParsingBlockingScripts();
  if (weak.expired()) return;
  if (!blocked && pumping == 0) runTokenizer(false);
}

// HTML §13.2.7 "the end".
void HTMLDocumentParser::Impl::theEnd() {
  ended = true;
  RefPtr<dom::Document> keep(&doc);
  doc.setReadyState(dom::DocumentReadyState::Interactive);  // step 3
  builder->popAllOpenElements();                             // step 4
  if (state->active == &self) state->active = nullptr;
  if (doc.parserPointer() == &self) doc.setParserPointer(nullptr);
  dom::Document* document = &doc;
  ScriptRunner::of(doc).executeScriptsWaitingForParsing([document] {  // step 5
    // Steps 7-8 (after the deferred scripts, which may add async ones): the
    // load event waits while the async and in-order-asap lists have scripts.
    if (ScriptRunner::of(*document).hasPendingAsapScripts()) {
      document->incrementLoadEventDelayCount();
      pollAsapScripts(document);
    }
    // Step 6: DOMContentLoaded from a task (synchronously for documents
    // without a browsing context, whose loop nobody runs).
    if (document->host())
      document->eventLoop().postTask(TaskSource::DOMManipulation, [document] { document->finishedParsing(); }, &document->taskGroup());
    else
      document->finishedParsing();
  });
}

// HTML §7.x "abort a document" steps 3.1-3.2 with §13.2.7 "abort a parser"
// (window.stop(), navigating away): the input is discarded, the readiness
// goes to interactive, the open elements are popped, the readiness goes to
// complete, and later open()/write() calls do nothing (§8.4.1 step 7).
void HTMLDocumentParser::Impl::abort() {
  if (aborted || !*documentAlive) return;
  aborted = true;
  if (ended) return;
  state->activeParserWasAborted = true;
  doc.setReadyState(dom::DocumentReadyState::Interactive);
  builder->popAllOpenElements();
  doc.setReadyState(dom::DocumentReadyState::Complete);
  doc.setParsing(false);
  if (state->active == &self) state->active = nullptr;
  if (doc.parserPointer() == &self) doc.setParserPointer(nullptr);
}

// document.open() replacing this parser (§8.4.1 step 16; Blink's
// Document::ImplicitOpen -> DetachParser): parsing stops without the
// readiness changes of "abort a parser" (the document goes back to
// "loading" with the new parser), and a pending parsing-blocking script is
// left behind for the parsers that follow to ignore.
void HTMLDocumentParser::Impl::detach() {
  if (aborted || ended) return;
  aborted = true;
  blocked = false;
  if (PendingScript* p = ScriptRunner::of(doc).pendingParsingBlockingScript()) state->abandonedScript = p;
  if (state->active == &self) state->active = nullptr;
  if (doc.parserPointer() == &self) doc.setParserPointer(nullptr);
}

// §8.4.3 document write steps 5-6.
void HTMLDocumentParser::Impl::writeInput(StringView text) {
  ++writeDepth;
  if (input.hasInsertionPoint())
    input.insertAtCurrentPosition(text);  // just before the insertion point
  else
    input.append(text);  // a script-created parser's insertion point is the end
  if (!blocked && !pendingScript()) runTokenizer(true);
  --writeDepth;
}

// --- dynamic markup insertion (§8.4) ------------------------------------------------------------

HTMLDocumentParser* activeParser(dom::Document& document) {
  if (!document.supplement(&kParserStateKey)) return nullptr;
  return parserState(document).active;
}

// §8.4.1 "document open steps".
dom::Document* documentOpen(dom::Document& document, dom::Document* entryDocument, ExceptionState& es) {
  if (document.isXMLDocument()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Only HTML documents support open().");
    return nullptr;
  }
  if (document.throwOnDynamicMarkupInsertionCounter() > 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Custom Element constructor should not use open().");
    return nullptr;
  }
  dom::Document* entry = entryDocument ? entryDocument : &document;
  if (entry != &document && (entry->origin() == "null" || entry->origin() != document.origin())) {
    es.throwDOMException(DOMExceptionCode::SecurityError, "Can only call open() on same-origin documents.");
    return nullptr;
  }
  DocumentParserState& state = parserState(document);
  HTMLDocumentParser* parser = state.active;
  if (parser && parser->scriptNestingLevel() > 0) return &document;  // step 5
  if (state.activeParserWasAborted) return &document;                 // step 7
  // Steps 8 and 16: a parser still running (the network parser of a document
  // that is loading, or an earlier script-created one) is replaced. Chrome
  // detaches it without firing readystatechange for "interactive" and
  // "complete" (Document::ImplicitOpen); so do we.
  if (parser && !parser->isFinished()) parser->impl_->detach();
  // Steps 9-10: erase all event listeners of every shadow-including
  // inclusive descendant and of the Window.
  std::vector<dom::Node*> walk{&document};
  while (!walk.empty()) {
    dom::Node* n = walk.back();
    walk.pop_back();
    n->removeAllEventListeners();
    for (dom::Node* c = n->lastChild(); c; c = c->previousSibling()) walk.push_back(c);
    if (n->isElementNode())
      if (dom::ShadowRoot* sr = static_cast<dom::Element*>(n)->authorShadowRoot()) walk.push_back(sr);
  }
  if (dom::EventTarget* window = document.windowEventTarget()) window->removeAllEventListeners();
  document.replaceAllChildren(nullptr);  // step 11
  if (document.host()) {                 // step 12 (URL; session history is the browser's)
    url::URL newURL = entry->url();
    if (entry != &document) newURL.setHash(u"");
    document.setURL(newURL);
  }
  document.setMode(dom::DocumentMode::NoQuirks);  // step 15
  // Step 16: a script-created parser (replaced ones are freed once idle).
  if (state.scriptCreated) state.retired.push_back(std::move(state.scriptCreated));
  state.retired.erase(std::remove_if(state.retired.begin(), state.retired.end(),
                                     [](const std::unique_ptr<HTMLDocumentParser>& p) { return p->impl_->pumping == 0; }),
                      state.retired.end());
  HTMLDocumentParser::Options options;
  options.scriptCreated = true;
  state.scriptCreated = std::make_unique<HTMLDocumentParser>(document, options);
  document.setReadyState(dom::DocumentReadyState::Loading);  // step 18
  return &document;
}

// §8.4.2 document.close().
void documentClose(dom::Document& document, ExceptionState& es) {
  if (document.isXMLDocument()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Only HTML documents support close().");
    return;
  }
  if (document.throwOnDynamicMarkupInsertionCounter() > 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Custom Element constructor should not use close().");
    return;
  }
  HTMLDocumentParser* parser = activeParser(document);
  if (!parser || !parser->isScriptCreated()) return;  // step 3
  HTMLDocumentParser::Impl& s = *parser->impl_;
  s.inputFinished = true;
  s.input.markEndOfFile();  // step 4: an explicit EOF at the end of the input stream
  if (s.pendingScript() || s.blocked) return;  // step 5
  s.runTokenizer(s.pumping > 0);  // step 6
}

// §8.4.3 "document write steps".
void documentWrite(dom::Document& document, const std::vector<String>& text, bool newline, dom::Document* entryDocument,
                   ExceptionState& es) {
  if (document.isXMLDocument()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Only HTML documents support write().");
    return;
  }
  if (document.throwOnDynamicMarkupInsertionCounter() > 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Custom Element constructor should not use write().");
    return;
  }
  DocumentParserState& state = parserState(document);
  if (state.activeParserWasAborted) return;  // step 3
  // Chrome parity (Document::write): once calls nest more than
  // kMaxWriteRecursionDepth deep, every nested write is dropped until the
  // outermost one returns (a script that writes itself recursively ends).
  struct DepthScope {
    DocumentParserState& s;
    std::shared_ptr<bool> alive;
    explicit DepthScope(DocumentParserState& state) : s(state), alive(state.documentAlive) { ++s.writeRecursionDepth; }
    ~DepthScope() {
      if (*alive) --s.writeRecursionDepth;
    }
  } depth(state);
  state.writeRecursionTooDeep =
      (state.writeRecursionDepth > 1 && state.writeRecursionTooDeep) || state.writeRecursionDepth > kMaxWriteRecursionDepth;
  if (state.writeRecursionTooDeep) return;
  StringBuilder input;
  for (const String& s : text) input.append(s);
  if (newline) input.append(u'\n');
  HTMLDocumentParser* parser = state.active;
  if (!parser || !parser->hasInsertionPoint()) {  // step 4
    if (document.ignoreDestructiveWritesCounter() > 0) return;
    documentOpen(document, entryDocument, es);
    if (es.hadException()) return;
    parser = state.active;
    if (!parser) return;
  }
  parser->insert(input.view());  // steps 5-6
}

// --- synchronous helpers (§13.4, DOMParser) -------------------------------------------------------

RefPtr<dom::DocumentFragment> parseFragment(dom::Element& context, StringView markup, const FragmentParseOptions& options) {
  registerHTMLElements();
  ensureTemplateElementClass();
  dom::Document& document = context.document();
  InputStream input;
  input.append(markup);
  input.markEndOfFile();
  Tokenizer tokenizer(input);
  TreeBuilderOptions tb;
  tb.fragment = true;
  tb.contextElement = &context;
  tb.executeScripts = false;
  tb.scriptingEnabled = options.scriptingFlag ? *options.scriptingFlag : document.scriptingEnabled();
  tb.allowDeclarativeShadowRoots = options.allowDeclarativeShadowRoots;
  tb.reportErrors = options.reportErrors;
  TreeBuilder builder(document, tokenizer, tb);
  for (;;) {
    Token token = tokenizer.next();
    TreeBuilder::Result r = builder.processToken(token);
    if (r == TreeBuilder::Result::Finished || r == TreeBuilder::Result::NeedMoreInput || token.type == Token::Type::EndOfFile) break;
  }
  RefPtr<dom::Element> root = builder.fragmentRoot();
  builder.popAllOpenElements();
  RefPtr<dom::DocumentFragment> fragment = document.createDocumentFragment();
  // "Return root's children, in tree order."
  while (RefPtr<dom::Node> child = root->firstChild()) {
    root->removeChildInternal(*child, true);
    fragment->appendChildInternal(child, true);
  }
  return fragment;
}

RefPtr<dom::DocumentFragment> parseFragment(dom::Element& context, StringView markup, bool allowDeclarativeShadowRoots) {
  FragmentParseOptions options;
  options.allowDeclarativeShadowRoots = allowDeclarativeShadowRoots;
  return parseFragment(context, markup, options);
}

void parseDocument(dom::Document& document, StringView markup, const DocumentParseOptions& options) {
  HTMLDocumentParser::Options po;
  po.scriptingEnabled = false;
  po.scriptingFlag = options.scriptingFlag;
  po.allowDeclarativeShadowRoots = options.allowDeclarativeShadowRoots;
  po.reportErrors = options.reportErrors;
  HTMLDocumentParser parser(document, po);
  parser.append(markup);
  parser.finish();
}

void parseDocument(dom::Document& document, StringView markup) { parseDocument(document, markup, DocumentParseOptions{}); }

RefPtr<dom::Document> parseHTMLString(StringView markup, const url::URL& url) {
  dom::Document::Init init;
  init.url = url;
  init.inertScripting = true;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  parseDocument(*doc, markup);
  return doc;
}

}  // namespace web::html

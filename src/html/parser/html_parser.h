// HTMLDocumentParser: the streaming driver that connects bytes to the DOM.
//
// Owns the decoder (with the encoding sniffing algorithm of HTML §13.2.3.2:
// BOM, transport charset, <meta> prescan of the first 1024 bytes, the
// parent frame's encoding, Chrome's detector approximation of
// ARCHITECTURE.md §12 (the first 4 KB valid UTF-8 with non-ASCII bytes:
// UTF-8, else windows-1252), and "change the encoding" (§13.2.3.4) when a
// <meta> found by the tree builder disagrees: the decoder is switched on the
// fly when every byte so far decodes the same, otherwise the document is
// reparsed from the buffered bytes), InputStream, Tokenizer and TreeBuilder,
// and implements:
//   * network-driven parsing in chunks with a time budget per task so the
//     page can render progressively (the rest is continued in a posted task);
//   * scripts through html::ScriptRunner (ARCHITECTURE.md §3.10): at
//     </script> it calls prepareScriptElement(script, true, position), stops
//     while pendingParsingBlockingScript() exists and resumes through
//     executePendingParsingBlockingScript() once the script is ready and
//     Document::scriptBlockingStyleSheetCount() is 0 (§13.2.6.4.8);
//   * document.write()/writeln()/open()/close() (§8.4) with the insertion
//     point, the script nesting level, the parser pause flag, and the
//     ignore-destructive-writes and throw-on-dynamic-markup-insertion counters;
//   * "the end" (§13.2.7): readiness interactive, deferred scripts
//     (executeScriptsWaitingForParsing), DOMContentLoaded through
//     Document::finishedParsing (in a task when the document has a host), and
//     the load event held while ScriptRunner::hasPendingAsapScripts().
//
// Fragment parsing and DOMParser use parseFragment()/parseDocument(), which
// run synchronously with scripts not executed.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "dom/document.h"
#include "encoding/encoding.h"
#include "html/parser/tree_builder.h"

namespace web::dom {
class DocumentFragment;
class Element;
}  // namespace web::dom

namespace web::html {

class HTMLDocumentParser;
dom::Document* documentOpen(dom::Document& document, dom::Document* entryDocument, ExceptionState& es);
void documentClose(dom::Document& document, ExceptionState& es);

class HTMLDocumentParser {
 public:
  struct Options {
    std::optional<encoding::EncodingId> transportEncoding;  // from Content-Type
    bool scriptingEnabled = true;
    bool isSrcdoc = false;
    // The parent frame's encoding for same-origin iframes (§13.2.3.2 step 6).
    std::optional<encoding::EncodingId> parentEncoding;
    // Documents created by navigation allow declarative shadow roots.
    bool allowDeclarativeShadowRoots = true;
    // The parser's scripting flag when set (tests and parseDocument);
    // otherwise scriptingEnabled && the document's scripting state.
    std::optional<bool> scriptingFlag;
    // A script-created parser (document.open): input only through write().
    bool scriptCreated = false;
    // Yield to the event loop after this much parsing in one task (seconds).
    double timeBudget = 0.1;
    bool reportErrors = false;
  };
  HTMLDocumentParser(dom::Document& document, const Options& options);
  ~HTMLDocumentParser();

  // Byte input (network). Sniffs the encoding on the first chunks.
  void appendBytes(ByteSpan bytes);
  // Pre-decoded input (srcdoc, DOMParser); the encoding is irrelevant.
  void append(StringView text);
  // document.write: inserts at the insertion point and runs the parser up to
  // it. Returns false if the parser has no insertion point (the caller runs
  // the document open steps; documentWrite() below does all of it).
  bool insert(StringView text);
  // End of input: finishes parsing and runs the stop-parsing steps.
  void finish();
  bool isFinished() const;
  bool isPaused() const;  // waiting for a script / stylesheet
  // Pumps pending work (also scheduled automatically on the event loop).
  void pump();
  // Aborts parsing (navigation away, window.stop): HTML §13.2.7 "abort a
  // parser"; sets the document's "active parser was aborted" (§8.4).
  void stop();
  bool hasInsertionPoint() const;
  int scriptNestingLevel() const;
  encoding::EncodingId encoding() const;
  dom::Document& document() const { return *document_; }
  bool isScriptCreated() const;
  // Parse errors when Options::reportErrors is set (tokenizer + tree builder).
  size_t errorCount() const;

  struct Impl;

 private:
  friend dom::Document* documentOpen(dom::Document&, dom::Document*, ExceptionState&);
  friend void documentClose(dom::Document&, ExceptionState&);
  std::unique_ptr<Impl> impl_;
  dom::Document* document_;
};

// The document's active HTML parser (null when it has none).
HTMLDocumentParser* activeParser(dom::Document& document);

// HTML §8.4 dynamic markup insertion, for the Document bindings
// (html-interactive-scripting glues document.open/write/writeln/close to
// these). `entryDocument` is the entry global object's associated Document
// (null: the document itself). The listeners of the document and its
// Window are erased by open() as §8.4.1 step 9-10 require; the unload
// counter is not modelled (always 0).
dom::Document* documentOpen(dom::Document& document, dom::Document* entryDocument, ExceptionState& es);
void documentClose(dom::Document& document, ExceptionState& es);
// document.write(...text) (newline false) and writeln (newline true).
void documentWrite(dom::Document& document, const std::vector<String>& text, bool newline, dom::Document* entryDocument,
                   ExceptionState& es);

// Synchronous helpers (HTML §13.4 fragment parsing and DOMParser).
struct FragmentParseOptions {
  bool allowDeclarativeShadowRoots = false;
  std::optional<bool> scriptingFlag;  // default: the context's document's scripting state
  bool reportErrors = false;
};
RefPtr<dom::DocumentFragment> parseFragment(dom::Element& contextElement, StringView markup, bool allowDeclarativeShadowRoots = false);
RefPtr<dom::DocumentFragment> parseFragment(dom::Element& contextElement, StringView markup, const FragmentParseOptions& options);
// Parses `markup` into `document` (which must be empty), scripting disabled.
void parseDocument(dom::Document& document, StringView markup);
struct DocumentParseOptions {
  bool scriptingFlag = false;
  bool allowDeclarativeShadowRoots = false;  // Document.parseHTMLUnsafe: true
  bool reportErrors = false;
};
void parseDocument(dom::Document& document, StringView markup, const DocumentParseOptions& options);
RefPtr<dom::Document> parseHTMLString(StringView markup, const url::URL& url);

// Encoding sniffing (HTML §13.2.3.2 "prescan a byte stream").
std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan firstBytes);
// "Extracting a character encoding from a meta element" (the content attribute).
std::optional<encoding::EncodingId> extractEncodingFromMetaContent(StringView content);
std::optional<encoding::EncodingId> extractEncodingFromMetaContent(std::string_view content);
// Determines the encoding per §13.2.3.2 steps 1-9 (BOM, transport, prescan,
// default) with the confidence flag. Without `prescanOnly`, Chrome's
// detector approximation runs before the windows-1252 default.
struct SniffedEncoding {
  encoding::EncodingId encoding;
  enum class Confidence : uint8_t { Certain, Tentative, Irrelevant } confidence;
};
SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool prescanOnly);
SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport,
                              std::optional<encoding::EncodingId> parentEncoding, bool prescanOnly);
// The UTF-8 heuristic of ARCHITECTURE.md §12 on (a prefix of) the bytes.
bool looksLikeUTF8(ByteSpan bytes);

}  // namespace web::html

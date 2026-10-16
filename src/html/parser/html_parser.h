// HTMLDocumentParser: the streaming driver that connects bytes to the DOM.
//
// Owns the decoder (with encoding sniffing: BOM, transport charset, <meta>
// prescan of the first 1024 bytes, and the "change the encoding" restart
// when a late <meta charset> disagrees), InputStream, Tokenizer and
// TreeBuilder, and implements:
//   * network-driven parsing in chunks with a time budget per task so the
//     page can render progressively (HTML §13.2.3 "parsing in chunks");
//   * script execution: on PausedForScript the driver runs the HTML
//     "prepare the script element" steps through dom::ScriptHost, blocks on
//     pending external scripts / render-blocking stylesheets, and resumes;
//   * document.write()/writeln()/open()/close() re-entrancy (insertion point,
//     script nesting level, "the document's parser is paused");
//   * the end-of-file steps: readyState interactive, deferred scripts,
//     DOMContentLoaded, load (through Document::finishedParsing).
//
// Fragment parsing and DOMParser use parseFragment()/parseDocument(), which
// run synchronously with scripting disabled.
#pragma once

#include <functional>
#include <memory>

#include "base/bytes.h"
#include "dom/document.h"
#include "encoding/encoding.h"
#include "html/parser/tree_builder.h"

namespace web::dom {
class DocumentFragment;
class Element;
}  // namespace web::dom

namespace web::html {

class HTMLDocumentParser {
 public:
  struct Options {
    std::optional<encoding::EncodingId> transportEncoding;  // from Content-Type
    bool scriptingEnabled = true;
    bool isSrcdoc = false;
  };
  HTMLDocumentParser(dom::Document& document, const Options& options);
  ~HTMLDocumentParser();

  // Byte input (network). Sniffs the encoding on the first chunk.
  void appendBytes(ByteSpan bytes);
  // Pre-decoded input (document.write, DOMParser, srcdoc).
  void append(StringView text);
  // document.write: inserts at the insertion point. Returns false if the
  // document has no active parser (caller performs implicit open()).
  bool insert(StringView text);
  // End of input: finishes parsing and runs the stop-parsing steps.
  void finish();
  bool isFinished() const;
  bool isPaused() const;  // waiting for a script / stylesheet
  // Pumps pending work (the driver reschedules itself on the event loop).
  void pump();
  // document.open()/close() support.
  void stop();  // abort parsing (navigation)
  bool hasInsertionPoint() const;
  int scriptNestingLevel() const;
  encoding::EncodingId encoding() const;
  dom::Document& document() const { return *document_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  dom::Document* document_;
};

// Synchronous helpers (HTML §13.4 fragment parsing and DOMParser).
RefPtr<dom::DocumentFragment> parseFragment(dom::Element& contextElement, StringView markup, bool allowDeclarativeShadowRoots = false);
// Parses `markup` into `document` (which must be empty), scripting disabled.
void parseDocument(dom::Document& document, StringView markup);
RefPtr<dom::Document> parseHTMLString(StringView markup, const url::URL& url);
// Encoding sniffing (HTML §13.2.3.2 "prescan a byte stream").
std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan firstBytes);
// Determines the encoding per §13.2.3.2 steps 1-9 (BOM, transport, prescan,
// default windows-1252) with the confidence flag.
struct SniffedEncoding {
  encoding::EncodingId encoding;
  enum class Confidence : uint8_t { Certain, Tentative, Irrelevant } confidence;
};
SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool prescanOnly);

}  // namespace web::html

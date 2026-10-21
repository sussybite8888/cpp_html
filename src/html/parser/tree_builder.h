// HTML tree construction (HTML §13.2.6), as Chrome 156 ships it.
//
// TreeBuilder consumes tokens and builds the DOM: every insertion mode of
// the current standard (the customizable-select change removed "in select"
// and "in select in table": <select> content is parsed by the "in body"
// rules with select-aware option/optgroup/hr/input entries and `select` as a
// scope boundary), the stack of open elements with O(1) scope queries, the
// list of active formatting elements with the Noah's Ark clause, the
// adoption agency algorithm, foster parenting, template contents and the
// template insertion mode stack, declarative shadow roots
// (<template shadowrootmode> with clonable/serializable/delegatesfocus/
// slotassignment), foreign content (SVG/MathML tag and attribute
// adjustments, integration points, CDATA), processing instructions, frameset,
// quirks mode from the DOCTYPE, fragment parsing with a context element, the
// "pause for script" protocol, Blink's open-element depth limit (512: deeper
// nodes are attached to the parent's parent), and "change the encoding"
// requests from <meta>.
//
// Elements are created through Document::createElement(QualifiedName, ...)
// so the element factory registry and custom element definitions apply.
// Element packages observe parser-specific moments (form owner association,
// resettable elements, scripts' "already started", option popping steps for
// <selectedcontent>, style/link processing at the end tag) through
// registerParserElementHook() in html/parser/parser_hooks.h.
//
// Conformance: tests/data/html5lib-tests/tree-construction via html5lib_runner.
#pragma once

#include <memory>
#include <vector>

#include "dom/document.h"
#include "encoding/encoding.h"
#include "html/parser/tokenizer.h"

namespace web::dom {
class Element;
class DocumentFragment;
}  // namespace web::dom

namespace web::html {

// The current standard has no "in select" modes; InSelect and InSelectInTable
// stay in the enum for source compatibility and are never entered.
enum class InsertionMode : uint8_t {
  Initial, BeforeHtml, BeforeHead, InHead, InHeadNoscript, AfterHead, InBody, Text, InTable, InTableText, InCaption,
  InColumnGroup, InTableBody, InRow, InCell, InSelect, InSelectInTable, InTemplate, AfterBody, InFrameset, AfterFrameset,
  AfterAfterBody, AfterAfterFrameset
};

// Callbacks from the tree builder to its driver (HTMLDocumentParser).
class TreeBuilderClient {
 public:
  virtual ~TreeBuilderClient() = default;
  // §13.2.6.4.4 "in head", start tag "meta": an encoding declaration was
  // found; the driver applies "change the encoding" (§13.2.3.4) when the
  // confidence is tentative.
  virtual void encodingDeclared(encoding::EncodingId) {}
  // "If the JavaScript execution context stack is empty, perform a microtask
  // checkpoint" (script end tag; custom element creation).
  virtual void microtaskCheckpointIfIdle() {}
};

struct TreeBuilderOptions {
  bool scriptingEnabled = true;  // the parser's scripting flag
  bool fragment = false;
  dom::Element* contextElement = nullptr;  // fragment parsing context
  // When true, </script> stops the builder (returns PausedForScript) so the
  // driver can prepare the script; false for innerHTML/DOMParser.
  bool executeScripts = true;
  bool allowDocumentWrite = true;
  bool allowDeclarativeShadowRoots = false;
  bool isSrcdoc = false;  // iframe srcdoc document: the DOCTYPE never sets quirks
  bool reportErrors = false;
  TreeBuilderClient* client = nullptr;
};

class TreeBuilder {
 public:
  enum class Result : uint8_t { Continue, NeedMoreInput, PausedForScript, Finished };

  TreeBuilder(dom::Document& document, Tokenizer& tokenizer, const TreeBuilderOptions& options);
  ~TreeBuilder();

  // Processes one token. For Token::Type::NeedMoreInput returns NeedMoreInput
  // (pending text is inserted first); for EndOfFile returns Finished with
  // the stack of open elements still in place: the driver runs "the end"
  // (§13.2.7), which calls popAllOpenElements() after the readiness change.
  Result processToken(Token& token);
  // The <script> element waiting to run after PausedForScript, and whether
  // it is an SVG script (§13.2.6.5) rather than an HTML one (§13.2.6.4.8).
  RefPtr<dom::Element> takeScriptToProcess();
  bool scriptToProcessIsSVG() const { return scriptIsSVG_; }
  // TextPosition of the first character of that script (1-based).
  int scriptStartLine() const { return scriptLine_; }
  int scriptStartColumn() const { return scriptColumn_; }
  // Fragment parsing output (children of the synthetic <html> root).
  dom::Element* fragmentRoot() const { return fragmentRoot_.get(); }
  // For the tokenizer: whether the adjusted current node is in foreign content.
  bool adjustedCurrentNodeIsForeign() const;
  // Parse errors collected when TreeBuilderOptions::reportErrors is set.
  const std::vector<ParseError>& errors() const { return errors_; }
  size_t errorCount() const { return errorCount_; }
  // Accessors for testing / devtools.
  InsertionMode insertionMode() const { return mode_; }
  const std::vector<RefPtr<dom::Element>>& openElements() const { return openElements_; }
  bool isFinished() const { return finished_; }
  // "Stop parsing" step 4 / "abort a parser": pops every open element
  // (running element popping hooks) after inserting pending text.
  void popAllOpenElements();

 private:
  struct Impl;
  friend struct Impl;
  std::unique_ptr<Impl> impl_;
  dom::Document* document_;
  Tokenizer* tokenizer_;
  TreeBuilderOptions options_;
  InsertionMode mode_ = InsertionMode::Initial;
  std::vector<RefPtr<dom::Element>> openElements_;  // mirror of the stack, bottom first
  RefPtr<dom::Element> fragmentRoot_, scriptToProcess_;
  int scriptLine_ = 1, scriptColumn_ = 1;
  bool scriptIsSVG_ = false;
  std::vector<ParseError> errors_;
  size_t errorCount_ = 0;
  bool finished_ = false;
};

// Serialises a DOM subtree in the html5lib "#document" test format (used by
// the conformance runner and useful for debugging parser output). Template
// contents print as "content", shadow roots as "shadow-root (open|closed)",
// processing instructions as "<?target data>".
String dumpTreeForTests(const dom::Node& root, int indent = 0);

}  // namespace web::html

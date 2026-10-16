// HTML tree construction (HTML §13.2.6).
//
// TreeBuilder consumes tokens and builds the DOM: all 23 insertion modes,
// the stack of open elements and list of active formatting elements (with
// the Noah's Ark clause), the adoption agency algorithm, foster parenting,
// template contents and the template insertion mode stack, foreign content
// (SVG/MathML with attribute/tag adjustment and integration points), the
// "in body" end-tag generic algorithms, frameset-ok, form element pointer,
// head element pointer, scripting flag, quirks mode determination from the
// DOCTYPE, fragment parsing with a context element (innerHTML), and
// speculative "pause for script" when a <script> end tag is seen.
//
// The builder never touches the DOM except through Node's internal mutation
// APIs (appendChildInternal / insertBeforeInternal / parserSetAttributes /
// parserAppendData), so no mutation records are queued for parser inserts
// (per spec) and the rendering host is notified once per insertion.
//
// Conformance: tests/data/html5lib-tests/tree-construction via html5lib_runner.
#pragma once

#include <memory>
#include <vector>

#include "dom/document.h"
#include "html/parser/tokenizer.h"

namespace web::dom {
class Element;
class DocumentFragment;
}  // namespace web::dom

namespace web::html {

enum class InsertionMode : uint8_t {
  Initial, BeforeHtml, BeforeHead, InHead, InHeadNoscript, AfterHead, InBody, Text, InTable, InTableText, InCaption,
  InColumnGroup, InTableBody, InRow, InCell, InSelect, InSelectInTable, InTemplate, AfterBody, InFrameset, AfterFrameset,
  AfterAfterBody, AfterAfterFrameset
};

struct TreeBuilderOptions {
  bool scriptingEnabled = true;
  bool fragment = false;
  dom::Element* contextElement = nullptr;  // fragment parsing context
  // When true, <script> elements stop the builder (returns PausedForScript)
  // so the driver can execute them; false for innerHTML/DOMParser.
  bool executeScripts = true;
  // document.write support: the driver re-enters with insertion point.
  bool allowDocumentWrite = true;
};

class TreeBuilder {
 public:
  enum class Result : uint8_t { Continue, NeedMoreInput, PausedForScript, Finished };

  TreeBuilder(dom::Document& document, Tokenizer& tokenizer, const TreeBuilderOptions& options);
  ~TreeBuilder();

  // Processes one token. For Token::Type::NeedMoreInput returns NeedMoreInput;
  // for EndOfFile finishes the tree ("stop parsing" steps minus script
  // execution, which the driver performs) and returns Finished.
  Result processToken(Token& token);
  // The <script> element waiting to run after PausedForScript.
  RefPtr<dom::Element> takeScriptToProcess();
  // Fragment parsing output (children of the synthetic <html> root).
  dom::Element* fragmentRoot() const { return fragmentRoot_.get(); }
  // For the tokenizer: whether the adjusted current node is in foreign content.
  bool adjustedCurrentNodeIsForeign() const;
  // Parse errors collected (html5lib counts them).
  const std::vector<ParseError>& errors() const { return errors_; }
  // Accessors for testing / devtools.
  InsertionMode insertionMode() const { return mode_; }
  const std::vector<RefPtr<dom::Element>>& openElements() const { return openElements_; }
  bool isFinished() const { return finished_; }
  // document.write handling: when the parser is paused inside a script, the
  // written text goes to the input stream and the builder continues when the
  // driver resumes.
  // Element creation goes through Document::createElement(name, createdByParser)
  // so custom element definitions are honoured (synchronous when the parser
  // runs the "create an element for the token" algorithm with will execute script).

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  dom::Document* document_;
  Tokenizer* tokenizer_;
  TreeBuilderOptions options_;
  InsertionMode mode_ = InsertionMode::Initial;
  InsertionMode originalMode_ = InsertionMode::Initial;
  std::vector<InsertionMode> templateModes_;
  std::vector<RefPtr<dom::Element>> openElements_;
  std::vector<RefPtr<dom::Element>> activeFormatting_;  // null entries are markers
  RefPtr<dom::Element> headElement_, formElement_, fragmentRoot_, scriptToProcess_;
  std::vector<ParseError> errors_;
  bool framesetOk_ = true, finished_ = false, fosterParenting_ = false;
  std::u16string pendingTableText_;
};

// Serialises a DOM subtree in the html5lib "#document" test format (used by
// the conformance runner and useful for debugging parser output).
String dumpTreeForTests(const dom::Node& root, int indent = 0);

}  // namespace web::html

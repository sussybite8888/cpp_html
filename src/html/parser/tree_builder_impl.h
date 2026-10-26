// Internal state of the HTML tree builder, shared by tree_builder.cpp
// (stack, formatting list, insertion primitives, dispatcher, foreign
// content) and tree_builder_modes.cpp (the insertion modes). Not a public
// header.
#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "html/parser/tree_builder.h"

namespace web::html {

enum class Ns : uint8_t { HTML, SVG, MathML, Other };

// Blink's kMaximumHTMLParserDOMTreeDepth (html_construction_site.cc): when the
// stack of open elements is deeper, nodes are attached to the parent of the
// element they were meant for, so the DOM never gets deeper than this.
constexpr size_t kMaximumDOMTreeDepth = 512;

// Element classification bits for the stack of open elements (§13.2.4.3).
enum : uint16_t {
  kScopeDefault = 1 << 0,    // "has an element in scope" list
  kScopeListItem = 1 << 1,   // + ol, ul
  kScopeButton = 1 << 2,     // + button
  kScopeTable = 1 << 3,      // html, table, template
  kSpecial = 1 << 4,         // the "special" category
  kHTMLIntegrationPoint = 1 << 5,
  kMathMLTextIntegrationPoint = 1 << 6,
};

enum class Scope : uint8_t { Default = 0, ListItem = 1, Button = 2, Table = 3 };

struct StackItem {
  RefPtr<dom::Element> element;
  dom::ContainerNode* contents = nullptr;  // where children go: the element, or a template's contents / DSD shadow root
  AtomicString name;                       // local name
  AtomicString lowerName;                  // ASCII lowercase of name (foreign end tags)
  Ns ns = Ns::HTML;
  uint16_t flags = 0;
  int scriptLine = 1, scriptColumn = 1;
  bool isHTML() const { return ns == Ns::HTML; }
  bool is(const AtomicString& htmlName) const { return ns == Ns::HTML && name == htmlName; }
};

// The stack of open elements, bottom (html) first, with per-name and
// per-boundary index lists so every scope query is O(1) (hostile inputs with
// deep stacks stay linear). Pushes and pops update the indexes in O(1);
// removals and insertions in the middle (adoption agency, form/head pointer
// removal) in O(entries above the position), which the adoption agency keeps
// small because it works next to the current node.
class OpenElementStack {
 public:
  explicit OpenElementStack(std::vector<RefPtr<dom::Element>>& mirror) : mirror_(mirror) {}
  size_t size() const { return items_.size(); }
  bool empty() const { return items_.empty(); }
  StackItem& top() { return items_.back(); }
  const StackItem& top() const { return items_.back(); }
  StackItem& at(size_t i) { return items_[i]; }
  const StackItem& at(size_t i) const { return items_[i]; }
  void push(StackItem item);
  StackItem pop();
  void removeAt(size_t i);
  void insertAt(size_t i, StackItem item);
  void replaceElementAt(size_t i, RefPtr<dom::Element> element);
  int indexOf(const dom::Element* e) const;
  bool contains(const dom::Element* e) const { return indexOf(e) >= 0; }
  // "Has an element in the specific scope" for an HTML element named `name`.
  bool inScope(const AtomicString& name, Scope scope) const;
  // The same for one specific element.
  bool elementInScope(const dom::Element* e, Scope scope) const;
  int topmostHTML(const AtomicString& name) const;  // index or -1
  bool hasHTML(const AtomicString& name) const { return topmostHTML(name) >= 0; }
  int topmostSpecial() const;
  int topmostHTMLElement() const;
  int topmostForeign(const AtomicString& lowerName) const;
  int topmostBoundary(Scope scope) const;

 private:
  void indexAdd(const StackItem& item, int index);
  void indexRemoveTop(const StackItem& item, int index);
  std::vector<int>& namesOf(const StackItem& item) {
    return item.isHTML() ? htmlNames_[item.name.impl()] : foreignNames_[item.lowerName.impl()];
  }
  // Applies `fix` once to every index list that holds a position >= `from`.
  template <typename Fix>
  void shiftFrom(size_t from, Fix fix);

  std::vector<StackItem> items_;
  std::vector<RefPtr<dom::Element>>& mirror_;
  std::vector<int> boundaries_[4];
  std::vector<int> special_, html_;
  std::unordered_map<const StringImpl*, std::vector<int>> htmlNames_, foreignNames_;
  std::unordered_map<const dom::Element*, int> where_;
};

// One entry of the list of active formatting elements (§13.2.4.4).
struct FormattingEntry {
  RefPtr<dom::Element> element;  // null for a marker
  AtomicString name;
  std::vector<TokenAttribute> attributes;  // the token's attributes, for reconstruction and Noah's Ark
  bool isMarker() const { return !element; }
};

// The adjusted insertion location (§13.2.6.1). `target` is the stack element
// it came from (a template element when `parent` is its contents), which
// Blink's depth limit uses.
struct InsertionLocation {
  dom::ContainerNode* parent = nullptr;
  dom::Node* before = nullptr;
  bool fostered = false;
  dom::Element* target = nullptr;
};

struct TreeBuilder::Impl {
  Impl(TreeBuilder& builder, dom::Document& document);

  TreeBuilder& b;
  dom::Document& doc;
  const TreeBuilderOptions& opts;
  OpenElementStack stack;
  std::vector<FormattingEntry> formatting;
  std::vector<InsertionMode> templateModes;
  InsertionMode originalMode = InsertionMode::Initial;
  RefPtr<dom::Element> headElement, formElement;
  bool framesetOk = true;
  bool fosterParenting = false;
  bool skipNextNewline = false;
  // "in template" closed a template at end-of-file and the token must be
  // reprocessed: dispatch() loops instead of recursing once per template.
  bool reprocessEndOfFile = false;
  // Fragment parsing: the context element and its classification.
  StackItem context;
  bool hasContext = false;
  // Robustness bounds (see pushFormatting() and reconstructFormatting()).
  static constexpr size_t kMaxFormattingEntriesInScope = 256;
  static constexpr size_t kReconstructionBudget = 100000;
  size_t reconstructed = 0, tokensProcessed = 0;
  // "in table text": the pending table character tokens.
  std::u16string pendingTableText;
  bool pendingTableNonSpace = false;
  // Pending text for one insertion location (Blink's pending text): flushed
  // before any other tree mutation, a script, the end of input.
  std::u16string pendingText;
  InsertionLocation pendingLocation;

  // --- errors -------------------------------------------------------------------
  void error(const char* code);

  // --- stack and adjusted current node ------------------------------------------------
  StackItem& currentNode() { return stack.top(); }
  const StackItem& adjustedCurrentNode() const;
  StackItem makeItem(RefPtr<dom::Element> element, const Token* token) const;
  void pushElement(RefPtr<dom::Element> element, const Token* token);
  void popCurrent();
  void popUntilHTML(const AtomicString& name);  // pops until an HTML element with that name was popped
  void popUntilOneOf(std::initializer_list<const AtomicString*> names);
  void removeFromStack(dom::Element* element);
  bool currentIs(const AtomicString& name) const { return !stack.empty() && stack.top().is(name); }
  void generateImpliedEndTags(const AtomicString* except = nullptr);
  void generateAllImpliedEndTagsThoroughly();
  void clearStackBackTo(std::initializer_list<const AtomicString*> names);
  void closePElement();
  void resetInsertionModeAppropriately();
  bool hasTemplateOnStack() const { return stack.hasHTML(html_names::kTemplate); }

  // --- active formatting elements ------------------------------------------------------
  void pushFormatting(dom::Element* element, const Token& token);
  void insertMarker() { formatting.push_back(FormattingEntry{}); }
  void clearFormattingToLastMarker();
  int formattingIndexOf(const dom::Element* e) const;
  void reconstructFormatting();
  bool adoptionAgency(const Token& token);  // false: act as "any other end tag"

  // --- insertion -------------------------------------------------------------------------
  InsertionLocation appropriatePlace(dom::ContainerNode* overrideTarget = nullptr);
  dom::ContainerNode* contentsOf(dom::Element& element);
  RefPtr<dom::Element> createElementForToken(const Token& token, const AtomicString& localName, const AtomicString& ns,
                                             std::vector<dom::Attribute> attributes, dom::ContainerNode* intendedParent);
  void insertElementAt(const InsertionLocation& location, dom::Element& element);
  void insertNodeAt(const InsertionLocation& location, RefPtr<dom::Node> node, bool depthLimited);
  dom::Element* insertHTMLElement(const Token& token);
  dom::Element* insertHTMLElementNamed(const AtomicString& name);  // a start tag token with no attributes
  dom::Element* insertForeignElement(const Token& token, const AtomicString& localName, const AtomicString& ns, bool onlyAddToStack);
  void insertCharacters(std::u16string_view text);
  void flushPendingText();
  void insertComment(const Token& token, dom::ContainerNode* explicitParent = nullptr);
  void insertProcessingInstruction(const Token& token, dom::ContainerNode* explicitParent = nullptr);
  std::vector<dom::Attribute> htmlAttributes(const Token& token) const;
  void mergeAttributes(dom::Element& element, const Token& token);

  // --- dispatch -----------------------------------------------------------------------
  TreeBuilder::Result dispatch(Token& token);
  bool processInForeignContentNow(const Token& token) const;
  void processToken(Token& token);  // through the insertion mode (HTML content)
  void processUsing(InsertionMode mode, Token& token);
  // Characters: each returns how many leading characters it consumed; a
  // mode that switches and wants the rest reprocessed returns less.
  void processCharacters(std::u16string_view text, bool nul);
  size_t charactersInMode(InsertionMode mode, std::u16string_view text, bool nul);
  size_t charactersInBody(std::u16string_view text, bool nul);
  size_t charactersInForeignContent(std::u16string_view text, bool nul);
  void flushPendingTableText();

  // --- insertion modes (tree_builder_modes.cpp) ---------------------------------------------
  void initialMode(Token& t);
  void beforeHtmlMode(Token& t);
  void beforeHeadMode(Token& t);
  void inHeadMode(Token& t);
  void inHeadNoscriptMode(Token& t);
  void afterHeadMode(Token& t);
  void inBodyMode(Token& t);
  void inBodyStartTag(Token& t);
  void inBodyEndTag(Token& t);
  void anyOtherEndTagInBody(const Token& t);
  void textMode(Token& t);
  void inTableMode(Token& t);
  void inTableTextMode(Token& t);
  void inCaptionMode(Token& t);
  void inColumnGroupMode(Token& t);
  void inTableBodyMode(Token& t);
  void inRowMode(Token& t);
  void inCellMode(Token& t);
  void inTemplateMode(Token& t);
  void afterBodyMode(Token& t);
  void inFramesetMode(Token& t);
  void afterFramesetMode(Token& t);
  void afterAfterBodyMode(Token& t);
  void afterAfterFramesetMode(Token& t);
  void foreignContent(Token& t);
  void templateStartTag(Token& t);
  void templateEndTag(Token& t);
  void genericTextElement(Token& t, TokenizerState state);
  void closeCell();
  void stopParsing();
  void encodingFromMeta(dom::Element& meta);
  void scriptEndTagInSVG();

  // --- foreign content tables (tree_builder.cpp) --------------------------------------------
  static AtomicString adjustSVGTagName(const String& name);
  std::vector<dom::Attribute> foreignAttributes(const Token& token, Ns ns) const;

  InsertionMode& mode() { return b.mode_; }
  void setMode(InsertionMode m) { b.mode_ = m; }
};

// Name predicates shared by both files.
bool isSpecialHTML(const AtomicString& name);
bool hasImpliedEndTag(const AtomicString& name);
bool isASCIIWhitespaceChar(char16_t c);

}  // namespace web::html

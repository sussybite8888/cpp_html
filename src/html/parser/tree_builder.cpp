// TreeBuilder core (HTML §13.2.4, §13.2.6.1-§13.2.6.3, §13.2.6.5): the stack
// of open elements, the list of active formatting elements, insertion
// primitives, element creation, the adoption agency algorithm, the tree
// construction dispatcher and the rules for foreign content. The insertion
// modes are in tree_builder_modes.cpp.
#include <algorithm>
#include <unordered_set>

#include "base/string_utils.h"
#include "dom/custom_elements.h"
#include "dom/document_type.h"
#include "generated/dom/attribute_names.h"
#include "html/elements/html_element.h"
#include "html/parser/parser_hooks.h"
#include "html/parser/template_content.h"
#include "html/parser/tree_builder_impl.h"

namespace web::html {

namespace {

using NameSet = std::unordered_set<const StringImpl*>;

NameSet makeSet(std::initializer_list<const AtomicString*> names) {
  NameSet set;
  for (const AtomicString* n : names) set.insert(n->impl());
  return set;
}

const AtomicString& atom(const char* s) {
  // Names the generated tables do not intern (interned once, never freed).
  static std::unordered_map<std::string, AtomicString>* table = new std::unordered_map<std::string, AtomicString>();
  auto it = table->find(s);
  if (it == table->end()) it = table->emplace(s, AtomicString(s)).first;
  return it->second;
}

}  // namespace

// §13.2.4.3 "special" category (HTML namespace part).
bool isSpecialHTML(const AtomicString& name) {
  using namespace html_names;
  static const NameSet set = makeSet(
      {&kAddress, &kApplet, &kArea, &kArticle, &kAside, &kBase, &kBasefont, &kBgsound, &kBlockquote, &kBody, &kBr, &kButton,
       &kCaption, &kCenter, &kCol, &kColgroup, &kDd, &kDetails, &kDir, &kDiv, &kDl, &kDt, &kEmbed, &kFieldset, &kFigcaption,
       &kFigure, &kFooter, &kForm, &kFrame, &kFrameset, &kH1, &kH2, &kH3, &kH4, &kH5, &kH6, &kHead, &kHeader, &kHgroup, &kHr,
       &kHtml, &kIframe, &kImg, &kInput, &kKeygen, &kLi, &kLink, &kListing, &kMain, &kMarquee, &kMenu, &kMeta, &kNav,
       &kNoembed, &kNoframes, &kNoscript, &kObject, &kOl, &kP, &kParam, &kPlaintext, &kPre, &kScript, &kSearch, &kSection,
       &kSelect, &kSource, &kStyle, &kSummary, &kTable, &kTbody, &kTd, &kTemplate, &kTextarea, &kTfoot, &kTh, &kThead,
       &kTitle, &kTr, &kTrack, &kUl, &kWbr, &kXmp});
  return set.count(name.impl()) != 0;
}

// §13.2.6.3 "generate implied end tags".
bool hasImpliedEndTag(const AtomicString& name) {
  using namespace html_names;
  static const NameSet set = makeSet({&kDd, &kDt, &kLi, &kOptgroup, &kOption, &kP, &kRb, &kRp, &kRt, &kRtc});
  return set.count(name.impl()) != 0;
}

bool isASCIIWhitespaceChar(char16_t c) { return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' '; }

// --- OpenElementStack ----------------------------------------------------------------------------

void OpenElementStack::push(StackItem item) {
  int index = static_cast<int>(items_.size());
  mirror_.push_back(item.element);
  items_.push_back(std::move(item));
  indexAdd(items_.back(), index);
}

StackItem OpenElementStack::pop() {
  int index = static_cast<int>(items_.size()) - 1;
  indexRemoveTop(items_.back(), index);
  StackItem item = std::move(items_.back());
  items_.pop_back();
  mirror_.pop_back();
  return item;
}

// Every index list is sorted, so the positions >= `from` are a suffix of it.
// The lists that can hold such a position: the boundary lists, special_,
// html_ and the name lists of the items at `from` and above.
template <typename Fix>
void OpenElementStack::shiftFrom(size_t from, Fix fix) {
  for (auto& v : boundaries_) fix(v);
  fix(special_);
  fix(html_);
  std::vector<std::vector<int>*> lists;
  for (size_t j = from; j < items_.size(); ++j) {
    std::vector<int>* list = &namesOf(items_[j]);
    if (std::find(lists.begin(), lists.end(), list) == lists.end()) lists.push_back(list);
  }
  for (std::vector<int>* list : lists) fix(*list);
}

void OpenElementStack::removeAt(size_t i) {
  int at = static_cast<int>(i);
  // The entry at `at` goes; the positions above it move down by one.
  shiftFrom(i, [at](std::vector<int>& v) {
    size_t k = v.size();
    while (k > 0 && v[k - 1] >= at) --k;
    size_t w = k;
    for (size_t r = k; r < v.size(); ++r)
      if (v[r] != at) v[w++] = v[r] - 1;
    v.resize(w);
  });
  where_.erase(items_[i].element.get());
  for (size_t j = i + 1; j < items_.size(); ++j) where_[items_[j].element.get()] = static_cast<int>(j) - 1;
  items_.erase(items_.begin() + static_cast<long>(i));
  mirror_.erase(mirror_.begin() + static_cast<long>(i));
}

void OpenElementStack::insertAt(size_t i, StackItem item) {
  int at = static_cast<int>(i);
  // The positions at and above `at` move up by one.
  shiftFrom(i, [at](std::vector<int>& v) {
    for (size_t k = v.size(); k > 0 && v[k - 1] >= at; --k) ++v[k - 1];
  });
  for (size_t j = i; j < items_.size(); ++j) where_[items_[j].element.get()] = static_cast<int>(j) + 1;
  mirror_.insert(mirror_.begin() + static_cast<long>(i), item.element);
  items_.insert(items_.begin() + static_cast<long>(i), std::move(item));
  const StackItem& added = items_[i];
  auto place = [at](std::vector<int>& v) {
    auto it = v.end();
    while (it != v.begin() && *(it - 1) > at) --it;
    v.insert(it, at);
  };
  for (int s = 0; s < 4; ++s)
    if (added.flags & (1 << s)) place(boundaries_[s]);
  if (added.flags & kSpecial) place(special_);
  if (added.isHTML()) place(html_);
  place(namesOf(added));
  where_[added.element.get()] = at;
}

void OpenElementStack::replaceElementAt(size_t i, RefPtr<dom::Element> element) {
  where_.erase(items_[i].element.get());
  where_[element.get()] = static_cast<int>(i);
  items_[i].element = element;
  items_[i].contents = element.get();
  mirror_[i] = std::move(element);
}

void OpenElementStack::indexAdd(const StackItem& item, int index) {
  for (int s = 0; s < 4; ++s)
    if (item.flags & (1 << s)) boundaries_[s].push_back(index);
  if (item.flags & kSpecial) special_.push_back(index);
  if (item.isHTML()) html_.push_back(index);
  namesOf(item).push_back(index);
  where_[item.element.get()] = index;
}

void OpenElementStack::indexRemoveTop(const StackItem& item, int index) {
  for (int s = 0; s < 4; ++s)
    if (!boundaries_[s].empty() && boundaries_[s].back() == index) boundaries_[s].pop_back();
  if (!special_.empty() && special_.back() == index) special_.pop_back();
  std::vector<int>& names = namesOf(item);
  if (!names.empty() && names.back() == index) names.pop_back();
  if (item.isHTML() && !html_.empty() && html_.back() == index) html_.pop_back();
  where_.erase(item.element.get());
}

int OpenElementStack::indexOf(const dom::Element* e) const {
  auto it = where_.find(e);
  return it == where_.end() ? -1 : it->second;
}

int OpenElementStack::topmostBoundary(Scope scope) const {
  const auto& v = boundaries_[static_cast<int>(scope)];
  return v.empty() ? -1 : v.back();
}

int OpenElementStack::topmostHTML(const AtomicString& name) const {
  auto it = htmlNames_.find(name.impl());
  return it == htmlNames_.end() || it->second.empty() ? -1 : it->second.back();
}

int OpenElementStack::topmostForeign(const AtomicString& lowerName) const {
  auto it = foreignNames_.find(lowerName.impl());
  return it == foreignNames_.end() || it->second.empty() ? -1 : it->second.back();
}

int OpenElementStack::topmostSpecial() const { return special_.empty() ? -1 : special_.back(); }

int OpenElementStack::topmostHTMLElement() const { return html_.empty() ? -1 : html_.back(); }

// §13.2.4.3 "have an element in the specific scope": walking down from the
// current node, the target must be reached before (or at) a boundary.
bool OpenElementStack::inScope(const AtomicString& name, Scope scope) const {
  int target = topmostHTML(name);
  return target >= 0 && target >= topmostBoundary(scope);
}

bool OpenElementStack::elementInScope(const dom::Element* e, Scope scope) const {
  int target = indexOf(e);
  return target >= 0 && target >= topmostBoundary(scope);
}

// --- TreeBuilder ---------------------------------------------------------------------------------

TreeBuilder::Impl::Impl(TreeBuilder& builder, dom::Document& document)
    : b(builder), doc(document), opts(builder.options_), stack(builder.openElements_) {}

TreeBuilder::TreeBuilder(dom::Document& document, Tokenizer& tokenizer, const TreeBuilderOptions& options)
    : document_(&document), tokenizer_(&tokenizer), options_(options) {
  registerHTMLElements();
  ensureTemplateElementClass();
  impl_ = std::make_unique<Impl>(*this, document);
  tokenizer.setReportErrors(options.reportErrors);
  if (!options.fragment) return;
  // HTML §13.4 "parsing HTML fragments" steps 5-12 (the root is a detached
  // html element of the context's document, as in Blink, so no adoption is
  // needed afterwards).
  Impl& s = *impl_;
  fragmentRoot_ = document.createElement(dom::QualifiedName::html(html_names::kHtml), true);
  s.pushElement(fragmentRoot_, nullptr);
  dom::Element* context = options.contextElement;
  if (!context) {
    mode_ = InsertionMode::InBody;
    return;
  }
  s.context = s.makeItem(RefPtr<dom::Element>(context), nullptr);
  s.hasContext = true;
  if (context->isHTMLElement()) {
    const AtomicString& n = context->localName();
    using namespace html_names;
    if (n == kTitle || n == kTextarea)
      tokenizer.setState(TokenizerState::RCDATA);
    else if (n == kStyle || n == kXmp || n == kIframe || n == kNoembed || n == kNoframes)
      tokenizer.setState(TokenizerState::RAWTEXT);
    else if (n == kScript)
      tokenizer.setState(TokenizerState::ScriptData);
    else if (n == kNoscript)
      tokenizer.setState(options.scriptingEnabled ? TokenizerState::RAWTEXT : TokenizerState::Data);
    else if (n == kPlaintext)
      tokenizer.setState(TokenizerState::PLAINTEXT);
    if (n == kTemplate) s.templateModes.push_back(InsertionMode::InTemplate);
  }
  s.resetInsertionModeAppropriately();
  for (dom::Node* n = context; n; n = n->parentNode()) {
    if (n->isElementNode() && static_cast<dom::Element*>(n)->hasTagName(dom::QualifiedName::html(html_names::kForm))) {
      s.formElement = static_cast<dom::Element*>(n);
      break;
    }
  }
  tokenizer.setInForeignContent(adjustedCurrentNodeIsForeign());
}

TreeBuilder::~TreeBuilder() = default;

bool TreeBuilder::adjustedCurrentNodeIsForeign() const {
  if (impl_->stack.empty()) return false;
  return !impl_->adjustedCurrentNode().isHTML();
}

RefPtr<dom::Element> TreeBuilder::takeScriptToProcess() {
  RefPtr<dom::Element> s = std::move(scriptToProcess_);
  scriptToProcess_ = nullptr;
  return s;
}

TreeBuilder::Result TreeBuilder::processToken(Token& token) { return impl_->dispatch(token); }

void TreeBuilder::popAllOpenElements() {
  impl_->flushPendingText();
  while (!impl_->stack.empty()) impl_->popCurrent();
}

void TreeBuilder::Impl::error(const char* code) {
  if (!opts.reportErrors) return;
  ++b.errorCount_;
  if (b.errors_.size() < Tokenizer::kMaxRecordedErrors) b.errors_.push_back({code, 0, 0});
}

// --- stack helpers ------------------------------------------------------------------------------

// "The adjusted current node is the context element if the parser was
// created as part of the HTML fragment parsing algorithm and the stack of
// open elements has only one element in it; otherwise, the current node."
const StackItem& TreeBuilder::Impl::adjustedCurrentNode() const {
  if (hasContext && stack.size() == 1) return context;
  return stack.top();
}

StackItem TreeBuilder::Impl::makeItem(RefPtr<dom::Element> element, const Token* token) const {
  using namespace html_names;
  StackItem item;
  item.name = element->localName();
  item.contents = element.get();
  const AtomicString& ns = element->namespaceURI();
  item.ns = ns == ns_names::kHTML ? Ns::HTML : ns == ns_names::kSVG ? Ns::SVG : ns == ns_names::kMathML ? Ns::MathML : Ns::Other;
  item.lowerName = item.ns == Ns::HTML ? item.name : item.name.toLowerASCII();
  uint16_t f = 0;
  const AtomicString& n = item.name;
  if (item.ns == Ns::HTML) {
    if (n == kApplet || n == kCaption || n == kHtml || n == kTable || n == kTd || n == kTh || n == kMarquee || n == kObject ||
        n == kSelect || n == kTemplate)
      f |= kScopeDefault | kScopeListItem | kScopeButton;
    if (n == kOl || n == kUl) f |= kScopeListItem;
    if (n == kButton) f |= kScopeButton;
    if (n == kHtml || n == kTable || n == kTemplate) f |= kScopeTable;
    if (isSpecialHTML(n)) f |= kSpecial;
    if (n == kTemplate) {
      if (dom::DocumentFragment* content = templateContentOf(*element)) item.contents = content;
    }
  } else if (item.ns == Ns::MathML) {
    namespace m = mathml_names;
    bool text = n == m::kMi || n == m::kMo || n == m::kMn || n == m::kMs || n == m::kMtext;
    if (text) f |= kMathMLTextIntegrationPoint;
    if (text || n == m::kAnnotationXml) f |= kScopeDefault | kScopeListItem | kScopeButton | kSpecial;
    if (n == m::kAnnotationXml) {
      // An HTML integration point when its start tag token (or, for the
      // fragment context, the element) has encoding text/html or
      // application/xhtml+xml.
      String encoding;
      if (token) {
        if (const String* v = token->attribute(u"encoding")) encoding = *v;
      } else {
        encoding = element->getAttribute(dom::QualifiedName::attribute(atom("encoding"))).string();
      }
      if (encoding.equalsIgnoringASCIICase(u"text/html") || encoding.equalsIgnoringASCIICase(u"application/xhtml+xml"))
        f |= kHTMLIntegrationPoint;
    }
  } else if (item.ns == Ns::SVG) {
    if (n == svg_names::kForeignObject || n == svg_names::kDesc || n == svg_names::kTitle)
      f |= kScopeDefault | kScopeListItem | kScopeButton | kSpecial | kHTMLIntegrationPoint;
  }
  item.flags = f;
  item.element = std::move(element);
  if (token) {
    item.scriptLine = token->endLine;
    item.scriptColumn = token->endColumn;
  }
  return item;
}

void TreeBuilder::Impl::pushElement(RefPtr<dom::Element> element, const Token* token) { stack.push(makeItem(std::move(element), token)); }

void TreeBuilder::Impl::popCurrent() {
  flushPendingText();
  StackItem item = stack.pop();
  if (hasParserElementHooks()) notifyParserElementEvent(*item.element, ParserElementEvent::Popped, {});
}

void TreeBuilder::Impl::popUntilHTML(const AtomicString& name) {
  while (!stack.empty()) {
    bool match = stack.top().is(name);
    popCurrent();
    if (match) break;
  }
}

void TreeBuilder::Impl::popUntilOneOf(std::initializer_list<const AtomicString*> names) {
  while (!stack.empty()) {
    bool match = false;
    for (const AtomicString* n : names) match = match || stack.top().is(*n);
    popCurrent();
    if (match) break;
  }
}

void TreeBuilder::Impl::removeFromStack(dom::Element* element) {
  int i = stack.indexOf(element);
  if (i < 0) return;
  flushPendingText();
  RefPtr<dom::Element> keep(element);
  stack.removeAt(static_cast<size_t>(i));
  if (hasParserElementHooks()) notifyParserElementEvent(*keep, ParserElementEvent::Popped, {});
}

// §13.2.6.3 "generate implied end tags" (optionally excluding one name).
void TreeBuilder::Impl::generateImpliedEndTags(const AtomicString* except) {
  while (!stack.empty()) {
    const StackItem& top = stack.top();
    if (!top.isHTML() || !hasImpliedEndTag(top.name) || (except && top.name == *except)) return;
    popCurrent();
  }
}

// §13.2.6.3 "generate all implied end tags thoroughly".
void TreeBuilder::Impl::generateAllImpliedEndTagsThoroughly() {
  using namespace html_names;
  while (!stack.empty()) {
    const StackItem& top = stack.top();
    if (!top.isHTML()) return;
    const AtomicString& n = top.name;
    if (!hasImpliedEndTag(n) && n != kCaption && n != kColgroup && n != kTbody && n != kTd && n != kTfoot && n != kTh && n != kThead &&
        n != kTr)
      return;
    popCurrent();
  }
}

// "Clear the stack back to a table / table body / table row context".
void TreeBuilder::Impl::clearStackBackTo(std::initializer_list<const AtomicString*> names) {
  while (!stack.empty()) {
    for (const AtomicString* n : names)
      if (stack.top().is(*n)) return;
    if (stack.size() == 1) return;
    popCurrent();
  }
}

// §13.2.6.4.7 "close a p element".
void TreeBuilder::Impl::closePElement() {
  generateImpliedEndTags(&html_names::kP);
  if (!currentIs(html_names::kP)) error("unexpected-end-tag");
  popUntilHTML(html_names::kP);
}

// §13.2.4.1 "reset the insertion mode appropriately" (current standard: no
// select step).
void TreeBuilder::Impl::resetInsertionModeAppropriately() {
  using namespace html_names;
  for (int i = static_cast<int>(stack.size()) - 1; i >= 0; --i) {
    bool last = i == 0;
    const StackItem* node = &stack.at(static_cast<size_t>(i));
    if (last && hasContext) node = &context;
    if (node->isHTML()) {
      const AtomicString& n = node->name;
      if ((n == kTd || n == kTh) && !last) return setMode(InsertionMode::InCell);
      if (n == kTr) return setMode(InsertionMode::InRow);
      if (n == kTbody || n == kThead || n == kTfoot) return setMode(InsertionMode::InTableBody);
      if (n == kCaption) return setMode(InsertionMode::InCaption);
      if (n == kColgroup) return setMode(InsertionMode::InColumnGroup);
      if (n == kTable) return setMode(InsertionMode::InTable);
      if (n == kTemplate) return setMode(templateModes.empty() ? InsertionMode::InBody : templateModes.back());
      if (n == kHead && !last) return setMode(InsertionMode::InHead);
      if (n == kBody) return setMode(InsertionMode::InBody);
      if (n == kFrameset) return setMode(InsertionMode::InFrameset);
      if (n == kHtml) return setMode(headElement ? InsertionMode::AfterHead : InsertionMode::BeforeHead);
    }
    if (last) return setMode(InsertionMode::InBody);
  }
  setMode(InsertionMode::InBody);
}

// --- list of active formatting elements (§13.2.4.4) ---------------------------------------------

namespace {
bool sameAttributes(const std::vector<TokenAttribute>& a, const std::vector<TokenAttribute>& b) {
  if (a.size() != b.size()) return false;
  for (const TokenAttribute& x : a) {
    bool found = false;
    for (const TokenAttribute& y : b)
      if (x.name == y.name) {
        found = x.value == y.value;
        break;
      }
    if (!found) return false;
  }
  return true;
}
}  // namespace

// §13.2.4.4 "push onto the list of active formatting elements" with the
// Noah's Ark clause. Deliberate deviation (robustness): at most
// kMaxFormattingEntriesInScope entries follow the last marker (the earliest
// one goes), so this scan and reconstruction stay bounded when hostile input
// opens thousands of distinct formatting elements; Chrome keeps them all.
void TreeBuilder::Impl::pushFormatting(dom::Element* element, const Token& token) {
  AtomicString name(token.name);
  int count = 0, earliest = -1, scopeStart = 0;
  for (int i = static_cast<int>(formatting.size()) - 1; i >= 0; --i) {
    const FormattingEntry& e = formatting[static_cast<size_t>(i)];
    if (e.isMarker()) {
      scopeStart = i + 1;
      break;
    }
    if (e.name != name || e.attributes.size() != token.attributes.size()) continue;
    if (!sameAttributes(e.attributes, token.attributes)) continue;
    ++count;
    earliest = i;
  }
  if (count >= 3)
    formatting.erase(formatting.begin() + earliest);
  else if (formatting.size() - static_cast<size_t>(scopeStart) >= kMaxFormattingEntriesInScope)
    formatting.erase(formatting.begin() + scopeStart);
  formatting.push_back(FormattingEntry{RefPtr<dom::Element>(element), name, token.attributes});
}

void TreeBuilder::Impl::clearFormattingToLastMarker() {
  while (!formatting.empty()) {
    bool marker = formatting.back().isMarker();
    formatting.pop_back();
    if (marker) break;
  }
}

int TreeBuilder::Impl::formattingIndexOf(const dom::Element* e) const {
  for (int i = static_cast<int>(formatting.size()) - 1; i >= 0; --i)
    if (formatting[static_cast<size_t>(i)].element.get() == e) return i;
  return -1;
}

// §13.2.4.4 "reconstruct the active formatting elements".
//
// Deliberate deviation (robustness): distinct formatting elements that keep
// being closed make every reconstruction recreate all of them, so the
// element count grows with the square of the input (Chrome builds the same
// k(k+1)/2 elements for k "<div><b a=i>x</div>"). The elements created here
// are budgeted, 100000 plus 4 per token; past the budget a reconstruction
// that does not fit is skipped and the entries stay unopened. No realistic
// page comes near it.
void TreeBuilder::Impl::reconstructFormatting() {
  if (formatting.empty()) return;
  size_t last = formatting.size() - 1;
  if (formatting[last].isMarker() || stack.contains(formatting[last].element.get())) return;
  size_t i = last;
  while (i > 0 && !formatting[i - 1].isMarker() && !stack.contains(formatting[i - 1].element.get())) --i;
  size_t count = last - i + 1;
  if (reconstructed + count > kReconstructionBudget + 4 * tokensProcessed) return;
  reconstructed += count;
  for (; i <= last; ++i) {
    Token t;
    t.type = Token::Type::StartTag;
    t.name = formatting[i].name.string();
    t.attributes = formatting[i].attributes;
    dom::Element* el = insertHTMLElement(t);
    formatting[i].element = el;
  }
}

// §13.2.6.4.7 "adoption agency algorithm". Returns false when the caller
// must act as described in the "any other end tag" entry instead.
bool TreeBuilder::Impl::adoptionAgency(const Token& token) {
  AtomicString subject(token.name);
  // Step 2.
  if (currentIs(subject) && formattingIndexOf(stack.top().element.get()) < 0) {
    popCurrent();
    return true;
  }
  for (int outer = 0; outer < 8; ++outer) {
    // Step 4.3: the last formatting element named `subject` after the last marker.
    int fi = -1;
    for (int i = static_cast<int>(formatting.size()) - 1; i >= 0; --i) {
      const FormattingEntry& e = formatting[static_cast<size_t>(i)];
      if (e.isMarker()) break;
      if (e.name == subject) {
        fi = i;
        break;
      }
    }
    if (fi < 0) return false;
    RefPtr<dom::Element> formattingElement = formatting[static_cast<size_t>(fi)].element;
    int si = stack.indexOf(formattingElement.get());
    if (si < 0) {  // step 4.4
      error("adoption-agency-1.2");
      formatting.erase(formatting.begin() + fi);
      return true;
    }
    if (!stack.elementInScope(formattingElement.get(), Scope::Default)) {  // step 4.5
      error("adoption-agency-4.4");
      return true;
    }
    if (formattingElement != stack.top().element) error("adoption-agency-1.3");  // step 4.6
    // Step 4.7: the furthest block.
    int fbi = -1;
    for (size_t i = static_cast<size_t>(si) + 1; i < stack.size(); ++i)
      if (stack.at(i).flags & kSpecial) {
        fbi = static_cast<int>(i);
        break;
      }
    if (fbi < 0) {  // step 4.8
      while (static_cast<int>(stack.size()) > si) popCurrent();
      int now = formattingIndexOf(formattingElement.get());
      if (now >= 0) formatting.erase(formatting.begin() + now);
      return true;
    }
    flushPendingText();
    RefPtr<dom::Element> commonAncestor = stack.at(static_cast<size_t>(si) - 1).element;  // step 4.9
    RefPtr<dom::Element> furthestBlock = stack.at(static_cast<size_t>(fbi)).element;
    // Step 4.10: the bookmark either replaces the formatting element's entry
    // or follows a given (new) entry.
    RefPtr<dom::Element> bookmarkAfter;
    RefPtr<dom::Element> node = furthestBlock, lastNode = furthestBlock;
    int nodeIndex = fbi;
    for (int inner = 1;; ++inner) {  // step 4.13
      --nodeIndex;
      node = stack.at(static_cast<size_t>(nodeIndex)).element;
      if (node == formattingElement) break;
      int nodeFi = formattingIndexOf(node.get());
      if (inner > 3 && nodeFi >= 0) {
        formatting.erase(formatting.begin() + nodeFi);
        nodeFi = -1;
      }
      if (nodeFi < 0) {
        removeFromStack(node.get());
        continue;  // nodeIndex now refers to the element above the removed one
      }
      FormattingEntry& entry = formatting[static_cast<size_t>(nodeFi)];
      Token t;
      t.type = Token::Type::StartTag;
      t.name = entry.name.string();
      t.attributes = entry.attributes;
      RefPtr<dom::Element> created = createElementForToken(t, entry.name, ns_names::kHTML, htmlAttributes(t), commonAncestor.get());
      entry.element = created;
      stack.replaceElementAt(static_cast<size_t>(nodeIndex), created);
      node = created;
      if (lastNode == furthestBlock) bookmarkAfter = created;
      node->appendChildInternal(lastNode, opts.fragment);
      lastNode = node;
    }
    // Step 4.14.
    InsertionLocation location = appropriatePlace(commonAncestor.get());
    insertNodeAt(location, lastNode, false);
    // Steps 4.15-4.17.
    int fiNow = formattingIndexOf(formattingElement.get());
    FormattingEntry entryCopy = formatting[static_cast<size_t>(fiNow)];
    Token t;
    t.type = Token::Type::StartTag;
    t.name = entryCopy.name.string();
    t.attributes = entryCopy.attributes;
    RefPtr<dom::Element> created = createElementForToken(t, entryCopy.name, ns_names::kHTML, htmlAttributes(t), furthestBlock.get());
    std::vector<RefPtr<dom::Node>> children;
    for (dom::Node* c = furthestBlock->firstChild(); c; c = c->nextSibling()) children.push_back(c);
    for (RefPtr<dom::Node>& c : children) created->appendChildInternal(c, opts.fragment);
    furthestBlock->appendChildInternal(created, opts.fragment);
    // Step 4.18.
    FormattingEntry newEntry{created, entryCopy.name, entryCopy.attributes};
    if (!bookmarkAfter) {
      formatting[static_cast<size_t>(fiNow)] = std::move(newEntry);
    } else {
      formatting.erase(formatting.begin() + fiNow);
      int after = formattingIndexOf(bookmarkAfter.get());
      formatting.insert(formatting.begin() + (after + 1), std::move(newEntry));
    }
    // Step 4.19.
    removeFromStack(formattingElement.get());
    int fb = stack.indexOf(furthestBlock.get());
    stack.insertAt(static_cast<size_t>(fb) + 1, makeItem(created, nullptr));
  }
  return true;
}

// --- insertion (§13.2.6.1) ---------------------------------------------------------------------

dom::ContainerNode* TreeBuilder::Impl::contentsOf(dom::Element& element) {
  int i = stack.indexOf(&element);
  if (i >= 0) return stack.at(static_cast<size_t>(i)).contents;
  if (dom::DocumentFragment* content = templateContentOf(element)) return content;
  return &element;
}

// "The appropriate place for inserting a node", with foster parenting.
InsertionLocation TreeBuilder::Impl::appropriatePlace(dom::ContainerNode* overrideTarget) {
  using namespace html_names;
  InsertionLocation location;
  dom::ContainerNode* target = overrideTarget;
  const StackItem* targetItem = nullptr;
  if (!target) {
    targetItem = &stack.top();
    target = targetItem->element.get();
  } else if (target->isElementNode()) {
    int i = stack.indexOf(static_cast<dom::Element*>(target));
    if (i >= 0) targetItem = &stack.at(static_cast<size_t>(i));
  }
  bool tableLike = false;
  if (fosterParenting && target->isElementNode()) {
    const auto* e = static_cast<dom::Element*>(target);
    if (e->isHTMLElement()) {
      const AtomicString& n = e->localName();
      tableLike = n == kTable || n == kTbody || n == kTfoot || n == kThead || n == kTr;
    }
  }
  if (tableLike) {
    int lastTemplate = stack.topmostHTML(kTemplate);
    int lastTable = stack.topmostHTML(kTable);
    if (lastTemplate >= 0 && (lastTable < 0 || lastTemplate > lastTable)) {
      location.parent = stack.at(static_cast<size_t>(lastTemplate)).contents;
      return location;
    }
    if (lastTable < 0) {  // fragment case
      location.parent = stack.at(0).contents;
      return location;
    }
    dom::Element* table = stack.at(static_cast<size_t>(lastTable)).element.get();
    if (dom::ContainerNode* parent = table->parentNode()) {
      location.parent = parent;
      location.before = table;
      location.fostered = true;
      return location;
    }
    location.parent = stack.at(static_cast<size_t>(lastTable) - 1).contents;
    location.fostered = true;
    return location;
  }
  if (targetItem) {
    location.parent = targetItem->contents;
    location.target = targetItem->element.get();
  } else if (target->isElementNode()) {
    location.target = static_cast<dom::Element*>(target);
    location.parent = contentsOf(*location.target);
  } else {
    location.parent = target;
  }
  return location;
}

std::vector<dom::Attribute> TreeBuilder::Impl::htmlAttributes(const Token& token) const {
  std::vector<dom::Attribute> attrs;
  attrs.reserve(token.attributes.size());
  for (const TokenAttribute& a : token.attributes) attrs.push_back({dom::QualifiedName::attribute(AtomicString(a.name)), AtomicString(a.value)});
  return attrs;
}

namespace {
bool isFormAssociated(const AtomicString& n) {
  using namespace html_names;
  return n == kButton || n == kFieldset || n == kInput || n == kObject || n == kOutput || n == kSelect || n == kTextarea || n == kImg;
}
}  // namespace

// §13.2.6.1 "create an element for a token".
RefPtr<dom::Element> TreeBuilder::Impl::createElementForToken(const Token& token, const AtomicString& localName, const AtomicString& ns,
                                                              std::vector<dom::Attribute> attributes,
                                                              dom::ContainerNode* intendedParent) {
  flushPendingText();
  dom::Document& document = intendedParent ? intendedParent->document() : doc;
  AtomicString isValue;
  for (const dom::Attribute& a : attributes)
    if (a.name.namespaceURI().isNull() && a.name.localName() == attr_names::kIs) isValue = a.value;
  dom::CustomElementDefinition* definition = nullptr;
  if (dom::CustomElementRegistry* registry = document.customElementRegistry())
    definition = registry->lookup(ns, localName, isValue);
  bool willExecuteScript = definition && !opts.fragment;
  dom::QualifiedName qname(AtomicString::null(), localName, ns);
  RefPtr<dom::Element> element;
  if (willExecuteScript) {
    // Steps 9-12: synchronous custom element construction.
    document.incrementThrowOnDynamicMarkupInsertionCounter();
    if (opts.client) opts.client->microtaskCheckpointIfIdle();
    {
      dom::CEReactionsScope reactions;
      element = document.createElement(qname, false, isValue, true);
      element->setCreatedByParser(true);
      for (const dom::Attribute& a : attributes) element->setAttribute(a.name, a.value);
    }
    document.decrementThrowOnDynamicMarkupInsertionCounter();
  } else {
    element = document.createElement(qname, true, isValue, false);
    element->parserSetAttributes(std::move(attributes));
  }
  // Step 13: xmlns / xmlns:xlink values.
  if (opts.reportErrors && ns != ns_names::kHTML) {
    const AtomicString& xmlns = element->getAttribute(dom::QualifiedName(AtomicString::null(), atom("xmlns"), ns_names::kXMLNS));
    if (!xmlns.isNull() && xmlns != ns) error("xmlns-attribute-mismatch");
  }
  // Steps 14-15 through the element packages' hooks.
  if (hasParserElementHooks()) {
    ParserElementEventInfo info;
    info.fragmentParsing = opts.fragment;
    if (formElement && !opts.fragment && ns == ns_names::kHTML && isFormAssociated(localName) && !hasTemplateOnStack() &&
        (localName == html_names::kImg || !element->hasAttribute(dom::QualifiedName::attribute(attr_names::kForm))) &&
        intendedParent && intendedParent->getRootNode() == formElement->getRootNode())
      info.formElementPointer = formElement.get();
    notifyParserElementEvent(*element, ParserElementEvent::Created, info);
  }
  (void)token;
  return element;
}

// Inserts `node` at `location`, applying Blink's depth limit to nodes the
// parser attaches (elements, comments, processing instructions).
void TreeBuilder::Impl::insertNodeAt(const InsertionLocation& location, RefPtr<dom::Node> node, bool depthLimited) {
  flushPendingText();
  dom::ContainerNode* parent = location.parent;
  dom::Node* before = location.before;
  if (!parent) return;
  // Blink's AttachLater: past the depth limit the node goes to the parent of
  // the element it was meant for (for a template element its own parent, not
  // its contents' parent, which does not exist), when that element has one.
  if (depthLimited && !location.fostered && stack.size() > kMaximumDOMTreeDepth) {
    dom::Node* meantFor = location.target ? static_cast<dom::Node*>(location.target) : parent;
    if (dom::ContainerNode* up = meantFor->parentNode()) {
      parent = up->isElementNode() ? contentsOf(*static_cast<dom::Element*>(up)) : up;
      before = nullptr;
    }
  }
  if (before && before->parentNode() != parent) before = nullptr;
  if (parent->isDocumentNode()) {
    // "If it is not possible to insert element at the adjusted insertion
    // location, abort these steps": a document holds one element.
    auto* document = static_cast<dom::Document*>(parent);
    if (node->isElementNode() && document->documentElement()) return;
    if (node->isTextNode()) return;
    if (node->isDocumentTypeNode() && (document->doctype() || document->documentElement())) return;
  }
  if (node->isElementNode() && !opts.fragment) {
    dom::CEReactionsScope reactions;
    parent->insertBeforeInternal(std::move(node), before, false);
    return;
  }
  parent->insertBeforeInternal(std::move(node), before, opts.fragment);
}

void TreeBuilder::Impl::insertElementAt(const InsertionLocation& location, dom::Element& element) {
  insertNodeAt(location, RefPtr<dom::Node>(&element), true);
}

// "Insert a foreign element" (also "insert an HTML element").
dom::Element* TreeBuilder::Impl::insertForeignElement(const Token& token, const AtomicString& localName, const AtomicString& ns,
                                                      bool onlyAddToStack) {
  InsertionLocation location = appropriatePlace();
  Ns kind = ns == ns_names::kHTML ? Ns::HTML : ns == ns_names::kSVG ? Ns::SVG : ns == ns_names::kMathML ? Ns::MathML : Ns::Other;
  std::vector<dom::Attribute> attrs = kind == Ns::HTML ? htmlAttributes(token) : foreignAttributes(token, kind);
  RefPtr<dom::Element> element = createElementForToken(token, localName, ns, std::move(attrs), location.parent);
  // Element creation may have run script (custom element constructors):
  // compute the insertion location again.
  location = appropriatePlace();
  if (!onlyAddToStack) insertElementAt(location, *element);
  pushElement(element, &token);
  return element.get();
}

dom::Element* TreeBuilder::Impl::insertHTMLElement(const Token& token) {
  return insertForeignElement(token, AtomicString(token.name), ns_names::kHTML, false);
}

dom::Element* TreeBuilder::Impl::insertHTMLElementNamed(const AtomicString& name) {
  Token t;
  t.type = Token::Type::StartTag;
  t.name = name.string();
  return insertHTMLElement(t);
}

// "Insert a character" for a run of characters (buffered until the next
// mutation; consecutive runs at one location become one Text node).
void TreeBuilder::Impl::insertCharacters(std::u16string_view text) {
  if (text.empty() || stack.empty()) return;
  InsertionLocation location = appropriatePlace();
  if (!location.parent || location.parent->isDocumentNode()) return;
  if (!pendingText.empty() && (pendingLocation.parent != location.parent || pendingLocation.before != location.before)) flushPendingText();
  pendingLocation = location;
  pendingText.append(text);
}

void TreeBuilder::Impl::flushPendingText() {
  if (pendingText.empty()) return;
  std::u16string text;
  text.swap(pendingText);
  dom::ContainerNode* parent = pendingLocation.parent;
  dom::Node* before = pendingLocation.before;
  pendingLocation = InsertionLocation{};
  if (!parent) return;
  if (before && before->parentNode() != parent) before = nullptr;
  dom::Node* previous = before ? before->previousSibling() : parent->lastChild();
  if (previous && previous->nodeType() == dom::NodeType::Text) {
    auto* textNode = static_cast<dom::Text*>(previous);
    if (opts.fragment)
      textNode->parserAppendData(StringView(text));
    else
      textNode->appendData(String(StringView(text)));
    return;
  }
  parent->insertBeforeInternal(dom::Text::create(parent->document(), String(StringView(text))), before, opts.fragment);
}

void TreeBuilder::Impl::insertComment(const Token& token, dom::ContainerNode* explicitParent) {
  InsertionLocation location;
  if (explicitParent)
    location.parent = explicitParent;
  else
    location = appropriatePlace();
  if (!location.parent) return;
  insertNodeAt(location, dom::Comment::create(location.parent->document(), token.name), true);
}

void TreeBuilder::Impl::insertProcessingInstruction(const Token& token, dom::ContainerNode* explicitParent) {
  InsertionLocation location;
  if (explicitParent)
    location.parent = explicitParent;
  else
    location = appropriatePlace();
  if (!location.parent) return;
  insertNodeAt(location, dom::ProcessingInstruction::create(location.parent->document(), token.name, token.data), true);
}

// "Add the attribute to the element if it doesn't already have it" (html, body).
void TreeBuilder::Impl::mergeAttributes(dom::Element& element, const Token& token) {
  for (const TokenAttribute& a : token.attributes) {
    dom::QualifiedName name = dom::QualifiedName::attribute(AtomicString(a.name));
    if (!element.hasAttribute(name)) element.setAttribute(name, AtomicString(a.value));
  }
}

// --- foreign content tables (§13.2.6.5) ------------------------------------------------------------

AtomicString TreeBuilder::Impl::adjustSVGTagName(const String& name) {
  static const char* const kNames[][2] = {
      {"altglyph", "altGlyph"},           {"altglyphdef", "altGlyphDef"},           {"altglyphitem", "altGlyphItem"},
      {"animatecolor", "animateColor"},   {"animatemotion", "animateMotion"},       {"animatetransform", "animateTransform"},
      {"clippath", "clipPath"},           {"feblend", "feBlend"},                   {"fecolormatrix", "feColorMatrix"},
      {"fecomponenttransfer", "feComponentTransfer"}, {"fecomposite", "feComposite"}, {"feconvolvematrix", "feConvolveMatrix"},
      {"fediffuselighting", "feDiffuseLighting"}, {"fedisplacementmap", "feDisplacementMap"}, {"fedistantlight", "feDistantLight"},
      {"fedropshadow", "feDropShadow"},   {"feflood", "feFlood"},                   {"fefunca", "feFuncA"},
      {"fefuncb", "feFuncB"},             {"fefuncg", "feFuncG"},                   {"fefuncr", "feFuncR"},
      {"fegaussianblur", "feGaussianBlur"}, {"feimage", "feImage"},                 {"femerge", "feMerge"},
      {"femergenode", "feMergeNode"},     {"femorphology", "feMorphology"},         {"feoffset", "feOffset"},
      {"fepointlight", "fePointLight"},   {"fespecularlighting", "feSpecularLighting"}, {"fespotlight", "feSpotLight"},
      {"fetile", "feTile"},               {"feturbulence", "feTurbulence"},         {"foreignobject", "foreignObject"},
      {"glyphref", "glyphRef"},           {"lineargradient", "linearGradient"},     {"radialgradient", "radialGradient"},
      {"textpath", "textPath"}};
  static const auto* table = [] {
    auto* m = new std::unordered_map<const StringImpl*, AtomicString>();
    for (const auto& row : kNames) m->emplace(AtomicString(row[0]).impl(), AtomicString(row[1]));
    return m;
  }();
  AtomicString atomName(name);
  auto it = table->find(atomName.impl());
  return it == table->end() ? atomName : it->second;
}

// "Adjust SVG attributes" / "adjust MathML attributes" + "adjust foreign attributes".
std::vector<dom::Attribute> TreeBuilder::Impl::foreignAttributes(const Token& token, Ns ns) const {
  static const char* const kSVGAttributes[][2] = {
      {"attributename", "attributeName"}, {"attributetype", "attributeType"}, {"basefrequency", "baseFrequency"},
      {"baseprofile", "baseProfile"}, {"calcmode", "calcMode"}, {"clippathunits", "clipPathUnits"},
      {"diffuseconstant", "diffuseConstant"}, {"edgemode", "edgeMode"}, {"filterunits", "filterUnits"},
      {"glyphref", "glyphRef"}, {"gradienttransform", "gradientTransform"}, {"gradientunits", "gradientUnits"},
      {"kernelmatrix", "kernelMatrix"}, {"kernelunitlength", "kernelUnitLength"}, {"keypoints", "keyPoints"},
      {"keysplines", "keySplines"}, {"keytimes", "keyTimes"}, {"lengthadjust", "lengthAdjust"},
      {"limitingconeangle", "limitingConeAngle"}, {"markerheight", "markerHeight"}, {"markerunits", "markerUnits"},
      {"markerwidth", "markerWidth"}, {"maskcontentunits", "maskContentUnits"}, {"maskunits", "maskUnits"},
      {"numoctaves", "numOctaves"}, {"pathlength", "pathLength"}, {"patterncontentunits", "patternContentUnits"},
      {"patterntransform", "patternTransform"}, {"patternunits", "patternUnits"}, {"pointsatx", "pointsAtX"},
      {"pointsaty", "pointsAtY"}, {"pointsatz", "pointsAtZ"}, {"preservealpha", "preserveAlpha"},
      {"preserveaspectratio", "preserveAspectRatio"}, {"primitiveunits", "primitiveUnits"}, {"refx", "refX"},
      {"refy", "refY"}, {"repeatcount", "repeatCount"}, {"repeatdur", "repeatDur"},
      {"requiredextensions", "requiredExtensions"}, {"requiredfeatures", "requiredFeatures"},
      {"specularconstant", "specularConstant"}, {"specularexponent", "specularExponent"}, {"spreadmethod", "spreadMethod"},
      {"startoffset", "startOffset"}, {"stddeviation", "stdDeviation"}, {"stitchtiles", "stitchTiles"},
      {"surfacescale", "surfaceScale"}, {"systemlanguage", "systemLanguage"}, {"tablevalues", "tableValues"},
      {"targetx", "targetX"}, {"targety", "targetY"}, {"textlength", "textLength"}, {"viewbox", "viewBox"},
      {"viewtarget", "viewTarget"}, {"xchannelselector", "xChannelSelector"}, {"ychannelselector", "yChannelSelector"},
      {"zoomandpan", "zoomAndPan"}};
  struct Foreign {
    const char* name;
    const char* prefix;
    const char* local;
    const AtomicString* ns;
  };
  static const Foreign kForeign[] = {
      {"xlink:actuate", "xlink", "actuate", &ns_names::kXLink}, {"xlink:arcrole", "xlink", "arcrole", &ns_names::kXLink},
      {"xlink:href", "xlink", "href", &ns_names::kXLink},       {"xlink:role", "xlink", "role", &ns_names::kXLink},
      {"xlink:show", "xlink", "show", &ns_names::kXLink},       {"xlink:title", "xlink", "title", &ns_names::kXLink},
      {"xlink:type", "xlink", "type", &ns_names::kXLink},       {"xml:lang", "xml", "lang", &ns_names::kXML},
      {"xml:space", "xml", "space", &ns_names::kXML},           {"xmlns", nullptr, "xmlns", &ns_names::kXMLNS},
      {"xmlns:xlink", "xmlns", "xlink", &ns_names::kXMLNS}};
  static const auto* svgTable = [] {
    auto* m = new std::unordered_map<const StringImpl*, AtomicString>();
    for (const auto& row : kSVGAttributes) m->emplace(AtomicString(row[0]).impl(), AtomicString(row[1]));
    return m;
  }();
  static const auto* foreignTable = [] {
    auto* m = new std::unordered_map<const StringImpl*, dom::QualifiedName>();
    for (const Foreign& f : kForeign)
      m->emplace(AtomicString(f.name).impl(), dom::QualifiedName(f.prefix ? AtomicString(f.prefix) : AtomicString::null(), AtomicString(f.local), *f.ns));
    return m;
  }();
  std::vector<dom::Attribute> attrs;
  attrs.reserve(token.attributes.size());
  for (const TokenAttribute& a : token.attributes) {
    AtomicString name(a.name);
    auto f = foreignTable->find(name.impl());
    if (f != foreignTable->end()) {
      attrs.push_back({f->second, AtomicString(a.value)});
      continue;
    }
    if (ns == Ns::SVG) {
      auto s = svgTable->find(name.impl());
      if (s != svgTable->end()) name = s->second;
    } else if (ns == Ns::MathML && name == "definitionurl") {
      name = atom("definitionURL");
    }
    attrs.push_back({dom::QualifiedName::attribute(name), AtomicString(a.value)});
  }
  return attrs;
}

// --- the tree construction dispatcher (§13.2.6) ----------------------------------------------------

bool TreeBuilder::Impl::processInForeignContentNow(const Token& token) const {
  if (stack.empty()) return false;
  const StackItem& acn = adjustedCurrentNode();
  if (acn.isHTML()) return false;
  if (token.type == Token::Type::EndOfFile) return false;
  if (acn.flags & kMathMLTextIntegrationPoint) {
    if (token.type == Token::Type::StartTag && token.name != "mglyph" && token.name != "malignmark") return false;
    if (token.type == Token::Type::Character) return false;
  }
  if (acn.ns == Ns::MathML && acn.name == mathml_names::kAnnotationXml && token.type == Token::Type::StartTag && token.name == "svg")
    return false;
  if ((acn.flags & kHTMLIntegrationPoint) && (token.type == Token::Type::StartTag || token.type == Token::Type::Character)) return false;
  return true;
}

TreeBuilder::Result TreeBuilder::Impl::dispatch(Token& token) {
  if (b.finished_) return Result::Finished;
  if (token.type == Token::Type::NeedMoreInput) {
    flushPendingText();
    return Result::NeedMoreInput;
  }
  ++tokensProcessed;
  // "If the next token is a U+000A LINE FEED (LF) character token, then
  // ignore that token" (pre, listing, textarea).
  if (skipNextNewline) {
    skipNextNewline = false;
    if (token.type == Token::Type::Character && !token.hasNull && !token.characters.isEmpty() && token.characters[0] == '\n') {
      if (token.characters.length() == 1) return Result::Continue;
      token.characters = token.characters.substring(1);
    }
  }
  if (token.type == Token::Type::Character) {
    processCharacters(token.characters.view(), token.hasNull);
  } else if (processInForeignContentNow(token)) {
    foreignContent(token);
  } else {
    processToken(token);
    // §13.2.6.4.18: end-of-file closes the open templates one per pass.
    while (reprocessEndOfFile && !b.finished_) {
      reprocessEndOfFile = false;
      processToken(token);
    }
  }
  if (token.type == Token::Type::StartTag && token.selfClosing && !token.selfClosingAcknowledged)
    error("non-void-html-element-start-tag-with-trailing-solidus");
  b.tokenizer_->setInForeignContent(b.adjustedCurrentNodeIsForeign());
  if (b.scriptToProcess_) {
    flushPendingText();
    return Result::PausedForScript;
  }
  if (b.finished_) {
    flushPendingText();
    return Result::Finished;
  }
  return Result::Continue;
}

void TreeBuilder::Impl::processCharacters(std::u16string_view text, bool nul) {
  int stalls = 0;
  while (!text.empty() && !b.finished_) {
    bool foreign = false;
    if (!stack.empty()) {
      const StackItem& acn = adjustedCurrentNode();
      foreign = !acn.isHTML() && !(acn.flags & (kMathMLTextIntegrationPoint | kHTMLIntegrationPoint));
    }
    size_t n = foreign ? charactersInForeignContent(text, nul) : charactersInMode(b.mode_, text, nul);
    if (n == 0) {
      // A mode switched and reprocesses the rest; guard against a cycle.
      if (++stalls > 16) n = 1;
    } else {
      stalls = 0;
    }
    text.remove_prefix(std::min(n, text.size()));
  }
}

// §13.2.6.5 rules for parsing tokens in foreign content (character tokens).
size_t TreeBuilder::Impl::charactersInForeignContent(std::u16string_view text, bool nul) {
  if (nul) {
    error("unexpected-null-character");
    std::u16string replacement(text.size(), 0xFFFD);
    insertCharacters(replacement);
    return text.size();
  }
  insertCharacters(text);
  for (char16_t c : text)
    if (!isASCIIWhitespaceChar(c)) {
      framesetOk = false;
      break;
    }
  return text.size();
}

// §13.2.6.5 rules for parsing tokens in foreign content (other tokens).
void TreeBuilder::Impl::foreignContent(Token& t) {
  using namespace html_names;
  switch (t.type) {
    case Token::Type::Comment:
      insertComment(t);
      return;
    case Token::Type::ProcessingInstruction:
      insertProcessingInstruction(t);
      return;
    case Token::Type::DOCTYPE:
      error("unexpected-doctype");
      return;
    case Token::Type::StartTag:
    case Token::Type::EndTag: {
      AtomicString name(t.name);
      bool breakout = false;
      if (t.type == Token::Type::StartTag) {
        static const NameSet kBreakout = makeSet({&kB, &kBig, &kBlockquote, &kBody, &kBr, &kCenter, &kCode, &kDd, &kDiv, &kDl, &kDt,
                                                  &kEm, &kEmbed, &kH1, &kH2, &kH3, &kH4, &kH5, &kH6, &kHead, &kHr, &kI, &kImg,
                                                  &kLi, &kListing, &kMenu, &kMeta, &kNobr, &kOl, &kP, &kPre, &kRuby, &kS, &kSmall,
                                                  &kSpan, &kStrong, &kStrike, &kSub, &kSup, &kTable, &kTt, &kU, &kUl, &kVar});
        breakout = kBreakout.count(name.impl()) ||
                   (name == kFont && (t.attribute(u"color") || t.attribute(u"face") || t.attribute(u"size")));
      } else {
        breakout = name == kBr || name == kP;
      }
      if (breakout) {
        error("unexpected-html-element-in-foreign-content");
        while (!stack.empty()) {
          const StackItem& top = stack.top();
          if (top.isHTML() || (top.flags & (kMathMLTextIntegrationPoint | kHTMLIntegrationPoint))) break;
          popCurrent();
        }
        processToken(t);
        return;
      }
      if (t.type == Token::Type::StartTag) {
        // "Any other start tag".
        const StackItem& acn = adjustedCurrentNode();
        Ns ns = acn.ns;
        AtomicString localName = ns == Ns::SVG ? adjustSVGTagName(t.name) : name;
        const AtomicString& uri = ns == Ns::SVG ? ns_names::kSVG : ns == Ns::MathML ? ns_names::kMathML : acn.element->namespaceURI();
        insertForeignElement(t, localName, uri, false);
        if (t.selfClosing) {
          t.selfClosingAcknowledged = true;
          if (localName == svg_names::kScript && stack.top().ns == Ns::SVG)
            scriptEndTagInSVG();
          else
            popCurrent();
        }
        return;
      }
      // End tags.
      if (name == svg_names::kScript && !stack.empty() && stack.top().ns == Ns::SVG && stack.top().name == svg_names::kScript) {
        scriptEndTagInSVG();
        return;
      }
      // "Any other end tag".
      if (stack.top().lowerName != name) error("unexpected-end-tag");
      if (stack.size() == 1) return;  // fragment case
      int foreignMatch = stack.topmostForeign(name);
      int html = stack.topmostHTMLElement();
      if (foreignMatch > html && foreignMatch > 0) {
        while (static_cast<int>(stack.size()) > foreignMatch) popCurrent();
        return;
      }
      processToken(t);
      return;
    }
    default:
      processToken(t);
      return;
  }
}

// SVG "script" end tag (§13.2.6.5): pop it; the driver processes it with
// the insertion point and script nesting level set (the parser pause flag
// keeps writes from re-entering the parser).
void TreeBuilder::Impl::scriptEndTagInSVG() {
  RefPtr<dom::Element> script = stack.top().element;
  popCurrent();
  if (opts.executeScripts && svgScriptProcessor()) {
    b.scriptToProcess_ = script;
    b.scriptIsSVG_ = true;
  }
}

}  // namespace web::html

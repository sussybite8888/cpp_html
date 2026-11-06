// dom::SelectorEngine implementation (DOM §4.2.6 "scope-match a selectors string", Selectors 4 §17): an LRU cache of
// compiled selector lists and fast paths for #id (the tree scope's id map), single class, single tag and the universal
// selector; everything else walks the root's descendants in tree order with the ancestor filter of style.md §6.
#include "style/selector/selector_query.h"

#include <algorithm>
#include <list>
#include <unordered_map>

#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/invalidation/style_invalidator.h"
#include "style/selector/selector_checker.h"
#include "style/selector/selector_internal.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

using css::Combinator;
using css::SelectorMatch;
using Shape = CompiledSelectorList::Shape;

constexpr size_t kCacheCapacity = 256;  // Blink's SelectorQueryCache keeps as many

// A process-wide LRU: selector lists hold no reference to a document. One per parser mode, which is all a list
// depends on. Never destroyed (main thread only).
class CompileCache {
 public:
  RefPtr<dom::SelectorEngine::Compiled> find(const String& text, bool quirks) {
    Slot& slot = slots_[quirks ? 1 : 0];
    auto it = slot.index.find(text);
    if (it == slot.index.end()) return nullptr;
    slot.order.splice(slot.order.begin(), slot.order, it->second);
    return it->second->second;
  }
  void add(const String& text, bool quirks, RefPtr<dom::SelectorEngine::Compiled> compiled) {
    Slot& slot = slots_[quirks ? 1 : 0];
    slot.order.emplace_front(text, std::move(compiled));
    slot.index[text] = slot.order.begin();
    if (slot.order.size() > kCacheCapacity) {
      slot.index.erase(slot.order.back().first);
      slot.order.pop_back();
    }
  }

 private:
  struct Slot {
    std::list<std::pair<String, RefPtr<dom::SelectorEngine::Compiled>>> order;  // most recent first
    std::unordered_map<String, decltype(order)::iterator> index;
  };
  Slot slots_[2];
};

CompileCache& compileCache() {
  static CompileCache* cache = new CompileCache();
  return *cache;
}

RefPtr<dom::SelectorEngine::Compiled> compileSelectors(const String& selectors, const dom::Document& document, ExceptionState& es) {
  const bool quirks = document.inQuirksMode();
  if (RefPtr<dom::SelectorEngine::Compiled> cached = compileCache().find(selectors, quirks)) return cached;
  RefPtr<const css::SelectorList> list = parseSelectorsForQuery(selectors, document);
  if (!list) {
    StringBuilder message;
    message.append("'");
    message.append(selectors);
    message.append("' is not a valid selector.");
    es.throwDOMException(DOMExceptionCode::SyntaxError, message.releaseString());
    return nullptr;
  }
  RefPtr<dom::SelectorEngine::Compiled> compiled = makeRef<CompiledSelectorList>(std::move(list));
  compileCache().add(selectors, quirks, compiled);
  return compiled;
}

bool matchesCompiled(const dom::SelectorEngine::Compiled& compiled, dom::Element& element, const dom::Node* scope) {
  MatchContext ctx;
  ctx.forQuery = true;
  ctx.scope = scope && scope->isElementNode() ? static_cast<const dom::Element*>(scope) : nullptr;
  ctx.sheetScope = &(scope ? scope->treeScope() : element.treeScope());
  return SelectorChecker::matchList(static_cast<const CompiledSelectorList&>(compiled).list(), element, ctx);
}

// DOM §4.2.6: the matching descendants of `root` in tree order. Selectors see the whole tree, `root` only limits the
// results and names :scope.
class QueryRun {
 public:
  QueryRun(const CompiledSelectorList& compiled, dom::ContainerNode& root, std::vector<dom::Element*>& out, bool firstOnly)
      : compiled_(compiled), root_(root), out_(out), firstOnly_(firstOnly), quirks_(root.document().inQuirksMode()),
        html_(root.document().isHTMLDocument()) {}

  void run() {
    if (compiled_.shape() == Shape::Id && !quirks_ && inTreeScopeMap()) return runId();
    if (!compiled_.ancestorId().isNull() && !quirks_ && inTreeScopeMap() && narrowToAncestorId()) return;
    walk(root_);
  }

 private:
  bool inTreeScopeMap() const { return root_.isConnected() || root_.isInShadowTree() || root_.isShadowRoot(); }
  bool coversWholeScope() const { return root_.isDocumentNode() || root_.isShadowRoot(); }

  // Selectors 4 §6.7 fast path: the tree scope's list is in tree order.
  void runId() {
    const std::vector<dom::Element*>* elements = root_.treeScope().elementsById(compiled_.key());
    if (!elements) return;
    for (dom::Element* e : *elements) {
      if (!coversWholeScope() && (e == static_cast<dom::Node*>(&root_) || !root_.contains(e))) continue;
      out_.push_back(e);
      if (firstOnly_) return;
    }
  }

  // Every match of `#x .y` is below the one element with id x; several elements with the id take the general walk.
  bool narrowToAncestorId() {
    dom::TreeScope& scope = root_.treeScope();
    if (scope.containsMultipleElementsWithId(compiled_.ancestorId())) return false;
    dom::Element* ancestor = scope.getElementById(compiled_.ancestorId());
    if (!ancestor) return true;  // no such element, no match
    if (ancestor->contains(&root_)) return false;  // the root is inside it: nothing to narrow
    if (coversWholeScope() || root_.contains(ancestor)) walk(*ancestor);
    return true;
  }

  void walk(dom::ContainerNode& within) {
    switch (compiled_.shape()) {
      case Shape::Universal:
        for (dom::Element* e = dom::ElementTraversal::firstWithin(within); e; e = dom::ElementTraversal::next(*e, &within)) {
          out_.push_back(e);
          if (firstOnly_) return;
        }
        return;
      case Shape::Class:
        if (!quirks_) {
          for (dom::Element* e = dom::ElementTraversal::firstWithin(within); e; e = dom::ElementTraversal::next(*e, &within)) {
            if (!e->hasAttributes()) continue;
            const auto& classes = e->classNames();
            if (std::find(classes.begin(), classes.end(), compiled_.key()) == classes.end()) continue;
            out_.push_back(e);
            if (firstOnly_) return;
          }
          return;
        }
        break;
      case Shape::Tag:
        for (dom::Element* e = dom::ElementTraversal::firstWithin(within); e; e = dom::ElementTraversal::next(*e, &within)) {
          if (html_ && !e->isHTMLElement() ? !e->localName().equalsIgnoringASCIICase(compiled_.key().view())
                                           : !(e->localName() == (html_ ? compiled_.lowerKey() : compiled_.key()))) {
            continue;
          }
          out_.push_back(e);
          if (firstOnly_) return;
        }
        return;
      default: break;
    }
    SelectorCaches caches;
    MatchContext ctx;
    ctx.forQuery = true;
    ctx.caches = &caches;
    ctx.scope = root_.isElementNode() ? static_cast<const dom::Element*>(static_cast<dom::Node*>(&root_)) : nullptr;
    ctx.sheetScope = &root_.treeScope();
    const css::SelectorList& list = compiled_.list();
    dom::Element* first = dom::ElementTraversal::firstWithin(within);
    if (!first) return;
    selector_internal::Matcher matcher(ctx, *first);
    for (dom::Element* e = first; e; e = dom::ElementTraversal::next(*e, &within)) {
      for (size_t i = 0; i < list.size(); ++i) {
        if (!matcher.matchSelector(list.at(i), *e)) continue;
        out_.push_back(e);
        if (firstOnly_) return;
        break;
      }
    }
  }

  const CompiledSelectorList& compiled_;
  dom::ContainerNode& root_;
  std::vector<dom::Element*>& out_;
  const bool firstOnly_, quirks_, html_;
};

void queryCompiled(const dom::SelectorEngine::Compiled& compiled, dom::ContainerNode& root, std::vector<dom::Element*>& out, bool firstOnly) {
  QueryRun(static_cast<const CompiledSelectorList&>(compiled), root, out, firstOnly).run();
}

class SharedEngine final : public dom::SelectorEngine {
 public:
  RefPtr<Compiled> compile(const String& text, dom::Document& document, ExceptionState& es) override { return compileSelectors(text, document, es); }
  bool matches(const Compiled& c, dom::Element& element, const dom::Node* scope) override { return matchesCompiled(c, element, scope); }
  void queryAll(const Compiled& c, dom::ContainerNode& root, std::vector<dom::Element*>& out, bool firstOnly) override { queryCompiled(c, root, out, firstOnly); }
};

// The selector-driven invalidation is installed with the engine (this file is always linked with StyleEngine).
const bool kInvalidationInstalled = [] {
  installStyleInvalidation();
  // Documents without a StyleEngine (DOMParser, createHTMLDocument(), template contents) query through the shared one.
  dom::Document::setDefaultSelectorEngine(&sharedSelectorEngine());
  return true;
}();

}  // namespace

// A single simple selector takes a fast path. `#a .b > .c`: an id on the compounds reached from the subject through
// descendant or child combinators only narrows the walk (Blink's FindTraverseRootsAndExecute).
CompiledSelectorList::CompiledSelectorList(RefPtr<const css::SelectorList> list) : list_(std::move(list)) {
  (void)kInvalidationInstalled;
  if (list_->size() != 1) return;
  const css::ComplexSelectorView v = list_->at(0);
  if (v.length == 1 && !(v.rightmost[0].match == SelectorMatch::Tag && !v.rightmost[0].namespaceURI.isNull()) &&
      !(v.rightmost[0].match == SelectorMatch::Universal && !v.rightmost[0].namespaceURI.isNull())) {
    const css::SimpleSelector& s = v.rightmost[0];
    switch (s.match) {
      case SelectorMatch::Id: shape_ = Shape::Id; key_ = s.value; return;
      case SelectorMatch::Class: shape_ = Shape::Class; key_ = s.value; return;
      case SelectorMatch::Tag: shape_ = Shape::Tag; key_ = s.name; lowerKey_ = s.lowerName; return;
      case SelectorMatch::Universal: shape_ = Shape::Universal; return;
      default: return;
    }
  }
  bool ancestor = false;
  for (uint32_t i = 0; i < v.length; ++i) {
    const css::SimpleSelector& s = v.rightmost[i];
    if (ancestor && s.match == SelectorMatch::Id) ancestorId_ = s.value;
    if (i + 1 == v.length || s.isLastInComplex) break;
    if (s.relation == Combinator::SubSelector) continue;
    if (s.relation != Combinator::Descendant && s.relation != Combinator::Child) break;
    if (!ancestorId_.isNull()) break;
    ancestor = true;
  }
}

RefPtr<const css::SelectorList> parseSelectorsForQuery(const String& text, const dom::Document& document) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::SelectorParserContext ctx{document.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards,
                                 nullptr, false, false, false, true};
  return css::parseSelectorList(tokens->range(), ctx);
}

dom::SelectorEngine& sharedSelectorEngine() {
  static SharedEngine* engine = new SharedEngine();
  return *engine;
}

RefPtr<dom::SelectorEngine::Compiled> StyleEngine::compile(const String& selectors, dom::Document& document, ExceptionState& es) {
  return compileSelectors(selectors, document, es);
}

bool StyleEngine::matches(const Compiled& compiled, dom::Element& element, const dom::Node* scope) {
  return matchesCompiled(compiled, element, scope);
}

void StyleEngine::queryAll(const Compiled& compiled, dom::ContainerNode& root, std::vector<dom::Element*>& out, bool firstOnly) {
  queryCompiled(compiled, root, out, firstOnly);
}

}  // namespace web::style

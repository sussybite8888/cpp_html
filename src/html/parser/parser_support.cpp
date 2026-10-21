// Parser hooks (parser_hooks.h) and the fallback template element class
// (template_content.h).
#include <unordered_map>
#include <vector>

#include "dom/document.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/parser/parser_hooks.h"
#include "html/parser/template_content.h"

namespace web::html {

// --- parser element hooks ----------------------------------------------------------------------

namespace {

struct HookEntry {
  const StringImpl* namespaceURI;
  ParserElementHook hook;
};

std::unordered_map<const StringImpl*, std::vector<HookEntry>>& hookTable() {
  static auto* table = new std::unordered_map<const StringImpl*, std::vector<HookEntry>>();
  return *table;
}

SVGScriptProcessor& svgProcessorSlot() {
  static SVGScriptProcessor processor = nullptr;
  return processor;
}

}  // namespace

void registerParserElementHook(const AtomicString& namespaceURI, const AtomicString& localName, ParserElementHook hook) {
  if (!hook || localName.isNull()) return;
  hookTable()[localName.impl()].push_back({namespaceURI.impl(), hook});
}

bool hasParserElementHooks() { return !hookTable().empty(); }

void notifyParserElementEvent(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo& info) {
  auto& table = hookTable();
  if (table.empty()) return;
  auto it = table.find(element.localName().impl());
  if (it == table.end()) return;
  // Copy: a hook may register further hooks.
  std::vector<HookEntry> hooks = it->second;
  for (const HookEntry& h : hooks)
    if (h.namespaceURI == element.namespaceURI().impl()) h.hook(element, event, info);
}

void setSVGScriptProcessor(SVGScriptProcessor processor) { svgProcessorSlot() = processor; }
SVGScriptProcessor svgScriptProcessor() { return svgProcessorSlot(); }

// --- template contents -------------------------------------------------------------------------

namespace {

// HTML §4.12.3: the template element's contents fragment, created lazily in
// the template contents owner document. Used until html-interactive-scripting
// registers the full HTMLTemplateElement (cloning and adopting steps).
class ParserTemplateElement final : public HTMLElement, public TemplateContentHost {
 public:
  ParserTemplateElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isTemplateElement() const override { return true; }
  dom::DocumentFragment& templateContent() override {
    if (!content_) {
      content_ = dom::DocumentFragment::create(document().ensureTemplateDocument());
      content_->setIsTemplateContent(true);
    }
    return *content_;
  }

 private:
  RefPtr<dom::DocumentFragment> content_;
};

}  // namespace

dom::DocumentFragment* templateContentOf(dom::Element& element) {
  if (!element.isHTMLElement() || element.localName() != html_names::kTemplate) return nullptr;
  if (!static_cast<HTMLElement&>(element).isTemplateElement()) return nullptr;
  auto* host = dynamic_cast<TemplateContentHost*>(&element);
  return host ? &host->templateContent() : nullptr;
}

const dom::DocumentFragment* templateContentOf(const dom::Element& element) {
  return templateContentOf(const_cast<dom::Element&>(element));
}

void ensureTemplateElementClass() {
  static bool done = false;
  if (done) return;
  done = true;
  registerHTMLElements();
  ElementClassRegistry& registry = elementClassRegistry();
  if (registry.lookup(html_names::kTemplate)) return;
  registry.add<ParserTemplateElement>(html_names::kTemplate);
}

}  // namespace web::html

#include "html/elements/sections/aria_reflection.h"

#include <cstring>

#include "dom/document.h"
#include "dom/shadow_root.h"
#include "dom/tree_scope.h"

namespace web::html {

namespace {

// The explicitly set elements, per (owner, attribute), kept by the document. Entries are strong: an element that was
// given references keeps them until the attribute changes or is set to null (or the document goes away).
struct Entry {
  RefPtr<dom::Element> owner;
  std::string attribute;
  std::vector<RefPtr<dom::Element>> targets;
};
class AriaState final : public RefCounted<AriaState> {
 public:
  std::vector<Entry> entries;
  Entry* find(const dom::Element& owner, const std::string& attribute) {
    for (Entry& e : entries)
      if (e.owner.get() == &owner && e.attribute == attribute) return &e;
    return nullptr;
  }
};
const void* ariaKey() {
  static const char key = 0;
  return &key;
}
AriaState* state(dom::Document& document, bool create) {
  if (auto* existing = static_cast<AriaState*>(document.supplement(ariaKey()))) return existing;
  if (!create) return nullptr;
  RefPtr<AriaState> made = makeRef<AriaState>();
  document.setSupplement(ariaKey(), made);
  return made.get();
}

// "Is `target` in a shadow-including inclusive ancestor tree of `host`'s tree": explicit references only resolve to
// elements the host can reach by ID (its own tree or an enclosing one).
bool reachable(const dom::Element& host, const dom::Element& target) {
  for (const dom::Node* root = host.treeRoot(); root;) {
    if (target.treeRoot() == root) return true;
    root = root->isShadowRoot() ? static_cast<const dom::ShadowRoot*>(root)->host().treeRoot() : nullptr;
  }
  return false;
}

}  // namespace

dom::Element* ariaReferencedElement(const dom::Element& host, const char* attribute) {
  if (AriaState* s = state(host.document(), false))
    if (Entry* e = s->find(host, attribute)) {
      dom::Element* target = e->targets.empty() ? nullptr : e->targets[0].get();
      return target && reachable(host, *target) ? target : nullptr;
    }
  const AtomicString& id = host.getAttribute(dom::QualifiedName::attribute(AtomicString(attribute)));
  if (id.isNull() || id.isEmpty()) return nullptr;
  return host.treeScope().getElementById(id);
}

void setAriaReferencedElement(dom::Element& host, const char* attribute, dom::Element* value) {
  setAriaReferencedElements(host, attribute,
                            value ? std::optional<std::vector<RefPtr<dom::Element>>>(std::vector<RefPtr<dom::Element>>{RefPtr<dom::Element>(value)})
                                  : std::nullopt);
}

std::optional<std::vector<RefPtr<dom::Element>>> ariaReferencedElements(const dom::Element& host, const char* attribute) {
  std::vector<RefPtr<dom::Element>> out;
  if (AriaState* s = state(host.document(), false))
    if (Entry* e = s->find(host, attribute)) {
      for (const RefPtr<dom::Element>& t : e->targets)
        if (reachable(host, *t)) out.push_back(t);
      return out;
    }
  const AtomicString& ids = host.getAttribute(dom::QualifiedName::attribute(AtomicString(attribute)));
  if (ids.isNull()) return std::nullopt;
  for (const String& id : ids.string().splitOnWhitespace())
    if (dom::Element* e = host.treeScope().getElementById(AtomicString(id))) {
      bool seen = false;
      for (const RefPtr<dom::Element>& have : out) seen |= have.get() == e;
      if (!seen) out.push_back(RefPtr<dom::Element>(e));
    }
  return out;
}

void setAriaReferencedElements(dom::Element& host, const char* attribute, const std::optional<std::vector<RefPtr<dom::Element>>>& value) {
  dom::QualifiedName name = dom::QualifiedName::attribute(AtomicString(attribute));
  AriaState* s = state(host.document(), value.has_value());
  if (!value) {
    if (s)
      for (size_t i = 0; i < s->entries.size(); ++i)
        if (s->entries[i].owner.get() == &host && s->entries[i].attribute == attribute) {
          s->entries.erase(s->entries.begin() + i);
          break;
        }
    host.removeAttribute(name);
    return;
  }
  // The content attribute becomes "" first (its change clears older explicit elements), then the elements are stored.
  host.setAttribute(name, AtomicString(""));
  s = state(host.document(), true);
  Entry* e = s->find(host, attribute);
  if (!e) {
    s->entries.push_back({RefPtr<dom::Element>(&host), attribute, {}});
    e = &s->entries.back();
  }
  e->targets = *value;
}

void clearAriaReferences(dom::Element& host, const dom::QualifiedName& changed) {
  AriaState* s = state(host.document(), false);
  if (!s) return;
  // The ARIA attributes, and popovertarget / commandfor (their popoverTargetElement / commandForElement reflect the same way).
  const String& local = changed.localName().string();
  if (!local.startsWith(StringView(u"aria-")) && local != "popovertarget" && local != "commandfor") return;
  std::string attribute = changed.localName().toUtf8();
  for (size_t i = 0; i < s->entries.size(); ++i)
    if (s->entries[i].owner.get() == &host && s->entries[i].attribute == attribute) {
      s->entries.erase(s->entries.begin() + i);
      return;
    }
}

#define HTML_DEFINE_ARIA_SINGLE(get, Set, attr)                                                       \
  dom::Element* get(dom::Element& host) { return ariaReferencedElement(host, attr); }                  \
  void set##Set(dom::Element& host, dom::Element* value) { setAriaReferencedElement(host, attr, value); }
#define HTML_DEFINE_ARIA_LIST(get, Set, attr)                                                                                   \
  std::optional<std::vector<RefPtr<dom::Element>>> get(dom::Element& host) { return ariaReferencedElements(host, attr); }      \
  void set##Set(dom::Element& host, const std::optional<std::vector<RefPtr<dom::Element>>>& value) { setAriaReferencedElements(host, attr, value); }
HTML_ARIA_SINGLE_REFERENCES(HTML_DEFINE_ARIA_SINGLE)
HTML_ARIA_LIST_REFERENCES(HTML_DEFINE_ARIA_LIST)

}  // namespace web::html

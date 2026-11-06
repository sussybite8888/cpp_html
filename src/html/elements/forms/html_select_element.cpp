#include "dom/character_data.h"
#include "html/elements/forms/html_select_element.h"

#include "base/string_utils.h"
#include "dom/node_traversal.h"
#include "html/forms/form_support.h"
#include "html/forms/form_ua_shadow.h"

namespace web::html {

using namespace forms;
using dom::ElementTraversal::firstWithin;
using dom::ElementTraversal::next;
using dom::ElementTraversal::nextSkippingChildren;

namespace {
bool isTag(const dom::Node* n, const AtomicString& t) { return isHTMLTag(n, t); }

HTMLSelectElement* selectAbove(const dom::Node* start) {
  // The select an option belongs to: the nearest select ancestor, unless a datalist intervenes (§4.10.7 list of options).
  for (const dom::Node* n = start; n; n = n->parentNode()) {
    if (isTag(n, html_names::kDatalist)) return nullptr;
    if (isTag(n, html_names::kSelect)) return static_cast<HTMLSelectElement*>(const_cast<dom::Node*>(n));
  }
  return nullptr;
}
}  // namespace

// --- HTMLOptGroupElement / HTMLDataListElement -----------------------------------------------------------------------

bool HTMLOptGroupElement::isDisabledFormControl() const { return hasAttr(*this, attr_names::kDisabled); }
void HTMLOptGroupElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (mod.name.localName() == attr_names::kDisabled && mod.name.namespaceURI().isNull()) {
    pseudoChanged(*this, dom::PseudoState::Disabled);
    pseudoChanged(*this, dom::PseudoState::Enabled);
  }
}

RefPtr<dom::HTMLCollection> HTMLDataListElement::options() {
  if (!options_) {
    options_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::DataListOptions, [](const dom::Element& e) { return isTag(&e, html_names::kOption); });
    options_->releaseRootKeepAlive();
  }
  return options_;
}

void HTMLSelectedContentElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (HTMLSelectElement* s = selectAbove(parentNode())) s->updateSelectedContent();
}

// --- HTMLOptionElement ---------------------------------------------------------------------------------------------

RefPtr<HTMLOptionElement> HTMLOptionElement::createOption(dom::ExecutionContext& context, const String& text, const std::optional<String>& value,
                                                          bool defaultSelected, bool selected, ExceptionState& es) {
  dom::Document* doc = context.responsibleDocument();
  if (!doc) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "No document.");
    return nullptr;
  }
  RefPtr<dom::Element> e = doc->createElement(dom::QualifiedName::html(html_names::kOption), false);
  auto option = RefPtr<HTMLOptionElement>(static_cast<HTMLOptionElement*>(e.get()));
  if (!text.isEmpty()) option->appendChildInternal(dom::Text::create(*doc, text));
  if (value) setAttr(*option, attr_names::kValue, *value);
  if (defaultSelected) setAttr(*option, attr_names::kSelected, String::emptyString());
  if (selected) option->selectedness_ = true;
  return option;
}

HTMLSelectElement* HTMLOptionElement::ownerSelect() const { return selectAbove(parentNode()); }
HTMLFormElement* HTMLOptionElement::form() const {
  HTMLSelectElement* s = ownerSelect();
  return s ? s->formOwner() : nullptr;
}

bool HTMLOptionElement::isDisabled() const {
  if (hasAttr(*this, attr_names::kDisabled)) return true;
  const dom::Element* p = parentElement();
  return isTag(p, html_names::kOptgroup) && hasAttr(*p, attr_names::kDisabled);
}

String HTMLOptionElement::text() const {
  // §4.10.10: strip and collapse ASCII whitespace of the descendant text, ignoring script elements' subtrees.
  StringBuilder b;
  const dom::Node* n = firstChild();
  while (n) {
    if (n->isTextNode()) {
      b.append(static_cast<const dom::Text*>(n)->data());
    } else if (n->isElementNode() && (isTag(n, html_names::kScript) || static_cast<const dom::Element*>(n)->localName() == "script")) {
      while (n && n != this && !n->nextSibling()) n = n->parentNode();
      n = n && n != this ? n->nextSibling() : nullptr;
      continue;
    } else if (n->firstChild()) {
      n = n->firstChild();
      continue;
    }
    while (n && n != this && !n->nextSibling()) n = n->parentNode();
    n = n && n != this ? n->nextSibling() : nullptr;
  }
  StringBuilder out;
  bool first = true;
  for (const String& word : b.toString().splitOnWhitespace()) {
    if (!first) out.append(u' ');
    first = false;
    out.append(word);
  }
  return out.releaseString();
}
void HTMLOptionElement::setText(const String& v) {
  IgnoredExceptionState es;
  setTextContent(v, es);
}

String HTMLOptionElement::value() const {
  const AtomicString& v = attrOf(*this, attr_names::kValue);
  return v.isNull() ? text() : v.string();
}
void HTMLOptionElement::setValue(const String& v) { setAttr(*this, attr_names::kValue, v); }
String HTMLOptionElement::label() const {
  const AtomicString& v = attrOf(*this, attr_names::kLabel);
  return v.isNull() ? text() : v.string();
}
void HTMLOptionElement::setLabel(const String& v) { setAttr(*this, attr_names::kLabel, v); }

int HTMLOptionElement::index() const {
  if (HTMLSelectElement* s = ownerSelect()) {
    int i = 0;
    for (HTMLOptionElement* o : s->optionList()) {
      if (o == this) return i;
      ++i;
    }
    return 0;
  }
  if (const dom::Element* p = parentElement(); isTag(p, html_names::kDatalist)) {
    int i = 0;
    for (const dom::Element* e = firstWithin(*p); e; e = next(*e, p)) {
      if (e == this) return i;
      if (isTag(e, html_names::kOption)) ++i;
    }
  }
  return 0;
}

void HTMLOptionElement::setSelectednessInternal(bool v) {
  if (selectedness_ == v) return;
  selectedness_ = v;
  pseudoChanged(*this, dom::PseudoState::Checked);
}

void HTMLOptionElement::setSelected(bool v) {
  // §4.10.10: set selectedness, then ask the select to reset. Deviation (Blink): this setter leaves the dirtiness alone, so
  // a later `selected` content attribute change still applies; selectedIndex / value assignments make the option dirty.
  selectedness_ = v;
  pseudoChanged(*this, dom::PseudoState::Checked);
  if (HTMLSelectElement* s = ownerSelect()) {
    if (v) s->optionSelected(*this);
    else s->optionsChanged();
  }
}

void HTMLOptionElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kSelected) {
    pseudoChanged(*this, dom::PseudoState::Default);
    if (!dirtiness_) {
      selectedness_ = !mod.newValue.isNull();
      pseudoChanged(*this, dom::PseudoState::Checked);
      if (HTMLSelectElement* s = ownerSelect()) {
        if (selectedness_) s->optionSelected(*this);
        else s->optionsChanged();
      }
    }
  } else if (n == attr_names::kDisabled) {
    pseudoChanged(*this, dom::PseudoState::Disabled);
    pseudoChanged(*this, dom::PseudoState::Enabled);
  } else if (n == attr_names::kValue || n == attr_names::kLabel) {
    if (selectedness_)
      if (HTMLSelectElement* s = ownerSelect()) s->validityChanged();
  }
}

void HTMLOptionElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  // While the parser builds the select, the select's popping steps run the selectedness algorithm once (linear parsing).
  if (createdByParser() && document().parsing()) return;
  if (HTMLSelectElement* s = ownerSelect()) {
    if (selectedness_ && !s->isMultiple()) s->optionSelected(*this);
    else s->optionsChanged();
  }
}
void HTMLOptionElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (HTMLSelectElement* s = selectAbove(&insertionPoint)) s->optionsChanged();
}
void HTMLOptionElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  if (selectedness_)
    if (HTMLSelectElement* s = ownerSelect()) {
      s->updateSelectedContent();
      s->validityChanged();
    }
}
void HTMLOptionElement::cloneNonAttributePropertiesFrom(const dom::Element& source) {
  const auto& other = static_cast<const HTMLOptionElement&>(source);
  selectedness_ = other.selectedness_;
  dirtiness_ = other.dirtiness_;
}

// --- HTMLOptionsCollection ---------------------------------------------------------------------------------------------

HTMLOptionsCollection::HTMLOptionsCollection(HTMLSelectElement& select)
    : HTMLCollection(select, dom::CollectionType::SelectOptions, [&select](const dom::Element& e) { return select.isOptionOfThis(e); }),
      select_(&select) {
  releaseRootKeepAlive();
}

// --- HTMLSelectElement ----------------------------------------------------------------------------------------------

HTMLSelectElement::HTMLSelectElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFormControlElement(document, name) {}
HTMLSelectElement::~HTMLSelectElement() {
  if (options_) options_->selectDestroyed();
}

String HTMLSelectElement::autocomplete() const { return attrString(*this, attr_names::kAutocomplete); }
void HTMLSelectElement::setAutocomplete(const String& v) { setAttr(*this, attr_names::kAutocomplete, v); }
bool HTMLSelectElement::isMultiple() const { return hasAttr(*this, attr_names::kMultiple); }
unsigned HTMLSelectElement::displaySize() const {
  auto n = parseInteger(attrString(*this, attr_names::kSize));
  return n && *n > 0 ? static_cast<unsigned>(std::min<int64_t>(*n, 2147483647)) : (isMultiple() ? 4u : 1u);
}

bool HTMLSelectElement::isOptionOfThis(const dom::Element& e) const { return isTag(&e, html_names::kOption) && selectAbove(e.parentNode()) == this; }

std::vector<HTMLOptionElement*> HTMLSelectElement::optionList() const {
  std::vector<HTMLOptionElement*> out;
  for (dom::Element* e = firstWithin(*this); e;) {
    if (isTag(e, html_names::kSelect) || isTag(e, html_names::kDatalist)) {
      e = nextSkippingChildren(*e, this);
    } else if (isTag(e, html_names::kOption)) {
      out.push_back(static_cast<HTMLOptionElement*>(e));
      e = nextSkippingChildren(*e, this);
    } else {
      e = next(*e, this);
    }
  }
  return out;
}

RefPtr<HTMLOptionsCollection> HTMLSelectElement::options() {
  if (!options_) options_ = makeRef<HTMLOptionsCollection>(*this);
  return options_;
}
unsigned HTMLSelectElement::length() { return options()->length(); }
HTMLOptionElement* HTMLSelectElement::item(unsigned index) { return static_cast<HTMLOptionElement*>(options()->item(index)); }
HTMLOptionElement* HTMLSelectElement::namedItem(const AtomicString& name) {
  if (name.isEmpty()) return nullptr;
  for (HTMLOptionElement* o : optionList())
    if (o->idAttribute() == name || attrOf(*o, attr_names::kName) == name) return o;
  return nullptr;
}

void HTMLSelectElement::setLength(unsigned v, ExceptionState& es) {
  // §4.10.7: grow with blank options or shrink from the end. The selectedness algorithm runs once, after the bulk change.
  auto list = optionList();
  if (v > 100000) return;
  RefPtr<HTMLSelectElement> keep(this);
  updating_ = true;
  if (v > list.size()) {
    for (size_t i = list.size(); i < v; ++i) appendChildInternal(document().createElement(dom::QualifiedName::html(html_names::kOption), false));
  } else {
    for (size_t i = list.size(); i > v; --i) list[i - 1]->remove();
  }
  updating_ = false;
  optionsChanged();
}

void HTMLSelectElement::add(dom::Element& element, dom::Node* before, ExceptionState& es) {
  if (element.contains(this)) return es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new child element contains the parent.");
  if (before && !before->isDescendantOf(this)) return es.throwDOMException(DOMExceptionCode::NotFoundError, "The node before which the new node is to be inserted is not a child of this node.");
  if (&element == before) return;
  dom::ContainerNode* parent = before ? before->parentNode() : this;
  parent->insertBefore(RefPtr<dom::Node>(&element), before, es);
}

void HTMLSelectElement::add(const AddElement& element, const AddBefore& before, ExceptionState& es) {
  dom::Element* e = std::visit([](const auto& p) -> dom::Element* { return p.get(); }, element);
  dom::Node* reference = nullptr;
  if (before) {
    if (const auto* node = std::get_if<RefPtr<HTMLElement>>(&*before)) {
      reference = node->get();
    } else {
      auto list = optionList();
      int32_t index = std::get<int32_t>(*before);
      if (index >= 0 && static_cast<size_t>(index) < list.size()) reference = list[index];
    }
  }
  add(*e, reference, es);
}

void HTMLSelectElement::remove(int index) {
  if (index < 0) return;
  auto list = optionList();
  if (static_cast<size_t>(index) < list.size()) list[index]->remove();
}

void HTMLSelectElement::setItem(unsigned index, HTMLOptionElement* option, ExceptionState& es) {
  if (!option) return remove(static_cast<int>(index));
  auto list = optionList();
  if (index > list.size()) {
    if (index > 100000) return;
    for (size_t i = list.size(); i < index; ++i) appendChild(document().createElement(dom::QualifiedName::html(html_names::kOption), false), es);
  }
  list = optionList();
  if (index >= list.size()) {
    appendChild(RefPtr<dom::Node>(option), es);
  } else if (list[index] != option) {
    dom::Node* existing = list[index];
    existing->parentNode()->insertBefore(RefPtr<dom::Node>(option), existing, es);
    if (!es.hadException()) existing->remove();
  }
}

RefPtr<dom::HTMLCollection> HTMLSelectElement::selectedOptions() {
  if (!selectedOptions_) {
    selectedOptions_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::SelectedOptions, [this](const dom::Element& e) {
      return isOptionOfThis(e) && static_cast<const HTMLOptionElement&>(e).selected();
    });
    selectedOptions_->releaseRootKeepAlive();
  }
  return selectedOptions_;
}

int HTMLSelectElement::selectedIndex() {
  int i = 0;
  for (HTMLOptionElement* o : optionList()) {
    if (o->selected()) return i;
    ++i;
  }
  return -1;
}

void HTMLSelectElement::setSelectednessOf(HTMLOptionElement* only) {
  updating_ = true;
  for (HTMLOptionElement* o : optionList()) o->setSelectednessInternal(o == only);
  updating_ = false;
  document().incrementTreeVersion();  // selectedOptions is a live collection over selectedness
  updateSelectedContent();
  validityChanged();
}

void HTMLSelectElement::setSelectedIndex(int v) {
  // §4.10.7: deselect everything, then select the option at the index and make it dirty.
  auto list = optionList();
  HTMLOptionElement* target = v >= 0 && static_cast<size_t>(v) < list.size() ? list[v] : nullptr;
  setSelectednessOf(target);
  if (target) target->setDirty();
}

String HTMLSelectElement::value() {
  for (HTMLOptionElement* o : optionList())
    if (o->selected()) return o->value();
  return String::emptyString();
}
void HTMLSelectElement::setValue(const String& v) {
  // §4.10.7: the first option with that value becomes the only selected one; no match deselects everything.
  HTMLOptionElement* match = nullptr;
  for (HTMLOptionElement* o : optionList())
    if (o->value() == v) {
      match = o;
      break;
    }
  setSelectednessOf(match);
  if (match) match->setDirty();
}

void HTMLSelectElement::showPicker(ExceptionState& es) {
  if (isActuallyDisabled()) es.throwDOMException(DOMExceptionCode::InvalidStateError, "The select element is not mutable.");
}

void HTMLSelectElement::optionsChanged() {
  if (updating_) return;
  updating_ = true;
  // §4.10.7 "selectedness setting algorithm".
  auto list = optionList();
  if (!isMultiple()) {
    if (displaySize() == 1) {
      bool any = false;
      for (HTMLOptionElement* o : list) any = any || o->selected();
      if (!any)
        for (HTMLOptionElement* o : list)
          if (!o->isDisabled()) {
            o->setSelectednessInternal(true);
            break;
          }
    }
    HTMLOptionElement* last = nullptr;
    for (HTMLOptionElement* o : list)
      if (o->selected()) last = o;
    for (HTMLOptionElement* o : list)
      if (o != last) o->setSelectednessInternal(false);
  }
  updating_ = false;
  document().incrementTreeVersion();
  updateSelectedContent();
  validityChanged();
  pseudoChanged(*this, dom::PseudoState::Valid);
}

void HTMLSelectElement::optionSelected(HTMLOptionElement& option) {
  if (updating_) return;
  if (!isMultiple()) {
    updating_ = true;
    for (HTMLOptionElement* o : optionList())
      if (o != &option) o->setSelectednessInternal(false);
    updating_ = false;
  }
  optionsChanged();
}

void HTMLSelectElement::updateSelectedContent() {
  // Customizable select: the first <selectedcontent> descendant shows a clone of the selected option's children.
  if (updating_ || isMultiple()) return;
  dom::Element* content = nullptr;
  for (dom::Element* e = firstWithin(*this); e;) {
    if (isTag(e, html_names::kSelect) || isTag(e, html_names::kDatalist)) e = nextSkippingChildren(*e, this);
    else if (isTag(e, AtomicString("selectedcontent"))) {
      content = e;
      break;
    } else e = next(*e, this);
  }
  if (!content) return;
  HTMLOptionElement* chosen = nullptr;
  for (HTMLOptionElement* o : optionList())
    if (o->selected()) {
      chosen = o;
      break;
    }
  updating_ = true;
  content->removeAllChildren();
  if (chosen)
    for (dom::Node* c = chosen->firstChild(); c; c = c->nextSibling()) {
      ExceptionState es;
      if (RefPtr<dom::Node> copy = c->cloneNode(true, es)) content->appendChildInternal(copy);
    }
  updating_ = false;
}

HTMLOptionElement* HTMLSelectElement::placeholderLabelOption() const {
  if (isMultiple() || displaySize() != 1) return nullptr;
  auto list = optionList();
  if (list.empty() || list[0]->parentNode() != this || !list[0]->value().isEmpty()) return nullptr;
  return list[0];
}

void HTMLSelectElement::selectOptionByUser(HTMLOptionElement& option) {
  if (isActuallyDisabled() || option.isDisabled()) return;
  bool changed = !option.selected();
  if (isMultiple() && option.selected()) {  // a ctrl-click toggles an option of a multiple select
    option.setSelected(false);
    changed = true;
  } else {
    option.setSelected(true);
  }
  setUserInteracted();
  if (changed) {
    fireInputEvent(*this);
    fireChangeEvent(*this);
  }
}

void HTMLSelectElement::appendEntries(std::vector<FormDataEntry>& out, const dom::Element*, const String&) const {
  String name = nameAttribute();
  if (name.isEmpty()) return;
  for (HTMLOptionElement* o : optionList())
    if (o->selected() && !o->isDisabled()) {
      FormDataEntry e;
      e.name = name;
      e.value = o->value();
      out.push_back(std::move(e));
    }
}

void HTMLSelectElement::resetControl() {
  for (HTMLOptionElement* o : optionList()) {
    o->setSelectednessInternal(hasAttr(*o, attr_names::kSelected));
    o->clearDirtiness();
  }
  optionsChanged();
}

uint16_t HTMLSelectElement::computeValidity() const {
  if (!hasAttr(*this, attr_names::kRequired) || isActuallyDisabled()) return 0;
  bool any = false;
  HTMLOptionElement* placeholder = placeholderLabelOption();
  for (HTMLOptionElement* o : optionList())
    if (o->selected() && o != placeholder) any = true;
  return any ? 0 : kValueMissing;
}
String HTMLSelectElement::messageFor(ValidityBit bit) const {
  return bit == kValueMissing ? String("Please select an item in the list.") : ListedElement::messageFor(bit);
}

void HTMLSelectElement::ensureUserAgentShadowTree() {
  if (!userAgentShadowRoot()) buildSelectShadow(*this, usesMenuList());
}

void HTMLSelectElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFormControlElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kMultiple || n == attr_names::kSize) {
    if (n == attr_names::kMultiple && !isMultiple()) {  // Blink: leaving multiple keeps the first selected option only
      bool seen = false;
      for (HTMLOptionElement* o : optionList()) {
        if (seen) o->setSelectednessInternal(false);
        seen = seen || o->selected();
      }
    }
    optionsChanged();
    if (userAgentShadowRoot()) buildSelectShadow(*this, usesMenuList());
    pseudoChanged(*this, dom::PseudoState::Required);
  }
}

void HTMLSelectElement::childrenChanged(const ChildrenChange& change) {
  HTMLFormControlElement::childrenChanged(change);
  if (change.type != ChildrenChange::Type::TextChanged && !change.byParser) optionsChanged();
}

}  // namespace web::html

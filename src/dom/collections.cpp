#include "dom/collections.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- ChildNodeList ------------------------------------------------------------------------

unsigned ChildNodeList::length() const {
  if (cachedVersion_ != owner_->domTreeVersion()) {
    cache_.clear();
    for (Node* c = owner_->firstChild(); c; c = c->nextSibling()) cache_.push_back(c);
    cachedVersion_ = owner_->domTreeVersion();
  }
  return static_cast<unsigned>(cache_.size());
}

Node* ChildNodeList::item(unsigned index) const {
  length();
  return index < cache_.size() ? cache_[index] : nullptr;
}

const ScriptWrappable* ChildNodeList::wrapperOwner() const { return owner_; }

// --- LiveNodeList ---------------------------------------------------------------------------

LiveNodeList::LiveNodeList(ContainerNode& root, Filter filter, uint8_t cacheType, const AtomicString& key) : root_(&root), filter_(std::move(filter)) {
  root.registerCachedCollection(cacheType, key, AtomicString::null(), this);
}
LiveNodeList::~LiveNodeList() { root_->unregisterCachedCollection(this); }
void LiveNodeList::update() const {
  if (cachedVersion_ == root_->domTreeVersion()) return;
  cache_.clear();
  for (Element* e = ElementTraversal::firstWithin(*root_); e; e = ElementTraversal::next(*e, root_.get()))
    if (filter_(*e)) cache_.push_back(e);
  cachedVersion_ = root_->domTreeVersion();
}
unsigned LiveNodeList::length() const {
  update();
  return static_cast<unsigned>(cache_.size());
}
Node* LiveNodeList::item(unsigned index) const {
  update();
  return index < cache_.size() ? cache_[index] : nullptr;
}
const ScriptWrappable* LiveNodeList::wrapperOwner() const { return root_.get(); }

// --- HTMLCollection -------------------------------------------------------------------------

HTMLCollection::HTMLCollection(ContainerNode& root, CollectionType type, Filter filter, bool subtree)
    : root_(&root), rootKeepAlive_(&root), type_(type), filter_(std::move(filter)), subtree_(subtree) {}

HTMLCollection::~HTMLCollection() {
  if (cached_) root_->unregisterCachedCollection(this);
}

void HTMLCollection::setCacheKey(const AtomicString& a, const AtomicString& b) {
  if (cached_) return;
  cached_ = true;
  root_->registerCachedCollection(static_cast<uint8_t>(type_), a, b, this);
}

void HTMLCollection::invalidateCacheIfNeeded() const {
  uint64_t version = root_->domTreeVersion();
  if (cachedVersion_ == version) return;
  cache_.clear();
  if (subtree_) {
    for (Element* e = ElementTraversal::firstWithin(*root_); e; e = ElementTraversal::next(*e, root_))
      if (!filter_ || filter_(*e)) cache_.push_back(e);
  } else {
    for (Element* e = ElementTraversal::firstChild(*root_); e; e = ElementTraversal::nextSibling(*e))
      if (!filter_ || filter_(*e)) cache_.push_back(e);
  }
  if (reorder_) reorder_(cache_);
  cachedVersion_ = version;
}

unsigned HTMLCollection::length() const {
  invalidateCacheIfNeeded();
  return static_cast<unsigned>(cache_.size());
}

Element* HTMLCollection::item(unsigned index) const {
  invalidateCacheIfNeeded();
  return index < cache_.size() ? cache_[index] : nullptr;
}

const std::vector<Element*>& HTMLCollection::elements() const {
  invalidateCacheIfNeeded();
  return cache_;
}

Element* HTMLCollection::namedItem(const AtomicString& name) const {
  // DOM §4.2.10.2 namedItem(): the first element whose ID is key or, for an
  // HTML-namespace element, whose name attribute is key.
  if (name.isEmpty()) return nullptr;
  invalidateCacheIfNeeded();
  for (Element* e : cache_)
    if (e->idAttribute() == name || (e->namespaceURI() == ns_names::kHTML && e->getAttribute(QualifiedName::attribute(attr_names::kName)) == name))
      return e;
  return nullptr;
}

std::vector<String> HTMLCollection::supportedPropertyNames() const {
  invalidateCacheIfNeeded();
  std::vector<String> out;
  auto add = [&](const AtomicString& s) {
    if (s.isEmpty()) return;
    for (const String& have : out)
      if (have == s.string()) return;
    out.push_back(s.string());
  };
  for (Element* e : cache_) {
    add(e->idAttribute());
    if (e->namespaceURI() == ns_names::kHTML) add(e->getAttribute(QualifiedName::attribute(attr_names::kName)));
  }
  return out;
}

const ScriptWrappable* HTMLCollection::wrapperOwner() const { return root_; }

// --- DOMTokenList ------------------------------------------------------------------------------

DOMTokenList::DOMTokenList(Element& element, const QualifiedName& attribute, std::function<bool(const String&)> supported)
    : element_(&element), attribute_(attribute), supported_(std::move(supported)) {}

std::vector<String> DOMTokenList::tokens() const {
  std::vector<String> out;
  for (const String& t : element_->getAttribute(attribute_).string().splitOnWhitespace())
    if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
  return out;
}

unsigned DOMTokenList::length() const { return static_cast<unsigned>(tokens().size()); }
String DOMTokenList::item(unsigned index) const {
  auto t = tokens();
  return index < t.size() ? t[index] : String();
}
bool DOMTokenList::contains(const String& token) const {
  auto t = tokens();
  return std::find(t.begin(), t.end(), token) != t.end();
}

bool DOMTokenList::validateToken(const String& token, ExceptionState& es) const {
  if (token.isEmpty()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The token provided must not be empty.");
    return false;
  }
  for (char16_t c : token.view())
    if (isASCIIWhitespace(c)) {
      es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The token provided ('" + token + "') contains HTML space characters, which are not valid in tokens.");
      return false;
    }
  return true;
}

void DOMTokenList::updateAttribute(const std::vector<String>& tokens) {
  // DOM §7.1 update steps: no attribute is created for an empty set.
  if (tokens.empty() && element_->getAttribute(attribute_).isNull()) return;
  StringBuilder sb;
  for (size_t i = 0; i < tokens.size(); ++i) {
    if (i) sb.append(u' ');
    sb.append(tokens[i]);
  }
  element_->setAttribute(attribute_, AtomicString(sb.releaseString()));
}

void DOMTokenList::add(const std::vector<String>& toAdd, ExceptionState& es) {
  for (const String& t : toAdd)
    if (!validateToken(t, es)) return;
  auto t = tokens();
  for (const String& a : toAdd)
    if (std::find(t.begin(), t.end(), a) == t.end()) t.push_back(a);
  updateAttribute(t);
}

void DOMTokenList::remove(const std::vector<String>& toRemove, ExceptionState& es) {
  for (const String& t : toRemove)
    if (!validateToken(t, es)) return;
  auto t = tokens();
  for (const String& r : toRemove) t.erase(std::remove(t.begin(), t.end(), r), t.end());
  updateAttribute(t);
}

bool DOMTokenList::toggle(const String& token, std::optional<bool> force, ExceptionState& es) {
  if (!validateToken(token, es)) return false;
  bool has = contains(token);
  if (has) {
    if (!force.has_value() || !*force) {
      remove({token}, es);
      return false;
    }
    return true;
  }
  if (!force.has_value() || *force) {
    add({token}, es);
    return true;
  }
  return false;
}

bool DOMTokenList::replace(const String& token, const String& newToken, ExceptionState& es) {
  // DOM §7.1 replace(): both SyntaxError checks precede the whitespace checks.
  if (token.isEmpty() || newToken.isEmpty()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The token provided must not be empty.");
    return false;
  }
  if (!validateToken(token, es) || !validateToken(newToken, es)) return false;
  auto t = tokens();
  auto it = std::find(t.begin(), t.end(), token);
  if (it == t.end()) return false;
  auto existing = std::find(t.begin(), t.end(), newToken);
  if (existing != t.end() && existing != it) {
    t.erase(it);
  } else {
    *it = newToken;
  }
  updateAttribute(t);
  return true;
}

bool DOMTokenList::supports(const String& token, ExceptionState& es) const {
  if (!supported_) {
    es.throwTypeError("DOMTokenList has no supported tokens.");
    return false;
  }
  return supported_(token.toLowerASCII());
}

String DOMTokenList::value() const {
  const AtomicString& v = element_->getAttribute(attribute_);
  return v.isNull() ? String::emptyString() : v.string();
}
void DOMTokenList::setValue(const String& v) { element_->setAttribute(attribute_, AtomicString(v)); }
const ScriptWrappable* DOMTokenList::wrapperOwner() const { return element_; }

// --- DOMStringMap ----------------------------------------------------------------------------

std::vector<String> DOMStringMap::names() const {
  std::vector<String> out;
  for (const Attribute& a : element_->attributes())
    if (a.name.namespaceURI().isNull() && a.name.localName().string().startsWith(u"data-")) {
      bool valid = true;
      for (char16_t c : a.name.localName().view())
        if (isASCIIUpper(c)) valid = false;
      if (valid) out.push_back(toPropertyName(a.name.localName().string()));
    }
  return out;
}

String DOMStringMap::toAttributeName(const String& property, ExceptionState& es) {
  StringBuilder sb;
  sb.append("data-");
  StringView v = property.view();
  for (size_t i = 0; i < v.size(); ++i) {
    char16_t c = v[i];
    if (c == '-' && i + 1 < v.size() && isASCIILower(v[i + 1])) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, "'" + property + "' is not a valid property name.");
      return String();
    }
    if (isASCIIUpper(c)) {
      sb.append(u'-');
      sb.append(static_cast<char16_t>(toASCIILower(c)));
    } else {
      sb.append(c);
    }
  }
  return sb.releaseString();
}

String DOMStringMap::toPropertyName(const String& attribute) {
  StringBuilder sb;
  StringView v = attribute.view().substr(5);  // after "data-"
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '-' && i + 1 < v.size() && isASCIILower(v[i + 1])) {
      sb.append(static_cast<char16_t>(toASCIIUpper(v[++i])));
    } else {
      sb.append(v[i]);
    }
  }
  return sb.releaseString();
}

String DOMStringMap::get(const String& name, bool& found) const {
  IgnoredExceptionState es;
  String attr = toAttributeName(name, es);
  found = false;
  if (attr.isNull()) return String();
  const AtomicString& v = element_->getAttribute(QualifiedName::attribute(AtomicString(attr)));
  found = !v.isNull();
  return v.string();
}

void DOMStringMap::set(const String& name, const String& value, ExceptionState& es) {
  // HTML §3.2.6.6 "set a value": the name must be a valid attribute local name.
  String attr = toAttributeName(name, es);
  if (es.hadException()) return;
  if (!isValidAttributeLocalName(attr.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "'" + attr + "' is not a valid attribute name.");
    return;
  }
  element_->setAttribute(QualifiedName::attribute(AtomicString(attr)), AtomicString(value));
}

bool DOMStringMap::remove(const String& name) {
  // HTML §3.2.6.6 "delete an existing named property" (never throws).
  StringBuilder sb;
  sb.append("data-");
  for (char16_t c : name.view()) {
    if (isASCIIUpper(c)) {
      sb.append(u'-');
      sb.append(static_cast<char16_t>(toASCIILower(c)));
    } else {
      sb.append(c);
    }
  }
  element_->removeAttribute(QualifiedName::attribute(AtomicString(sb.releaseString())));
  return true;
}

const ScriptWrappable* DOMStringMap::wrapperOwner() const { return element_; }

}  // namespace web::dom

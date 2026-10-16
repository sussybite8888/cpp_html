// QualifiedName: (namespace URI, prefix, local name) for elements and
// attributes, all interned. Equality for matching ignores the prefix, as the
// DOM requires; the prefix matters only for serialization.
#pragma once

#include "base/atomic_string.h"
#include "generated/dom/element_names.h"

namespace web::dom {

class QualifiedName {
 public:
  QualifiedName() = default;
  QualifiedName(const AtomicString& prefix, const AtomicString& localName, const AtomicString& namespaceURI)
      : prefix_(prefix), localName_(localName), namespace_(namespaceURI) {}
  // HTML-namespace element name.
  static QualifiedName html(const AtomicString& localName) { return QualifiedName(AtomicString::null(), localName, ns_names::kHTML); }
  // Attribute with no namespace.
  static QualifiedName attribute(const AtomicString& localName) { return QualifiedName(AtomicString::null(), localName, AtomicString::null()); }

  const AtomicString& prefix() const { return prefix_; }
  const AtomicString& localName() const { return localName_; }
  const AtomicString& namespaceURI() const { return namespace_; }
  bool hasPrefix() const { return !prefix_.isNull(); }
  // qualified name: prefix:localName or localName.
  String toString() const { return hasPrefix() ? prefix_.string() + StringView(u":") + localName_.string() : localName_.string(); }
  bool matches(const AtomicString& localName, const AtomicString& namespaceURI) const {
    return localName_ == localName && namespace_ == namespaceURI;
  }
  bool isHTML() const { return namespace_ == ns_names::kHTML; }
  bool isSVG() const { return namespace_ == ns_names::kSVG; }
  bool isMathML() const { return namespace_ == ns_names::kMathML; }

  friend bool operator==(const QualifiedName& a, const QualifiedName& b) {
    return a.localName_ == b.localName_ && a.namespace_ == b.namespace_;
  }

 private:
  AtomicString prefix_, localName_, namespace_;
};

struct QualifiedNameHash {
  size_t operator()(const QualifiedName& q) const { return q.localName().hash() * 31 + q.namespaceURI().hash(); }
};

}  // namespace web::dom

// SVG list interfaces (SVG 2 §4.7 "list interfaces"): SVGLengthList, SVGNumberList, SVGPointList, SVGStringList and
// SVGTransformList share the IDL operations of SVGListBase.
//
// A list is the value of an attribute binding (SVGAnimatedBase) and the owner of its items: changing the list or
// any item serialises the attribute again; the items of an animVal list are read-only. An item that belongs to a
// list is removed from it before it is inserted into another one (SVG 2 §4.7: "if newItem is already in a list, it
// is removed from its previous list first"), so an item never has two owners.
#pragma once

#include <algorithm>
#include <type_traits>
#include <vector>

#include "svg/dom_types/svg_values.h"

namespace web::svg {

template <class T>
inline constexpr bool kIsOwnedItem = false;
template <class T>
inline constexpr bool kIsOwnedItem<RefPtr<T>> = std::is_base_of_v<SVGValue, T>;

// `Item` is the element type the IDL returns: RefPtr<SVGLength>, RefPtr<SVGNumber>, ... or String.
template <typename Item>
class SVGListBase : public SVGValue, public SVGValueOwner {
 public:
  unsigned length() const { return static_cast<unsigned>(items_.size()); }
  unsigned numberOfItems() const { return length(); }
  void clear(ExceptionState& es) {
    if (!writable(es)) return;
    release();
    items_.clear();
    changed();
  }
  Item initialize(Item item, ExceptionState& es) {
    if (!writable(es)) return Item();
    detachFromOldOwner(item);
    release();
    items_.assign(1, item);
    adopt(item);
    changed();
    return item;
  }
  Item getItem(unsigned index, ExceptionState& es) const {
    if (index >= items_.size()) return fail(es);
    return items_[index];
  }
  // The indexed property getter (WebIDL §3.9): no exception, null past the end.
  Item getItem(unsigned index) const { return index < items_.size() ? items_[index] : Item(); }
  // §4.7: an index past the end appends.
  Item insertItemBefore(Item item, unsigned index, ExceptionState& es) {
    if (!writable(es)) return Item();
    size_t at = std::min<size_t>(index, items_.size());
    detachFromOldOwner(item);
    at = std::min<size_t>(at, items_.size());  // the item may have been removed from this very list
    items_.insert(items_.begin() + at, item);
    adopt(item);
    changed();
    return item;
  }
  Item replaceItem(Item item, unsigned index, ExceptionState& es) {
    if (!writable(es)) return Item();
    if (index >= items_.size()) return fail(es);
    if (items_[index] == item) return item;
    detachFromOldOwner(item);
    index = std::min<size_t>(index, items_.size() - 1);
    unadopt(items_[index]);
    items_[index] = item;
    adopt(item);
    changed();
    return item;
  }
  // The indexed property setter: replaceItem (§4.7 and WebIDL §3.9.3).
  void setItem(unsigned index, Item item, ExceptionState& es) { replaceItem(item, index, es); }
  Item removeItem(unsigned index, ExceptionState& es) {
    if (!writable(es)) return Item();
    if (index >= items_.size()) return fail(es);
    Item removed = items_[index];
    items_.erase(items_.begin() + index);
    unadopt(removed);
    changed();
    return removed;
  }
  Item appendItem(Item item, ExceptionState& es) {
    if (!writable(es)) return Item();
    detachFromOldOwner(item);
    items_.push_back(item);
    adopt(item);
    changed();
    return item;
  }
  const std::vector<Item>& items() const { return items_; }

  // Parsers and attribute resync: replace the contents without notifying the owner.
  void assignItems(std::vector<Item> items) {
    release();
    items_ = std::move(items);
    for (Item& i : items_) adopt(i);
  }

  // SVGValueOwner: an item changed.
  void valueChanged() override { changed(); }
  bool valuesReadOnly() const override { return isReadOnly(); }
  SVGElement* contextElement() const override { return owner() ? owner()->contextElement() : nullptr; }
  void detachItem(const SVGValue* item) override {
    if constexpr (kIsOwnedItem<Item>) {
      for (size_t i = 0; i < items_.size(); ++i)
        if (static_cast<const SVGValue*>(items_[i].get()) == item) {
          items_.erase(items_.begin() + i);
          changed();
          return;
        }
    }
  }

 protected:
  SVGListBase() = default;
  ~SVGListBase() { release(); }
  static Item fail(ExceptionState& es) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index provided is outside the range of the list.");
    return Item();
  }
  void adopt(Item& item) {
    if constexpr (kIsOwnedItem<Item>) {
      if (item) item->setOwner(this);
    }
  }
  void unadopt(Item& item) {
    if constexpr (kIsOwnedItem<Item>) {
      if (item && item->owner() == this) item->setOwner(nullptr);
    }
  }
  void release() {
    for (Item& i : items_) unadopt(i);
  }
  // An item with an owner (another list, or this one) is removed from it first.
  void detachFromOldOwner(Item& item) {
    if constexpr (kIsOwnedItem<Item>) {
      if (item && item->owner()) item->owner()->detachItem(item.get());
      if (item) item->setOwner(nullptr);
    }
  }
  std::vector<Item> items_;
};

// Shared by every list class: how the attribute value maps to and from items.
#define SVG_LIST_SERIALIZATION() \
  void setFromString(const String& text);  \
  String toString() const

class SVGLengthList final : public RefCounted<SVGLengthList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGLength>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGLengthList> create(SVGLengthMode mode = SVGLengthMode::Other) { return adoptRef(new SVGLengthList(mode)); }
  static RefPtr<SVGLengthList> parse(const String& text, SVGLengthMode mode = SVGLengthMode::Other);  // empty on a syntax error
  SVG_LIST_SERIALIZATION();

 private:
  explicit SVGLengthList(SVGLengthMode mode) : mode_(mode) {}
  SVGLengthMode mode_;
};

class SVGNumberList final : public RefCounted<SVGNumberList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGNumber>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGNumberList> create() { return adoptRef(new SVGNumberList()); }
  static RefPtr<SVGNumberList> parse(const String& text);
  SVG_LIST_SERIALIZATION();

 private:
  SVGNumberList() = default;
};

// `points` of polyline/polygon: the points before a syntax error are kept (SVG 2 §9.8 error handling).
class SVGPointList final : public RefCounted<SVGPointList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGPoint>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGPointList> create() { return adoptRef(new SVGPointList()); }
  static RefPtr<SVGPointList> parse(const String& text);
  SVG_LIST_SERIALIZATION();

 private:
  SVGPointList() = default;
};

// systemLanguage (comma-separated) and requiredExtensions (whitespace-separated), SVG 2 §5.9.
class SVGStringList final : public RefCounted<SVGStringList>, public ScriptWrappable, public SVGListBase<String> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGStringList> create(bool commaSeparated = false) { return adoptRef(new SVGStringList(commaSeparated)); }
  SVG_LIST_SERIALIZATION();

 private:
  explicit SVGStringList(bool comma) : comma_(comma) {}
  bool comma_;
};

class SVGTransformList final : public RefCounted<SVGTransformList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGTransform>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGTransformList> create() { return adoptRef(new SVGTransformList()); }
  static RefPtr<SVGTransformList> parse(const String& text);  // an invalid list is an empty list (§8.5)
  SVG_LIST_SERIALIZATION();
  // IDL createSVGTransformFromMatrix (SVG 2 §8.4).
  RefPtr<SVGTransform> createSVGTransformFromMatrix(const dom::DOMMatrix2DInit&, ExceptionState&) const;
  // SVG 2 §8.4 consolidate(): the list collapses to one matrix transform (null for an empty list).
  RefPtr<SVGTransform> consolidate(ExceptionState&);
  RefPtr<SVGTransform> consolidate() {
    IgnoredExceptionState es;
    return consolidate(es);
  }
  gfx::AffineTransform totalMatrix() const;

 private:
  SVGTransformList() = default;
};

#undef SVG_LIST_SERIALIZATION

}  // namespace web::svg

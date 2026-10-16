// SVG list interfaces (SVG 2 §4.7 "list interfaces"): SVGLengthList, SVGNumberList, SVGPointList, SVGStringList and
// SVGTransformList share the IDL operations below. Wave 0 lists own their items; svg-dom adds the live attribute
// reflection (list changes write the attribute back) and `animVal` read-only lists.
#pragma once

#include <algorithm>
#include <vector>

#include "svg/dom_types/svg_values.h"

namespace web::svg {

// `Item` is the element type the IDL returns: RefPtr<SVGLength>, RefPtr<SVGNumber>, ... or String.
template <typename Item>
class SVGListBase {
 public:
  unsigned length() const { return static_cast<unsigned>(items_.size()); }
  unsigned numberOfItems() const { return length(); }
  void clear() { items_.clear(); }
  Item initialize(Item item) {
    items_.clear();
    items_.push_back(item);
    return item;
  }
  Item getItem(unsigned index, ExceptionState& es) const {
    if (index >= items_.size()) return fail(es);
    return items_[index];
  }
  // §4.7: an index past the end appends.
  Item insertItemBefore(Item item, unsigned index) {
    items_.insert(items_.begin() + std::min<size_t>(index, items_.size()), item);
    return item;
  }
  Item replaceItem(Item item, unsigned index, ExceptionState& es) {
    if (index >= items_.size()) return fail(es);
    return items_[index] = item;
  }
  Item removeItem(unsigned index, ExceptionState& es) {
    if (index >= items_.size()) return fail(es);
    Item removed = items_[index];
    items_.erase(items_.begin() + index);
    return removed;
  }
  Item appendItem(Item item) {
    items_.push_back(item);
    return item;
  }
  const std::vector<Item>& items() const { return items_; }

 protected:
  static Item fail(ExceptionState& es) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index provided is outside the range of the list.");
    return Item();
  }
  std::vector<Item> items_;
};

// The list classes are spelled out (rather than generated) because each needs its own wrapper key.
class SVGLengthList final : public RefCounted<SVGLengthList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGLength>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGLengthList> create() { return adoptRef(new SVGLengthList()); }
  static RefPtr<SVGLengthList> parse(const String& text);  // empty list on a syntax error

 private:
  SVGLengthList() = default;
};

class SVGNumberList final : public RefCounted<SVGNumberList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGNumber>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGNumberList> create() { return adoptRef(new SVGNumberList()); }
  static RefPtr<SVGNumberList> parse(const String& text);

 private:
  SVGNumberList() = default;
};

class SVGPointList final : public RefCounted<SVGPointList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGPoint>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGPointList> create() { return adoptRef(new SVGPointList()); }
  static RefPtr<SVGPointList> parse(const String& text);

 private:
  SVGPointList() = default;
};

class SVGStringList final : public RefCounted<SVGStringList>, public ScriptWrappable, public SVGListBase<String> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGStringList> create() { return adoptRef(new SVGStringList()); }

 private:
  SVGStringList() = default;
};

class SVGTransformList final : public RefCounted<SVGTransformList>, public ScriptWrappable, public SVGListBase<RefPtr<SVGTransform>> {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGTransformList> create() { return adoptRef(new SVGTransformList()); }
  static RefPtr<SVGTransformList> parse(const String& text);
  // SVG 2 §8.4 consolidate(): the list collapses to one matrix transform (null for an empty list).
  RefPtr<SVGTransform> consolidate();
  gfx::AffineTransform totalMatrix() const;

 private:
  SVGTransformList() = default;
};

}  // namespace web::svg

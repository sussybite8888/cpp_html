// Builds an OffsetMapping while the items builder consumes text (Blink's OffsetMappingBuilder).
#pragma once

#include <memory>
#include <vector>

#include "layout/inline/inline_item.h"

namespace web::layout {

class OffsetMappingBuilder {
 public:
  // Following appends belong to `object`: `node` is what its DOM offsets count in, from `domStart`.
  void setSource(const LayoutObject* object, const dom::Node* node, uint32_t domStart);
  // Text with no DOM source (bidi controls, U+FFFC of atomic inlines) only moves content offsets.
  void appendUnmapped(uint32_t length) { content_ += length; }
  void appendIdentity(uint32_t length) { append(OffsetMapping::UnitType::Identity, length, length); }
  void appendCollapsed(uint32_t domLength) { append(OffsetMapping::UnitType::Collapsed, domLength, 0); }
  void appendVariable(uint32_t domLength, uint32_t contentLength) {
    append(OffsetMapping::UnitType::Variable, domLength, contentLength);
  }
  // The code unit at text-content offset `offset` was removed from the text, or a space was inserted there again.
  void collapseTrailingSpace(uint32_t offset);
  void restoreTrailingSpace(uint32_t offset);
  std::unique_ptr<OffsetMapping> finish(const String& textContent);

 private:
  void append(OffsetMapping::UnitType, uint32_t domLength, uint32_t contentLength);
  std::vector<OffsetMapping::Unit> units_;
  const LayoutObject* object_ = nullptr;
  const dom::Node* node_ = nullptr;
  uint32_t dom_ = 0, content_ = 0;
};

}  // namespace web::layout

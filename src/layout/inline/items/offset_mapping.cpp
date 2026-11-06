// OffsetMapping: DOM offsets <-> text-content offsets through units (identity, collapsed, variable), as Blink's
// OffsetMapping and OffsetMappingBuilder. CSS Text 3 §4.1 white-space processing and §2.1 text-transform are what
// make the two differ; every Range, caret and text-box query goes through here.
#include <algorithm>

#include "layout/inline/items/offset_mapping_builder.h"
#include "layout/layout_object.h"
#include "style/computed_style.h"

namespace web::layout {

using Unit = OffsetMapping::Unit;
using UnitType = OffsetMapping::UnitType;

uint32_t Unit::firstDomOffset(uint32_t offset) const {
  if (type == UnitType::Identity) return domStart + (offset - contentStart);
  return offset < contentEnd || contentStart == contentEnd ? domStart : domEnd;
}

uint32_t Unit::lastDomOffset(uint32_t offset) const {
  if (type == UnitType::Identity) return domStart + (offset - contentStart);
  return offset > contentStart || contentStart == contentEnd ? domEnd : domStart;
}

OffsetMapping::Range OffsetMapping::rangeFor(const LayoutObject& o) const {
  auto it = objects_.find(&o);
  return it == objects_.end() ? Range{} : it->second;
}

std::optional<uint32_t> OffsetMapping::textContentOffset(const dom::Node& node, uint32_t domOffset) const {
  auto it = nodes_.find(&node);
  if (it == nodes_.end()) return std::nullopt;
  const Unit* last = nullptr;
  for (const Range& r : it->second) {  // ::first-letter: the letter's object, then the remainder's
    for (uint32_t i = r.first; i < r.first + r.count; ++i) {
      const Unit& u = units_[i];
      last = &u;
      if (domOffset >= u.domEnd) continue;
      if (domOffset < u.domStart) return u.contentStart;
      if (u.type == UnitType::Identity) return u.contentStart + (domOffset - u.domStart);
      return domOffset == u.domStart ? u.contentStart : u.contentEnd;
    }
  }
  return last ? std::optional<uint32_t>(last->contentEnd) : std::nullopt;
}

OffsetMapping::DomPosition OffsetMapping::domPosition(uint32_t contentOffset, bool preferAfter) const {
  // The units are in text-content order: the first unit that ends at or after the offset, or with `preferAfter` the
  // last one that starts at or before it.
  auto byEnd = std::lower_bound(units_.begin(), units_.end(), contentOffset,
                                [](const Unit& u, uint32_t v) { return u.contentEnd < v; });
  if (byEnd == units_.end()) return {nullptr, 0};
  if (byEnd->contentStart > contentOffset) return {byEnd->node, byEnd->domStart};
  if (!preferAfter) return {byEnd->node, byEnd->firstDomOffset(contentOffset)};
  auto last = byEnd;
  for (auto next = byEnd + 1; next != units_.end() && next->contentStart <= contentOffset; ++next) last = next;
  return {last->node, last->lastDomOffset(contentOffset)};
}

std::pair<uint32_t, uint32_t> OffsetMapping::textContentRange(const LayoutObject& o) const {
  const Range r = rangeFor(o);
  return r.count ? std::pair(units_[r.first].contentStart, units_[r.first + r.count - 1].contentEnd)
      : std::pair(0u, 0u);
}

uint32_t OffsetMapping::domOffsetFor(const LayoutObject& o, uint32_t contentOffset, bool preferAfter) const {
  const Range r = rangeFor(o);
  if (!r.count) return 0;
  const Unit* first = units_.data() + r.first;
  const Unit* end = first + r.count;
  const uint32_t offset = std::clamp(contentOffset, first->contentStart, (end - 1)->contentEnd);
  if (preferAfter) {
    const Unit* u = end - 1;
    while (u > first && u->contentStart > offset) --u;
    return u->lastDomOffset(offset);
  }
  const Unit* u = std::lower_bound(first, end, offset, [](const Unit& a, uint32_t v) { return a.contentEnd < v; });
  return u->firstDomOffset(offset);
}

std::vector<OffsetMapping::TextBoxPiece> OffsetMapping::textBoxPieces(const LayoutObject& o, uint32_t contentStart,
                                                                      uint32_t contentEnd) const {
  std::vector<TextBoxPiece> pieces;
  const Range r = rangeFor(o);
  const Unit* first = units_.data() + r.first;
  const Unit* end = first + r.count;
  // With a length-changing transform DOMSnapshot's offsets count in the transformed text, so the reference finds a
  // box's DOM offsets from where Range puts each character (tools/chrome/layout_dump.js probeOffsets). The units here
  // are what Range sees (Chrome gives the first of a collapsed run the width of the space, the others none), but a
  // character of no width then counts with the box it touches: collapsed characters, a space dropped at a line end.
  const bool probed = std::any_of(first, end, [](const Unit& u) { return u.type == UnitType::Variable; });
  const style::EWhiteSpaceCollapse collapse = o.style().whiteSpaceCollapse();
  const bool preserved = collapse == style::EWhiteSpaceCollapse::Preserve ||
                         collapse == style::EWhiteSpaceCollapse::BreakSpaces;
  for (const Unit* u = std::lower_bound(first, end, contentStart,
                                        [](const Unit& a, uint32_t v) { return a.contentEnd <= v; });
       u != end && u->contentStart < contentEnd; ++u) {
    if (u->type == UnitType::Collapsed) continue;
    const uint32_t a = std::max(u->contentStart, contentStart), b = std::min(u->contentEnd, contentEnd);
    if (a >= b) continue;
    TextBoxPiece piece{a, b, u->firstDomOffset(a), u->lastDomOffset(b)};
    if (probed) {
      const Unit* const next = u + 1 != end ? u + 1 : nullptr;
      if (pieces.empty() && u > first && (u - 1)->type == UnitType::Collapsed) piece.domStart = (u - 1)->domStart;
      if (next && next->type == UnitType::Collapsed && b == u->contentEnd) {
        piece.domEnd = next->domEnd;
      } else if (b == contentEnd && b < text_.length() && text_[b] == u' ' && !preserved) {
        const Unit& space = b < u->contentEnd ? *u : next ? *next : *u;
        piece.domEnd = space.lastDomOffset(std::min(b + 1, space.contentEnd));
      }
    }
    pieces.push_back(piece);
  }
  return pieces;
}

// --- OffsetMappingBuilder -------------------------------------------------------------------------------------------

void OffsetMappingBuilder::setSource(const LayoutObject* object, const dom::Node* node, uint32_t domStart) {
  object_ = object;
  node_ = node;
  dom_ = domStart;
}

void OffsetMappingBuilder::append(UnitType type, uint32_t domLength, uint32_t contentLength) {
  if (!domLength && !contentLength) return;
  DCHECK(object_);
  if (type != UnitType::Variable && !units_.empty()) {
    Unit& last = units_.back();
    if (last.object == object_ && last.type == type && last.domEnd == dom_ && last.contentEnd == content_) {
      last.domEnd += domLength;
      last.contentEnd += contentLength;
      dom_ += domLength;
      content_ += contentLength;
      return;
    }
  }
  units_.push_back({type, object_, node_, dom_, dom_ + domLength, content_, content_ + contentLength});
  dom_ += domLength;
  content_ += contentLength;
}

// CSS Text 3 §4.1.2: the space at `offset` turns out to collapse: its unit gives the code unit to a collapsed one.
void OffsetMappingBuilder::collapseTrailingSpace(uint32_t offset) {
  --content_;
  size_t i = units_.size();
  while (i && units_[i - 1].contentStart > offset) {
    --i;
    --units_[i].contentStart;
    --units_[i].contentEnd;
  }
  if (!i || units_[i - 1].contentEnd <= offset) return;  // the space had no DOM source
  Unit& u = units_[i - 1];
  if (u.type != UnitType::Identity) {
    --u.contentEnd;
    return;
  }
  const uint32_t before = offset - u.contentStart, after = u.contentEnd - offset - 1;
  const Unit whole = u;
  const uint32_t spaceDom = whole.domStart + before;
  Unit collapsed{UnitType::Collapsed, whole.object, whole.node, spaceDom, spaceDom + 1, offset, offset};
  Unit tail{UnitType::Identity, whole.object, whole.node, spaceDom + 1, whole.domEnd, offset, offset + after};
  std::vector<Unit> replacement;
  if (before) replacement.push_back({UnitType::Identity, whole.object, whole.node, whole.domStart, spaceDom,
                                     whole.contentStart, offset});
  replacement.push_back(collapsed);
  if (after) replacement.push_back(tail);
  units_.erase(units_.begin() + static_cast<long>(i - 1));
  units_.insert(units_.begin() + static_cast<long>(i - 1), replacement.begin(), replacement.end());
}

// The reverse: a collapsed code unit at `offset` becomes a space again.
void OffsetMappingBuilder::restoreTrailingSpace(uint32_t offset) {
  ++content_;
  size_t i = units_.size();
  while (i && (units_[i - 1].contentStart > offset ||
               (units_[i - 1].contentStart == offset && units_[i - 1].type != UnitType::Collapsed))) {
    --i;
    ++units_[i].contentStart;
    ++units_[i].contentEnd;
  }
  if (!i || units_[i - 1].type != UnitType::Collapsed || units_[i - 1].contentEnd != offset) return;
  Unit& u = units_[i - 1];
  const Unit whole = u;
  Unit first{UnitType::Identity, whole.object, whole.node, whole.domStart, whole.domStart + 1, offset, offset + 1};
  Unit rest{UnitType::Collapsed, whole.object, whole.node, whole.domStart + 1, whole.domEnd, offset + 1, offset + 1};
  u = first;
  if (whole.domEnd > whole.domStart + 1) units_.insert(units_.begin() + static_cast<long>(i), rest);
}

std::unique_ptr<OffsetMapping> OffsetMappingBuilder::finish(const String& text) {
  auto mapping = std::make_unique<OffsetMapping>();
  mapping->text_ = text;
  // Collapsing and restoring can leave neighbours of one type: merge them, a text box splits only where Blink's does.
  std::vector<Unit> merged;
  merged.reserve(units_.size());
  for (const Unit& u : units_) {
    if (!merged.empty() && u.type != UnitType::Variable && merged.back().type == u.type &&
        merged.back().object == u.object && merged.back().domEnd == u.domStart &&
        merged.back().contentEnd == u.contentStart) {
      merged.back().domEnd = u.domEnd;
      merged.back().contentEnd = u.contentEnd;
    } else {
      merged.push_back(u);
    }
  }
  mapping->units_ = std::move(merged);
  uint32_t i = 0;
  const uint32_t n = static_cast<uint32_t>(mapping->units_.size());
  while (i < n) {
    uint32_t j = i + 1;
    while (j < n && mapping->units_[j].object == mapping->units_[i].object) ++j;
    const OffsetMapping::Range range{i, j - i};
    mapping->objects_[mapping->units_[i].object] = range;
    if (const dom::Node* node = mapping->units_[i].node) mapping->nodes_[node].push_back(range);
    i = j;
  }
  return mapping;
}

}  // namespace web::layout

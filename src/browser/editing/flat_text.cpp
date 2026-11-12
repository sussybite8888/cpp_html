// FlatText: the rendered text of a subtree as editing sees it (Blink's TextIterator with the editing behaviours:
// "emits newline for block boundaries", "emits object replacement character", collapsed white space skipped), with a
// two-way map between its indices and DOM positions. Text comes from layout's OffsetMapping (docs/design/layout.md §10),
// so only characters that survive white-space processing (CSS Text 3 §4.1.1) are caret stops.
#include <algorithm>

#include "browser/editing/editing_internal.h"
#include "dom/character_data.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/inline/inline_item.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "style/computed_style.h"

namespace web::browser::editing {

namespace {

constexpr size_t kMaxLength = 2'000'000;  // a bound on the work per command for hostile documents

const layout::OffsetMapping* mappingOf(const layout::LayoutText& text) {
  for (const layout::InlineFragmentRef& ref : text.fragmentRefs()) {
    const layout::PhysicalFragment* f = layout::resolveInlineFragmentRef(ref, nullptr);
    if (!f || !f->isText()) continue;
    const auto& tf = static_cast<const layout::PhysicalTextFragment&>(*f);
    if (tf.itemsData() && tf.itemsData()->offsetMapping) return tf.itemsData()->offsetMapping.get();
  }
  return nullptr;
}

}  // namespace

void FlatText::build(dom::Node& root, bool editingBoundaries) {
  root_ = &root;
  boundaries_ = editingBoundaries && isEditable(root);
  buffer_.clear();
  segs_.clear();
  textSegs_.clear();
  truncated_ = false;
  pendingBrEnd_ = false;
  lastEnd_ = {&root, 0};
  needsSeparator_ = false;
  if (root.isTextNode()) emitText(static_cast<dom::Text&>(root));
  else walk(root, 0, boundaries_);
  blockEnd();
  // The last line break of the scope never opens a line of its own.
  if (!segs_.empty() && segs_.back().kind == Kind::LineBreak) popLastBreak();
  text_ = String(StringView(buffer_.data(), buffer_.size()));
  buffer_.clear();
  buffer_.shrink_to_fit();
}

void FlatText::walk(dom::Node& container, int depth, bool editable) {
  static const dom::QualifiedName kContentEditable = dom::QualifiedName::attribute(AtomicString("contenteditable"));
  if (depth > 512) return;
  for (dom::Node* child = container.firstChild(); child; child = child->nextSibling()) {
    if (buffer_.size() >= kMaxLength) {
      truncated_ = true;
      return;
    }
    if (child->isTextNode()) {
      emitText(static_cast<dom::Text&>(*child));
      continue;
    }
    if (!child->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*child);
    // Editability changes only at a contenteditable attribute (HTML §6.8.5); a non-editable element inside editable
    // content is an editing boundary: one object the caret steps over and deletion removes whole (Blink).
    const bool island = editable && e.hasAttribute(kContentEditable) && !isEditable(e);
    if (!e.layoutObject()) {
      // display: contents keeps its children in the flow; display: none (and unrendered elements) hide them.
      if (const style::ComputedStyle* s = e.computedStyle().get(); s && s->isDisplayContents() && !island) walk(e, depth + 1, editable);
      continue;
    }
    dom::ContainerNode* parent = e.parentNode();
    const unsigned index = childIndex(e);
    if (island) {
      const bool block = isBlockLevel(e);
      if (block) blockStart(e);
      emitSynthetic(Kind::Object, &e, {parent, index}, {parent, index + 1}, kObject);
      if (block) blockEnd();
    } else if (isHTMLTag(e, "br")) {
      emitSynthetic(Kind::LineBreak, &e, {parent, index}, {parent, index + 1}, u'\n');
      pendingBrEnd_ = true;
    } else if (isAtomic(e)) {
      emitSynthetic(Kind::Object, &e, {parent, index}, {parent, index + 1}, kObject);
    } else if (isBlockLevel(e)) {
      blockStart(e);
      walk(e, depth + 1, editable);
      blockEnd();
    } else {
      walk(e, depth + 1, editable);
    }
  }
}

// A <br> that a block boundary follows only holds its line open (Blink's "collapsed" line break): after content on
// its line it adds no caret stop, and the position before it ends the paragraph. On an otherwise empty line its
// newline stays: the line needs a stop, and the newline separates it from the next block.
void FlatText::dropTrailingBreak() {
  if (!pendingBrEnd_) return;
  pendingBrEnd_ = false;
  if (segs_.empty() || segs_.back().kind != Kind::LineBreak) return;
  const uint32_t at = segs_.back().flatStart;
  if (at == 0 || buffer_[at - 1] == u'\n') return;
  popLastBreak();
}

void FlatText::popLastBreak() {
  lastEnd_ = segs_.back().before;
  buffer_.pop_back();
  segs_.pop_back();
}

void FlatText::blockStart(dom::Element&) {
  dropTrailingBreak();
  needsSeparator_ = true;
}

void FlatText::blockEnd() {
  dropTrailingBreak();
  needsSeparator_ = true;
}

void FlatText::separate(const Position& next) {
  if (!needsSeparator_) return;
  needsSeparator_ = false;
  if (buffer_.empty() || buffer_.back() == u'\n') return;
  Seg s;
  s.kind = Kind::BlockSeparator;
  s.flatStart = static_cast<uint32_t>(buffer_.size());
  s.flatLength = 1;
  s.before = lastEnd_;
  s.after = next;
  segs_.push_back(std::move(s));
  buffer_.push_back(u'\n');
}

void FlatText::emitText(dom::Text& t) {
  const layout::LayoutObject* lo = t.layoutObject();
  if (!lo || !lo->isText()) return;
  const auto& lt = static_cast<const layout::LayoutText&>(*lo);
  const layout::OffsetMapping* mapping = mappingOf(lt);
  if (!mapping) return;  // no fragment: nothing of the text is rendered
  const String& data = t.data();
  const uint32_t length = static_cast<uint32_t>(data.length());
  const bool keepNewlines = preservesNewlines(t);
  const auto [contentStart, contentEnd] = mapping->textContentRange(lt);
  const std::vector<layout::OffsetMapping::Unit>& units = mapping->units();
  auto it = std::lower_bound(units.begin(), units.end(), contentStart,
                             [](const layout::OffsetMapping::Unit& u, uint32_t v) { return u.contentEnd < v; });
  for (; it != units.end() && it->contentStart <= contentEnd; ++it) {
    if (it->object != &lt || it->type == layout::OffsetMapping::UnitType::Collapsed) continue;
    const uint32_t a = std::min(it->domStart, length), b = std::min(it->domEnd, length);
    if (a >= b) continue;
    if (buffer_.size() >= kMaxLength) {
      truncated_ = true;
      return;
    }
    separate({&t, a});
    pendingBrEnd_ = false;
    Seg s;
    s.kind = Kind::Text;
    s.node = &t;
    s.domStart = a;
    s.domEnd = b;
    s.flatStart = static_cast<uint32_t>(buffer_.size());
    s.flatLength = b - a;
    textSegs_[&t].push_back(segs_.size());
    segs_.push_back(std::move(s));
    for (uint32_t i = a; i < b; ++i) {
      char16_t c = data[i];
      // CSS Text 3 §4.1.2: collapsible segment breaks and tabs render as spaces.
      if (!keepNewlines && (c == u'\n' || c == u'\r' || c == u'\t' || c == u'\f')) c = u' ';
      buffer_.push_back(c);
    }
    lastEnd_ = {&t, b};
  }
}

void FlatText::emitSynthetic(Kind kind, dom::Node* node, Position before, Position after, char16_t c) {
  separate(before);
  pendingBrEnd_ = false;  // a <br> before this one is a real line break
  Seg s;
  s.kind = kind;
  s.node = node;
  s.flatStart = static_cast<uint32_t>(buffer_.size());
  s.flatLength = 1;
  s.before = std::move(before);
  s.after = std::move(after);
  lastEnd_ = s.after;
  segs_.push_back(std::move(s));
  buffer_.push_back(c);
}

Position FlatText::segStart(const Seg& s) const {
  return s.kind == Kind::Text ? Position{s.node, s.domStart} : s.before;
}
Position FlatText::segEnd(const Seg& s) const { return s.kind == Kind::Text ? Position{s.node, s.domEnd} : s.after; }

Position FlatText::positionAt(size_t index) const {
  if (segs_.empty() || index >= text_.length()) return lastEnd_;
  auto it = std::upper_bound(segs_.begin(), segs_.end(), index,
                             [](size_t v, const Seg& s) { return v < s.flatStart; });
  if (it == segs_.begin()) return segStart(segs_.front());
  const Seg& s = *(it - 1);
  if (s.kind == Kind::Text) return {s.node, s.domStart + static_cast<uint32_t>(std::min<size_t>(index - s.flatStart, s.flatLength))};
  return index == s.flatStart ? s.before : s.after;
}

size_t FlatText::indexOf(const Position& p) const {
  if (!p.node || segs_.empty()) return 0;
  if (p.node->isTextNode()) {
    if (auto found = textSegs_.find(p.node.get()); found != textSegs_.end()) {
      for (size_t k : found->second) {
        const Seg& s = segs_[k];
        if (p.offset <= s.domEnd) return s.flatStart + (p.offset > s.domStart ? p.offset - s.domStart : 0);
      }
      const Seg& last = segs_[found->second.back()];
      return last.flatStart + last.flatLength;
    }
  }
  // The last segment that starts at or before the position (segments are in tree order).
  size_t lo = 0, hi = segs_.size();
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (comparePositions(segStart(segs_[mid]), p) <= 0) lo = mid + 1;
    else hi = mid;
  }
  if (lo == 0) return 0;
  const Seg& s = segs_[lo - 1];
  if (comparePositions(p, segEnd(s)) >= 0) return s.flatStart + s.flatLength;
  return s.flatStart;
}

bool FlatText::isBlockSeparator(size_t i) const {
  if (i >= text_.length() || segs_.empty()) return false;
  auto it = std::upper_bound(segs_.begin(), segs_.end(), i, [](size_t v, const Seg& s) { return v < s.flatStart; });
  return it != segs_.begin() && (it - 1)->kind == Kind::BlockSeparator;
}

dom::Node* FlatText::objectAt(size_t i) const {
  if (i >= text_.length() || segs_.empty()) return nullptr;
  auto it = std::upper_bound(segs_.begin(), segs_.end(), i, [](size_t v, const Seg& s) { return v < s.flatStart; });
  return it != segs_.begin() && (it - 1)->kind == Kind::Object ? (it - 1)->node.get() : nullptr;
}

}  // namespace web::browser::editing

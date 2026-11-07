// CSS Grid 2 §7.2.6. Owned by layout-grid.
#include "layout/grid/grid_resolved_value.h"

#include "css/values/css_value.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/grid/grid_node.h"

namespace web::layout {

namespace {

void appendNames(std::string& out, const std::vector<AtomicString>* names, bool allowEmpty) {
  if (!names || names->empty()) {
    if (allowEmpty) out += out.empty() ? "[]" : " []";
    return;
  }
  out += out.empty() ? "[" : " [";
  for (size_t i = 0; i < names->size(); ++i) {
    if (i) out += ' ';
    out += (*names)[i].toUtf8();
  }
  out += ']';
}

}  // namespace

std::optional<String> resolvedGridTrackList(const LayoutBox& box, bool columns) {
  if (box.formattingContextKind() != FormattingContextKind::Grid) return std::nullopt;
  const PhysicalBoxFragment* fragment = box.firstFragment();
  const auto* layoutData = fragment ? dynamic_cast<const GridLayoutData*>(fragment->extensionData()) : nullptr;
  const auto* boxData = dynamic_cast<const GridBoxData*>(box.algorithmData());
  if (!layoutData || !boxData) return std::nullopt;
  const style::ComputedStyle& s = box.style();
  const style::GridTrackList& list = columns ? s.gridTemplateColumns() : s.gridTemplateRows();
  const size_t axis = columns ? 0 : 1;
  const std::vector<LayoutUnit>& sizes = columns ? layoutData->columnSizes : layoutData->rowSizes;
  std::vector<std::vector<AtomicString>> lineNames;
  list.expand(static_cast<size_t>(boxData->autoRepetitions[axis]), nullptr, &lineNames);
  const int start = boxData->startOffset[axis];
  const auto namesOf = [&](int line) -> const std::vector<AtomicString>* {
    const int index = line - start;
    return index >= 0 && index < static_cast<int>(lineNames.size()) ? &lineNames[index] : nullptr;
  };
  std::string out;
  const LayoutBox* parent = box.parentBox();
  if (list.subgrid && parent && parent->formattingContextKind() == FormattingContextKind::Grid && canBeSubgrid(box)) {
    // §9: the line names, one group for each line of its span in the parent.
    out = "subgrid";
    for (int line = 0; line <= static_cast<int>(sizes.size()); ++line) {
      out += ' ';
      std::string group;
      appendNames(group, namesOf(line), true);
      out += group;
    }
    return String::fromUtf8(out);
  }
  if (list.subgrid) return String::fromUtf8("none");  // §9: no parent grid to share with, whatever tracks it has made
  if (sizes.empty()) return std::nullopt;
  for (int i = 0; i <= static_cast<int>(sizes.size()); ++i) {
    appendNames(out, namesOf(i), false);
    if (i == static_cast<int>(sizes.size())) break;
    if (!out.empty()) out += ' ';
    out += css::CSSNumericValue::create(sizes[i].toDouble(), css::Unit::Px)->cssText().toUtf8();
  }
  return String::fromUtf8(out);
}

}  // namespace web::layout

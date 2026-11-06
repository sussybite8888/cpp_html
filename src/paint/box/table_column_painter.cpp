#include "paint/box/table_column_painter.h"

#include <algorithm>
#include <cmath>

#include "paint/box/border_painter.h"
#include "paint/box/box_geometry.h"

namespace web::paint::box {

namespace {

using Edge = layout::TableFragmentData::CollapsedEdge;

bool drawable(const Edge* e) {
  return e && e->width.toFloat() > 0 && e->style != css::Keyword::None && e->style != css::Keyword::Hidden && !e->color.isTransparent();
}
float widthOf(const Edge* e) { return e && e->style != css::Keyword::None && e->style != css::Keyword::Hidden ? e->width.toFloat() : 0.0f; }

}  // namespace

CollapsedGrid resolveCollapsedGrid(const layout::TableFragmentData& t, float tableWidth, float tableHeight) {
  CollapsedGrid g;
  size_t C = t.columnOffsets.size();
  size_t n = t.rowOffsets.size();
  if (C == 0 || n == 0 || C > 4096 || n > 65536) return g;
  const auto& A = t.collapsedInlineEdges;   // vertical lines: rows x (cols + 1)
  const auto& B = t.collapsedBlockEdges;    // horizontal lines: (rows + 1) x cols
  bool swapped = false;
  size_t R = 0;
  for (int attempt = 0; attempt < 2 && R == 0; ++attempt) {
    const auto& v = attempt == 0 ? A : B;
    const auto& h = attempt == 0 ? B : A;
    for (size_t candidate : {n, n - 1}) {
      if (candidate == 0) continue;
      if (v.size() == candidate * (C + 1) && h.size() == (candidate + 1) * C) {
        R = candidate;
        swapped = attempt == 1;
        break;
      }
    }
  }
  if (R == 0) return g;
  g.rows = static_cast<int>(R);
  g.cols = static_cast<int>(C);
  const auto& v = swapped ? B : A;
  const auto& h = swapped ? A : B;
  for (const Edge& e : v) g.vertical.push_back(&e);
  for (const Edge& e : h) g.horizontal.push_back(&e);
  for (size_t i = 0; i < C; ++i) g.xs.push_back(t.columnOffsets[i].toFloat());
  g.xs.push_back(t.columnWidths.size() == C ? t.columnOffsets[C - 1].toFloat() + t.columnWidths[C - 1].toFloat() : tableWidth);
  for (size_t i = 0; i < n; ++i) g.ys.push_back(t.rowOffsets[i].toFloat());
  if (R == n) g.ys.push_back(tableHeight);
  g.valid = true;
  return g;
}

bool paintCollapsedBorders(PaintContext& ctx, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset) {
  const auto* data = dynamic_cast<const layout::TableFragmentData*>(f.extensionData());
  if (!data || !data->hasCollapsedBorders) return false;
  CollapsedGrid g = resolveCollapsedGrid(*data, f.size().width.toFloat(), f.size().height.toFloat());
  if (!g.valid) return true;
  float ox = offset.left.toFloat(), oy = offset.top.toFloat();
  int R = g.rows, C = g.cols;
  auto V = [&](int row, int line) -> const Edge* { return row < 0 || row >= R ? nullptr : g.vertical[static_cast<size_t>(row) * (C + 1) + line]; };
  auto H = [&](int line, int col) -> const Edge* { return col < 0 || col >= C ? nullptr : g.horizontal[static_cast<size_t>(line) * C + col]; };
  DisplayListBuilder& b = ctx.builder();
  auto snapRange = [](float a, float c) {
    float lo = std::round(a), hi = std::round(c);
    if (hi <= lo) hi = lo + 1;
    return std::pair<float, float>(lo, hi);
  };
  // Horizontal edges first; each is extended past its ends by half the widest vertical edge meeting there so corners
  // are filled (CSS 2.1 §17.6.2: borders are centered on the grid lines).
  for (int line = 0; line <= R; ++line) {
    for (int col = 0; col < C; ++col) {
      const Edge* e = H(line, col);
      if (!drawable(e)) continue;
      float w = e->width.toFloat();
      float left = std::max(widthOf(V(line - 1, col)), widthOf(V(line, col))) / 2;
      float right = std::max(widthOf(V(line - 1, col + 1)), widthOf(V(line, col + 1))) / 2;
      auto [x0, x1] = snapRange(ox + g.xs[col] - left, ox + g.xs[col + 1] + right);
      auto [y0, y1] = snapRange(oy + g.ys[line] - w / 2, oy + g.ys[line] + w / 2);
      paintBorderRing(b, straightSideRing(gfx::Rect(x0, y0, x1 - x0, y1 - y0), Side::Top, e->style, e->color));
    }
  }
  for (int row = 0; row < R; ++row) {
    for (int line = 0; line <= C; ++line) {
      const Edge* e = V(row, line);
      if (!drawable(e)) continue;
      float w = e->width.toFloat();
      float top = std::max(widthOf(H(row, line - 1)), widthOf(H(row, line))) / 2;
      float bottom = std::max(widthOf(H(row + 1, line - 1)), widthOf(H(row + 1, line))) / 2;
      auto [x0, x1] = snapRange(ox + g.xs[line] - w / 2, ox + g.xs[line] + w / 2);
      auto [y0, y1] = snapRange(oy + g.ys[row] - top, oy + g.ys[row + 1] + bottom);
      paintBorderRing(b, straightSideRing(gfx::Rect(x0, y0, x1 - x0, y1 - y0), Side::Left, e->style, e->color));
    }
  }
  return true;
}

bool paintColumnRules(PaintContext& ctx, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset) {
  const auto* data = dynamic_cast<const layout::ColumnRuleData*>(f.extensionData());
  if (!data || data->ruleRects.empty()) return false;
  if (data->style == css::Keyword::None || data->style == css::Keyword::Hidden || data->color.isTransparent()) return true;
  constexpr size_t kMaxRules = 4096;
  size_t count = 0;
  for (const layout::PhysicalRect& r : data->ruleRects) {
    if (++count > kMaxRules) break;
    gfx::Rect rect = snappedRect(offset + r.offset, r.size);
    if (rect.isEmpty()) continue;
    // A rule between columns is tall; a rule between rows (multicol with column-span rows, grid gaps) is wide.
    Side side = rect.height >= rect.width ? Side::Left : Side::Top;
    paintBorderRing(ctx.builder(), straightSideRing(rect, side, data->style, data->color));
  }
  return true;
}

}  // namespace web::paint::box

// Owner: fonts-containers-color. SVG-in-OpenType document list.
#include "fonts/opentype/svg_glyphs.h"

#include <algorithm>

#include "fonts/opentype/woff.h"

namespace web::fonts::opentype {

std::unique_ptr<SvgGlyphs> SvgGlyphs::create(ByteSpan table) {
  ByteReader r(table);
  uint16_t version = r.u16be();
  uint32_t listOffset = r.u32be();
  if (r.failed() || version != 0 || listOffset < 10 || listOffset > table.size()) return nullptr;
  r.seek(listOffset);
  uint16_t n = r.u16be();
  auto svg = std::unique_ptr<SvgGlyphs>(new SvgGlyphs());
  svg->table_ = table;
  svg->listOffset_ = listOffset;
  for (uint16_t i = 0; i < n; ++i) {
    Record rec{r.u16be(), r.u16be(), r.u32be(), r.u32be()};
    if (r.failed()) return nullptr;
    // Documents must lie inside the table; records are sorted by glyph range and must not overlap or run backwards.
    if (rec.first > rec.last || rec.offset > table.size() - listOffset || rec.length > table.size() - listOffset - rec.offset) continue;
    if (!svg->records_.empty() && rec.first <= svg->records_.back().last) continue;
    svg->records_.push_back(rec);
  }
  if (svg->records_.empty()) return nullptr;
  return svg;
}

bool SvgGlyphs::hasGlyph(GlyphId g) const {
  auto it = std::upper_bound(records_.begin(), records_.end(), g, [](GlyphId v, const Record& r) { return v < r.first; });
  return it != records_.begin() && g <= (it - 1)->last;
}

std::optional<SvgGlyphDocument> SvgGlyphs::document(GlyphId g) const {
  auto it = std::upper_bound(records_.begin(), records_.end(), g, [](GlyphId v, const Record& r) { return v < r.first; });
  if (it == records_.begin() || g > (it - 1)->last) return std::nullopt;
  const Record& rec = *(it - 1);
  size_t index = static_cast<size_t>(it - 1 - records_.begin());
  auto cached = cache_.find(index);
  if (cached == cache_.end()) {
    ByteSpan raw = table_.subspan(static_cast<size_t>(listOffset_) + rec.offset, rec.length);
    RefPtr<SharedBuffer> buffer;
    if (raw.size() >= 3 && raw[0] == 0x1F && raw[1] == 0x8B) {
      // gzip (RFC 1952): 10 byte header, optional FEXTRA/FNAME/FCOMMENT/FHCRC fields, raw deflate, 8 byte trailer.
      size_t at = 10;
      uint8_t flg = raw[3];
      if (raw.size() < 18 || raw[2] != 8) return std::nullopt;
      if (flg & 4) {
        if (at + 2 > raw.size()) return std::nullopt;
        at += 2 + (raw[at] | (raw[at + 1] << 8));
      }
      for (uint8_t bit : {8, 16})
        if (flg & bit) {
          while (at < raw.size() && raw[at]) ++at;
          ++at;
        }
      if (flg & 2) at += 2;
      if (at >= raw.size() - 8) return std::nullopt;
      auto inflated = inflateBounded(raw.subspan(at, raw.size() - 8 - at), kMaxDocumentSize, false);
      if (!inflated) return std::nullopt;
      buffer = SharedBuffer::create(std::move(*inflated));
    } else {
      if (raw.size() > kMaxDocumentSize) return std::nullopt;
      buffer = SharedBuffer::create(raw);
    }
    cached = cache_.emplace(index, std::move(buffer)).first;
  }
  return SvgGlyphDocument{cached->second, rec.first, rec.last, "glyph" + std::to_string(g)};
}

}  // namespace web::fonts::opentype

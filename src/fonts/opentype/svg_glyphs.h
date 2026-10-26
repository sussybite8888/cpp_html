// SVG-in-OpenType ('SVG ' table, https://learn.microsoft.com/typography/opentype/spec/svg): a list of SVG documents,
// each covering a glyph ID range, optionally gzip compressed. This module exposes the (decompressed) document bytes and
// the element id of a glyph for the svg module; rendering is the svg module's job and a missing renderer falls back to the
// glyph's outline.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "base/bytes.h"
#include "fonts/font_data.h"

namespace web::fonts::opentype {

struct SvgGlyphDocument {
  RefPtr<SharedBuffer> svg;  // UTF-8 SVG, decompressed; shared by every glyph of the document
  GlyphId firstGlyph = 0, lastGlyph = 0;
  std::string elementId;  // "glyph<N>": the element to draw for the requested glyph (a document may hold several)
};

class SvgGlyphs {
 public:
  static constexpr size_t kMaxDocumentSize = 8u * 1024 * 1024;  // decompressed bytes per document

  static std::unique_ptr<SvgGlyphs> create(ByteSpan svgTable);
  bool hasGlyph(GlyphId g) const;
  // Not thread safe (documents are decompressed lazily and cached); like FontData it is used from the main thread.
  std::optional<SvgGlyphDocument> document(GlyphId g) const;
  size_t documentCount() const { return records_.size(); }

 private:
  struct Record {
    GlyphId first, last;
    uint32_t offset, length;
  };
  ByteSpan table_;
  uint32_t listOffset_ = 0;
  std::vector<Record> records_;
  mutable std::map<size_t, RefPtr<SharedBuffer>> cache_;
};

}  // namespace web::fonts::opentype

// Owner: fonts-outlines. CFF2 parsing (see cff2.h).
#include "fonts/opentype/cff2.h"

namespace web::fonts::opentype {

std::unique_ptr<Cff2Font> Cff2Font::parse(ByteSpan table) {
  if (table.size() < 5 || table[0] != 2) return nullptr;
  ByteReader r(table);
  size_t headerSize = table[2], topLength = r.u16beAt(3);
  if (headerSize < 5 || headerSize + topLength > table.size()) return nullptr;
  auto font = std::unique_ptr<Cff2Font>(new Cff2Font());
  font->table_ = table;
  std::vector<DictEntry> top;
  if (!parseDict(table.subspan(headerSize, topLength), top)) return nullptr;
  if (!CffIndex::parse(table, headerSize + topLength, true, font->gsubrs_)) return nullptr;
  size_t csAt = 0;
  if (!dictOffset(findDict(top, 17), table.size(), csAt) || !CffIndex::parse(table, csAt, true, font->charStrings_)) return nullptr;
  if (size_t at = 0; dictOffset(findDict(top, 24), table.size(), at) && at + 2 < table.size())  // u16 length, then the ItemVariationStore
    font->vstore_.init(table.subspan(at + 2));  // the u16 length is not trusted: the store carries its own offsets
  const DictEntry* fdArray = findDict(top, 0x0C24);
  CffIndex fdIndex;
  size_t fdAt = 0;
  if (!dictOffset(fdArray, table.size(), fdAt) || !CffIndex::parse(table, fdAt, true, fdIndex) || fdIndex.count == 0) return nullptr;
  const DictEntry* topMatrix = findDict(top, 0x0C07);
  for (uint32_t i = 0; i < fdIndex.count; ++i) {
    FontDict fd;
    std::vector<DictEntry> fdDict;
    if (parseDict(fdIndex.item(i), fdDict)) {
      fd.matrix = normalizedFontMatrix(topMatrix, findDict(fdDict, 0x0C07));
      if (const DictEntry* priv = findDict(fdDict, 18); priv && priv->operands.size() >= 2) {
        size_t size = 0, off = 0, rel = 0, vi = 0;
        std::vector<DictEntry> pd;
        if (dictNumber(priv->operands[0], table.size() + 1, size) && dictNumber(priv->operands[1], table.size() + 1, off) && size <= table.size() - off &&
            parseDict(table.subspan(off, size), pd)) {
          // An out-of-range vsindex is malformed: fall back to ItemVariationData 0 rather than selecting another one.
          if (dictOffset(findDict(pd, 22), font->vstore_.dataCount(), vi)) fd.vsindex = static_cast<int>(vi);
          if (dictOffset(findDict(pd, 19), table.size(), rel) && rel > 0 && rel < table.size() - off)
            fd.haveLsubrs = CffIndex::parse(table, off + rel, true, fd.lsubrs);
        }
      }
    }
    if (!fd.matrix.isIdentity()) font->hasTransform_ = true;
    font->fds_.push_back(std::move(fd));
  }
  if (size_t selAt = 0; dictOffset(findDict(top, 0x0C25), table.size(), selAt)) font->haveFdSelect_ = font->fdSelect_.init(table, selAt, font->charStrings_.count);
  return font;
}

bool Cff2Font::outline(GlyphId g, const NormalizedCoords& coords, gfx::Path& out) const {
  if (g >= charStrings_.count) return false;
  ByteSpan cs = charStrings_.item(g);
  size_t fdi = haveFdSelect_ ? static_cast<size_t>(fdSelect_.fdFor(g)) : 0;
  const FontDict& fd = fds_[fdi < fds_.size() ? fdi : 0];
  Type2Env env;
  env.cff2 = true;
  env.gsubrs = &gsubrs_;
  env.lsubrs = fd.haveLsubrs ? &fd.lsubrs : nullptr;
  env.vstore = &vstore_;
  env.coords = &coords;
  env.vsindex = fd.vsindex;
  gfx::Path path;
  bool ok = cs.empty() || runType2(cs, env, path);
  if (hasTransform_) path.transform(gfx::AffineTransform(fd.matrix.a, fd.matrix.b, fd.matrix.c, fd.matrix.d, fd.matrix.e, fd.matrix.f));
  out = std::move(path);
  return ok;
}

}  // namespace web::fonts::opentype

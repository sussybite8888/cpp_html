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
  const DictEntry* cs = findDict(top, 17);
  if (!cs || cs->operands.empty() || cs->operands[0] < 0 || !CffIndex::parse(table, static_cast<size_t>(cs->operands[0]), true, font->charStrings_)) return nullptr;
  if (const DictEntry* vs = findDict(top, 24); vs && !vs->operands.empty() && vs->operands[0] >= 0) {
    size_t at = static_cast<size_t>(vs->operands[0]);  // u16 length, then the ItemVariationStore
    if (at + 2 < table.size()) font->vstore_.init(table.subspan(at + 2));  // the u16 length is not trusted: the store carries its own offsets
  }
  const DictEntry* fdArray = findDict(top, 0x0C24);
  CffIndex fdIndex;
  if (!fdArray || fdArray->operands.empty() || fdArray->operands[0] < 0 || !CffIndex::parse(table, static_cast<size_t>(fdArray->operands[0]), true, fdIndex) ||
      fdIndex.count == 0)
    return nullptr;
  const DictEntry* topMatrix = findDict(top, 0x0C07);
  for (uint32_t i = 0; i < fdIndex.count; ++i) {
    FontDict fd;
    std::vector<DictEntry> fdDict;
    if (parseDict(fdIndex.item(i), fdDict)) {
      fd.matrix = normalizedFontMatrix(topMatrix, findDict(fdDict, 0x0C07));
      if (const DictEntry* priv = findDict(fdDict, 18); priv && priv->operands.size() >= 2) {
        double size = priv->operands[0], off = priv->operands[1];
        std::vector<DictEntry> pd;
        if (size >= 0 && off >= 0 && off + size <= table.size() && parseDict(table.subspan(static_cast<size_t>(off), static_cast<size_t>(size)), pd)) {
          if (const DictEntry* vi = findDict(pd, 22); vi && !vi->operands.empty()) fd.vsindex = static_cast<int>(vi->operands[0]);
          if (const DictEntry* subrs = findDict(pd, 19); subrs && !subrs->operands.empty() && subrs->operands[0] > 0)
            fd.haveLsubrs = CffIndex::parse(table, static_cast<size_t>(off + subrs->operands[0]), true, fd.lsubrs);
        }
      }
    }
    if (!fd.matrix.isIdentity()) font->hasTransform_ = true;
    font->fds_.push_back(std::move(fd));
  }
  if (const DictEntry* fs = findDict(top, 0x0C25); fs && !fs->operands.empty() && fs->operands[0] >= 0)
    font->haveFdSelect_ = font->fdSelect_.init(table, static_cast<size_t>(fs->operands[0]), font->charStrings_.count);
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

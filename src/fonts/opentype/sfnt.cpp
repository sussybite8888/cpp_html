// Owner: fonts-outlines. sfnt table directory and TrueType collections (see sfnt.h).
#include "fonts/opentype/sfnt.h"

#include <algorithm>

namespace web::fonts::opentype {

namespace {
constexpr uint32_t kMaxFaces = 4096;
constexpr uint32_t kMaxTables = 4096;

bool isSfntVersion(uint32_t v) { return v == kSfntTrueType || v == kSfntOtto || v == kSfntTrue || v == kSfntTyp1; }
}  // namespace

int SfntDirectory::faceCount(ByteSpan file) {
  ByteReader r(file);
  uint32_t v = r.u32be();
  if (r.failed()) return 0;
  if (v == kTtcTag) {
    r.u32be();  // TTC header version (1.0 or 2.0): the offset array is the same in both
    uint32_t n = r.u32be();
    return r.failed() ? 0 : static_cast<int>(std::min(n, kMaxFaces));
  }
  return isSfntVersion(v) ? 1 : 0;
}

std::optional<SfntDirectory> SfntDirectory::parse(ByteSpan file, int faceIndex) {
  ByteReader r(file);
  size_t base = 0;
  uint32_t version = r.u32be();
  if (r.failed()) return std::nullopt;
  if (version == kTtcTag) {
    r.u32be();
    uint32_t numFonts = std::min(r.u32be(), kMaxFaces);
    if (r.failed() || faceIndex < 0 || static_cast<uint32_t>(faceIndex) >= numFonts) return std::nullopt;
    base = r.u32beAt(12 + static_cast<size_t>(faceIndex) * 4);
    if (base == 0 || base + 12 > file.size()) return std::nullopt;
    r.seek(base);
    version = r.u32be();
  } else if (faceIndex != 0) {
    return std::nullopt;
  }
  if (!isSfntVersion(version)) return std::nullopt;
  uint16_t numTables = r.u16be();
  r.skip(6);  // searchRange, entrySelector, rangeShift: recomputed by nobody, trusted by nobody
  if (r.failed() || numTables == 0 || numTables > kMaxTables) return std::nullopt;
  SfntDirectory dir;
  dir.file_ = file;
  dir.sfntVersion_ = version;
  for (uint16_t i = 0; i < numTables; ++i) {
    Entry e;
    e.tag = r.u32be();
    r.u32be();  // checksum: ignored
    e.offset = r.u32be();
    e.length = r.u32be();
    if (r.failed()) break;  // a truncated directory keeps the records read so far
    if (e.offset >= file.size() || e.length == 0) continue;
    e.length = static_cast<uint32_t>(std::min<uint64_t>(e.length, file.size() - e.offset));
    dir.entries_.push_back(e);
  }
  if (dir.entries_.empty()) return std::nullopt;
  std::stable_sort(dir.entries_.begin(), dir.entries_.end(), [](const Entry& a, const Entry& b) { return a.tag < b.tag; });
  dir.entries_.erase(std::unique(dir.entries_.begin(), dir.entries_.end(), [](const Entry& a, const Entry& b) { return a.tag == b.tag; }),
                     dir.entries_.end());
  return dir;
}

const SfntDirectory::Entry* SfntDirectory::find(uint32_t tag) const {
  auto it = std::lower_bound(entries_.begin(), entries_.end(), tag, [](const Entry& e, uint32_t t) { return e.tag < t; });
  return it != entries_.end() && it->tag == tag ? &*it : nullptr;
}

ByteSpan SfntDirectory::table(uint32_t tag) const {
  const Entry* e = find(tag);
  return e ? file_.subspan(e->offset, e->length) : ByteSpan();
}

}  // namespace web::fonts::opentype

// Owner: fonts-outlines. sfnt table directory, TrueType collections and checksums-ignored loading.
//
// OpenType 1.9 "OpenType Font File" (§Organization of an OpenType Font): an offset table (sfntVersion 0x00010000,
// 'OTTO', 'true' or 'typ1'), numTables, searchRange/entrySelector/rangeShift, then 16-byte table records
// (tag, checkSum, offset, length). A TrueType Collection ('ttcf', header version 1 or 2) holds an array of
// offsets to such offset tables; all table offsets stay relative to the start of the file. Checksums are never
// verified (Chrome does not either). Every length is clamped to the file and every offset is validated, so a
// truncated or hostile file yields a smaller directory or no directory, never an out-of-range span.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"

namespace web::fonts::opentype {

constexpr uint32_t kSfntTrueType = 0x00010000;
constexpr uint32_t kSfntOtto = 0x4F54544F;  // 'OTTO': CFF or CFF2 outlines
constexpr uint32_t kSfntTrue = 0x74727565;  // 'true': Apple TrueType
constexpr uint32_t kSfntTyp1 = 0x74797031;  // 'typ1': Apple PostScript (treated as an sfnt wrapper)
constexpr uint32_t kTtcTag = 0x74746366;    // 'ttcf'

class SfntDirectory {
 public:
  struct Entry {
    uint32_t tag = 0;
    uint32_t offset = 0;
    uint32_t length = 0;
  };

  // Parses the directory of face `faceIndex` of `file` (0 for a plain sfnt). nullopt when the signature is not a
  // known sfnt version, the face index is out of range, or the directory itself does not fit the file.
  static std::optional<SfntDirectory> parse(ByteSpan file, int faceIndex);
  // Number of faces: the ttcf numFonts (capped at 4096), 1 for a plain sfnt, 0 for anything else.
  static int faceCount(ByteSpan file);

  uint32_t sfntVersion() const { return sfntVersion_; }
  bool hasTable(uint32_t tag) const { return find(tag) != nullptr; }
  // The table bytes (clamped to the file); empty when absent.
  ByteSpan table(uint32_t tag) const;
  const std::vector<Entry>& entries() const { return entries_; }
  ByteSpan file() const { return file_; }

 private:
  const Entry* find(uint32_t tag) const;
  ByteSpan file_;
  uint32_t sfntVersion_ = 0;
  std::vector<Entry> entries_;  // sorted by tag, duplicates dropped (first record wins)
};

}  // namespace web::fonts::opentype

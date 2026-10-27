// Owner: shaping-ot. Unicode data the itemizer needs beyond src/unicode's tables: Script_Extensions (UAX #24)
// and the Vertical_Orientation upright set (UAX #50), generated into script_data.cpp by
// tests/probes/shaping-ot/gen_script_data.py.
#pragma once

#include <cstddef>
#include <cstdint>

#include "generated/unicode/ucd_tables.h"

namespace web::fonts::shaping_data {

struct ScxRange {
  uint32_t start, end;
  uint16_t set;
};
extern const ScxRange kScxRanges[];
extern const size_t kScxRangeCount;
extern const uint16_t kScxSetOffsets[];  // set k is kScxSetScripts[offsets[k], offsets[k + 1])
extern const uint8_t kScxSetScripts[];
extern const uint32_t kUprightRanges[][2];
extern const size_t kUprightRangeCount;

}  // namespace web::fonts::shaping_data

namespace web::fonts {

// The scripts of `cp` as Blink's ICUScriptData::GetScripts lists them: the Script property first, then the
// other Script_Extensions values. Returns the count (at most `capacity`).
unsigned scriptsOf(uint32_t cp, unicode::Script* out, unsigned capacity);
// Vertical_Orientation is U, Tu or Tr: the character stays upright in `text-orientation: mixed`
// (Blink Character::IsUprightInMixedVertical).
bool isUprightInMixedVertical(uint32_t cp);

}  // namespace web::fonts

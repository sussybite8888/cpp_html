// Owner: shaping-complex. Character data of the complex shapers, generated into complex_data.cpp by
// tests/probes/shaping-complex/gen_complex_data.py (see there for the sources and the packing).
#pragma once

#include <cstddef>
#include <cstdint>

namespace web::fonts::complex_data {

// Change points: an entry starts a run of one value that lasts until the next entry.
extern const uint32_t kJoining[];  // cp << 8 | joining type (U L R D ALAPH DALATH_RISH T X = 0..7)
extern const size_t kJoiningCount;
extern const uint32_t kIndic[];  // cp << 10 | Indic/Khmer/Myanmar category << 4 | position
extern const size_t kIndicCount;
extern const uint32_t kUse[];  // cp << 8 | USE category
extern const size_t kUseCount;
// Arabic presentation forms of U+kShapingTableFirst..Last: {initial, medial, final, isolated} per character.
extern const uint16_t kShapingTable[];
extern const size_t kShapingTableCount;
extern const uint32_t kShapingTableFirst, kShapingTableLast;
// Fallback ligatures over presentation forms, in table order: {first, second, ligature},
// {first, second, third, ligature} and mark ligatures {first mark, second mark, ligature}.
extern const uint16_t kLigatures2[], kLigatures3[], kMarkLigatures[];
extern const size_t kLigatures2Count, kLigatures3Count, kMarkLigaturesCount;
// Vowel sequences that need a dotted circle before their last element: {a, b, c} (c = 0 for pairs).
extern const uint32_t kVowelConstraints[];
extern const size_t kVowelConstraintsCount;

}  // namespace web::fonts::complex_data

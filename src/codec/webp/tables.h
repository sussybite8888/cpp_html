// Constant tables shared by the VP8 and VP8L decoders (see tables.cpp).
#pragma once

#include <cstdint>

namespace web::codec::webp {

extern const uint8_t kCoeffProbaDefault[4 * 8 * 3 * 11];
extern const uint8_t kCoeffUpdateProba[4 * 8 * 3 * 11];
extern const uint8_t kBModeProba[10 * 10 * 9];
extern const uint16_t kDcQuant[128];
extern const uint16_t kAcQuant[128];
extern const uint8_t kBands[17];
extern const uint8_t kZigzag[16];
extern const uint8_t kCat3[];
extern const uint8_t kCat4[];
extern const uint8_t kCat5[];
extern const uint8_t kCat6[];
extern const uint8_t kPlaneCodeMap[120];
extern const uint8_t kCodeLengthOrder[19];

}  // namespace web::codec::webp

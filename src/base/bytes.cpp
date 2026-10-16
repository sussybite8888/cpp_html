#include "base/bytes.h"

namespace web {

uint32_t crc32(ByteSpan data, uint32_t seed) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    init = true;
  }
  uint32_t c = seed ^ 0xFFFFFFFFu;
  for (uint8_t b : data) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

uint32_t adler32(ByteSpan data, uint32_t seed) {
  uint32_t a = seed & 0xFFFF, b = seed >> 16;
  size_t i = 0;
  while (i < data.size()) {
    size_t n = std::min<size_t>(data.size() - i, 5552);
    for (size_t k = 0; k < n; ++k) {
      a += data[i + k];
      b += a;
    }
    a %= 65521;
    b %= 65521;
    i += n;
  }
  return (b << 16) | a;
}

}  // namespace web

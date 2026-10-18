#include "codec/webp/alpha.h"

#include <algorithm>

#include "codec/webp/vp8l.h"

namespace web::codec::webp {

namespace {

inline uint8_t clipGradient(int left, int top, int topLeft) {
  const int v = left + top - topLeft;
  return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
}

// Container specification, "Filtering method": the first row of every filter is
// predicted from the left neighbour (the very first pixel from 0); the first
// pixel of the other rows from the pixel above.
void unfilter(int method, int width, int height, uint8_t* plane) {
  if (method == 0) return;
  for (int y = 0; y < height; ++y) {
    uint8_t* row = plane + static_cast<size_t>(y) * width;
    const uint8_t* prev = y ? row - width : nullptr;
    if (!prev || method == 1) {
      uint8_t pred = prev ? prev[0] : 0;
      for (int x = 0; x < width; ++x) pred = row[x] = static_cast<uint8_t>(row[x] + pred);
    } else if (method == 2) {
      for (int x = 0; x < width; ++x) row[x] = static_cast<uint8_t>(row[x] + prev[x]);
    } else {
      int left = prev[0], topLeft = prev[0];
      for (int x = 0; x < width; ++x) {
        const int top = prev[x];
        left = row[x] = static_cast<uint8_t>(row[x] + clipGradient(left, top, topLeft));
        topLeft = top;
      }
    }
  }
}

}  // namespace

bool decodeAlphaPlane(ByteSpan chunk, int width, int height, std::vector<uint8_t>& plane, int* rowsDecoded) {
  if (chunk.size() < 1 || width <= 0 || height <= 0) return false;
  const int compression = chunk[0] & 3;
  const int filter = (chunk[0] >> 2) & 3;  // bits 4-5 (pre-processing) only matter to encoders
  const size_t n = static_cast<size_t>(width) * height;
  ByteSpan body = chunk.subspan(1);
  plane.assign(n, 255);
  int rowsOk = height;
  if (compression == 0) {
    if (body.size() < n) return false;
    std::copy(body.begin(), body.begin() + n, plane.begin());
  } else if (compression == 1) {
    std::vector<uint32_t> argb;
    int rows = 0;
    if (decodeVp8lStream(body, width, height, argb, rows) == LosslessStatus::Error) return false;
    rowsOk = std::min(rows, height);
    for (size_t i = 0, count = static_cast<size_t>(rowsOk) * width; i < count; ++i) plane[i] = static_cast<uint8_t>(argb[i] >> 8);
  } else {
    return false;
  }
  // Rows a truncated stream never produced stay opaque and are not unfiltered.
  unfilter(filter, width, rowsOk, plane.data());
  if (rowsDecoded) *rowsDecoded = rowsOk;
  return true;
}

}  // namespace web::codec::webp

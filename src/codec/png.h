// PNG codec (ISO/IEC 15948). Decoder handles every color type and bit depth,
// palettes with tRNS, Adam7 interlacing, color management (cICP, sRGB, iCCP, gAMA
// with cHRM, converted to sRGB the way Chrome does; see codec/color/), and APNG animation
// (acTL/fcTL/fdAT). Output is a straight-alpha RGBA8 Bitmap. The encoder writes 8-bit RGBA (or RGB when the
// image is opaque) with adaptive per-row filtering and zlib compression.
#pragma once

#include <optional>
#include <vector>

#include "base/bytes.h"
#include "gfx/bitmap.h"
#include "gfx/image.h"

namespace web::codec {

struct PngInfo {
  int width = 0, height = 0;
  int bitDepth = 8, colorType = 6;
  bool interlaced = false;
  bool animated = false;  // acTL with more than one frame
  bool hasTransparency = false;  // alpha channel or tRNS
  int frameCount = 1;
};

bool isPng(ByteSpan data);
std::optional<PngInfo> readPngInfo(ByteSpan data);
RefPtr<gfx::Bitmap> decodePng(ByteSpan data);
// Decodes all frames (APNG: fcTL/fdAT with dispose and blend ops, composed onto the canvas) as an Image; single-frame PNGs give a one-frame image.
RefPtr<gfx::BitmapImage> decodePngImage(ByteSpan data);
Bytes encodePng(const gfx::Bitmap& bitmap, int compressionLevel = 6);

}  // namespace web::codec

// Image decoding entry point: sniffs the format (MIME Sniffing §6.1 image
// type patterns) and dispatches to the matching decoder. Every decoder is
// written in-tree: PNG/APNG (png.h), JPEG baseline + progressive (jpeg.h),
// GIF with animation (gif.h), WebP lossy/lossless/animated (webp.h), BMP and
// ICO/CUR (bmp.h). PNG, JPEG and WebP carry color management (embedded profiles and
// PNG gamma/chromaticity/cICP chunks) and always return sRGB pixels; see codec/color/transform.h.
// AVIF, HEIC and TIFF are recognised (AVIF/HEIC) or ignored and never decoded. SVG is handled by the svg module, not here.
//
// Decoders are tolerant: truncated or corrupt data yields the frames that
// could be decoded, or nullptr if nothing usable was found. They never
// throw and never read out of bounds.
#pragma once

#include <optional>
#include <string>

#include "base/bytes.h"
#include "gfx/image.h"

namespace web::codec {

// Avif and Heic are recognised so callers can report them as unsupported; their decoders return null.
enum class ImageFormat { Unknown, Png, Jpeg, Gif, WebP, Bmp, Ico, Svg, Avif, Heic };

// Byte-pattern sniffing only (no MIME type consulted).
ImageFormat sniffImageFormat(ByteSpan data);
const char* mimeTypeFor(ImageFormat format);

struct ImageHeader {
  ImageFormat format = ImageFormat::Unknown;
  int width = 0, height = 0;
  bool animated = false;
  bool hasAlpha = false;
};
// Reads dimensions without decoding pixels (for intrinsic size before load
// completes and for srcset selection).
std::optional<ImageHeader> readImageHeader(ByteSpan data);

// Full decode; `densityHint` is applied to BitmapImage::density.
RefPtr<gfx::BitmapImage> decodeImage(ByteSpan data, float densityHint = 1);

}  // namespace web::codec

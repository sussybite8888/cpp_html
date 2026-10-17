#include "codec/image_decoder.h"

#include <algorithm>
#include <cstring>

#include "codec/bmp.h"
#include "codec/gif.h"
#include "codec/jpeg.h"
#include "codec/png.h"
#include "codec/webp.h"

namespace web::codec {

ImageFormat sniffImageFormat(ByteSpan d) {
  auto starts = [&](const char* sig, size_t n) { return d.size() >= n && std::memcmp(d.data(), sig, n) == 0; };
  if (isPng(d)) return ImageFormat::Png;
  if (starts("\xFF\xD8\xFF", 3)) return ImageFormat::Jpeg;
  if (starts("GIF87a", 6) || starts("GIF89a", 6)) return ImageFormat::Gif;
  if (d.size() >= 12 && std::memcmp(d.data(), "RIFF", 4) == 0 && std::memcmp(d.data() + 8, "WEBP", 4) == 0) return ImageFormat::WebP;
  if (starts("BM", 2)) return ImageFormat::Bmp;
  if (starts("\x00\x00\x01\x00", 4)) return ImageFormat::Ico;
  // Cursors (type 2) share the ICO directory layout; require a plausible first entry so that
  // arbitrary data starting with 00 00 02 00 is not claimed.
  if (starts("\x00\x00\x02\x00", 4) && d.size() >= 22 && (d[4] | (d[5] << 8)) != 0) return ImageFormat::Ico;
  // ISO BMFF "ftyp" box: AVIF and HEIC share the container (ISO/IEC 14496-12 / 23008-12).
  if (d.size() >= 12 && std::memcmp(d.data() + 4, "ftyp", 4) == 0) {
    uint32_t boxSize = (static_cast<uint32_t>(d[0]) << 24) | (d[1] << 16) | (d[2] << 8) | d[3];
    size_t end = std::min<size_t>(d.size(), boxSize >= 16 ? boxSize : d.size());
    bool heic = false;
    // Brands: major at 8, minor version at 12..16, compatible brands from 16.
    for (size_t at = 8; at + 4 <= end; at += (at == 8 ? 8 : 4)) {
      const char* b = reinterpret_cast<const char*>(d.data() + at);
      if (!std::memcmp(b, "avif", 4) || !std::memcmp(b, "avis", 4)) return ImageFormat::Avif;
      if (!std::memcmp(b, "heic", 4) || !std::memcmp(b, "heix", 4) || !std::memcmp(b, "hevc", 4) || !std::memcmp(b, "hevx", 4) ||
          !std::memcmp(b, "heim", 4) || !std::memcmp(b, "heis", 4) || !std::memcmp(b, "mif1", 4) || !std::memcmp(b, "msf1", 4))
        heic = true;
    }
    if (heic) return ImageFormat::Heic;
  }
  // SVG is not sniffable by pattern per the spec; callers use the MIME type.
  return ImageFormat::Unknown;
}

const char* mimeTypeFor(ImageFormat f) {
  switch (f) {
    case ImageFormat::Png: return "image/png";
    case ImageFormat::Jpeg: return "image/jpeg";
    case ImageFormat::Gif: return "image/gif";
    case ImageFormat::WebP: return "image/webp";
    case ImageFormat::Bmp: return "image/bmp";
    case ImageFormat::Ico: return "image/x-icon";
    case ImageFormat::Svg: return "image/svg+xml";
    case ImageFormat::Avif: return "image/avif";
    case ImageFormat::Heic: return "image/heic";
    default: return "application/octet-stream";
  }
}

std::optional<ImageHeader> readImageHeader(ByteSpan data) {
  ImageHeader h;
  h.format = sniffImageFormat(data);
  switch (h.format) {
    case ImageFormat::Png: {
      auto info = readPngInfo(data);
      if (!info) return std::nullopt;
      h.width = info->width;
      h.height = info->height;
      h.animated = info->animated;
      h.hasAlpha = info->hasTransparency;
      return h;
    }
    case ImageFormat::Jpeg: return readJpegHeader(data);
    case ImageFormat::Gif: return readGifHeader(data);
    case ImageFormat::WebP: return readWebPHeader(data);
    case ImageFormat::Bmp:
    case ImageFormat::Ico: return readBmpHeader(data);
    default: return std::nullopt;
  }
}

RefPtr<gfx::BitmapImage> decodeImage(ByteSpan data, float densityHint) {
  RefPtr<gfx::BitmapImage> image;
  switch (sniffImageFormat(data)) {
    case ImageFormat::Png: image = decodePngImage(data); break;
    case ImageFormat::Jpeg: image = decodeJpeg(data); break;
    case ImageFormat::Gif: image = decodeGif(data); break;
    case ImageFormat::WebP: image = decodeWebP(data); break;
    case ImageFormat::Bmp:
    case ImageFormat::Ico: image = decodeBmp(data); break;
    default: return nullptr;
  }
  if (image) image->density = densityHint;
  return image;
}

}  // namespace web::codec

// Stubs for decoders owned by the codec work packages. Each returns "not an
// image" so the engine shows the alt text / broken image state until the
// real decoder lands.
#include "codec/bmp.h"
#include "codec/gif.h"
#include "codec/jpeg.h"
#include "codec/webp.h"

namespace web::codec {

std::optional<ImageHeader> readJpegHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan) { return nullptr; }
Bytes encodeJpeg(const gfx::Bitmap&, float) { return {}; }

std::optional<ImageHeader> readGifHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeGif(ByteSpan) { return nullptr; }

std::optional<ImageHeader> readWebPHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeWebP(ByteSpan) { return nullptr; }

std::optional<ImageHeader> readBmpHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeBmp(ByteSpan) { return nullptr; }

}  // namespace web::codec

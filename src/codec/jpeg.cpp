// Owner: codec-jpeg. Stub split out of decoders_stub.cpp by w0-lower-modules (moved verbatim);
// codec-jpeg replaces this file with the real decoder. Until then the decoder reports
// "not an image", so the engine shows the broken-image state.
#include "codec/jpeg.h"

namespace web::codec {

std::optional<ImageHeader> readJpegHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan) { return nullptr; }
Bytes encodeJpeg(const gfx::Bitmap&, float) { return {}; }

}  // namespace web::codec

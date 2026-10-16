// Owner: codec-webp. Stub split out of decoders_stub.cpp by w0-lower-modules (moved verbatim);
// codec-webp replaces this file with the real decoder. Until then the decoder reports
// "not an image", so the engine shows the broken-image state.
#include "codec/webp.h"

namespace web::codec {

std::optional<ImageHeader> readWebPHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeWebP(ByteSpan) { return nullptr; }

}  // namespace web::codec

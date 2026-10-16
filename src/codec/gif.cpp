// Owner: codec-gif-bmp-png. Stub split out of decoders_stub.cpp by w0-lower-modules (moved verbatim);
// codec-gif-bmp-png replaces this file with the real decoder. Until then the decoder reports
// "not an image", so the engine shows the broken-image state.
#include "codec/gif.h"

namespace web::codec {

std::optional<ImageHeader> readGifHeader(ByteSpan) { return std::nullopt; }
RefPtr<gfx::BitmapImage> decodeGif(ByteSpan) { return nullptr; }

}  // namespace web::codec

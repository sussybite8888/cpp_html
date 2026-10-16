#include "codec/brotli.h"

#include <brotli/decode.h>

namespace web::codec {

std::optional<Bytes> brotliDecode(ByteSpan data, size_t expectedSize) {
  BrotliDecoderState* state = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
  if (!state) return std::nullopt;
  Bytes out;
  out.reserve(expectedSize ? expectedSize : data.size() * 4);
  const uint8_t* next_in = data.data();
  size_t available_in = data.size();
  uint8_t buffer[65536];
  BrotliDecoderResult result;
  do {
    size_t available_out = sizeof buffer;
    uint8_t* next_out = buffer;
    result = BrotliDecoderDecompressStream(state, &available_in, &next_in, &available_out, &next_out, nullptr);
    out.insert(out.end(), buffer, buffer + (sizeof buffer - available_out));
  } while (result == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT);
  BrotliDecoderDestroyInstance(state);
  if (result != BROTLI_DECODER_RESULT_SUCCESS) return std::nullopt;
  return out;
}

}  // namespace web::codec

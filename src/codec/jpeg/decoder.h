// JPEG decoder core (ITU T.81, baseline/extended-sequential/progressive
// Huffman). Pipeline: marker parser -> entropy decode into per-component
// coefficient arrays (all scans) -> dequantize + IDCT -> upsample -> color
// convert. The stages after entropy decoding mirror libjpeg-turbo (jidctint,
// jdsample, jdcolor) so output matches what Chrome produces.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "base/bytes.h"
#include "codec/jpeg/bitreader.h"
#include "codec/jpeg/tables.h"

namespace web::codec::color {
class Transform;
}

namespace web::codec::jpeg {

enum class ColorSpace : uint8_t { Gray, YCbCr, RGB, CMYK, YCCK };

struct Component {
  int id = 0, h = 1, v = 1, tq = 0;
  int widthBlocks = 0, heightBlocks = 0;  // coefficient grid, padded to whole MCUs
  int width = 0, height = 0;              // size in samples after downsampling (libjpeg downsampled_width/height)
  std::vector<int16_t> coefs;             // widthBlocks * heightBlocks blocks of 64, natural order
  std::array<uint16_t, 64> quant{};       // latched at the component's first scan (libjpeg latch_quant_tables)
  bool quantLatched = false;
  std::vector<uint8_t> plane;             // IDCT output, widthBlocks*8 x heightBlocks*8
  int dcTable = 0, acTable = 0, pred = 0;  // per-scan state
};

struct StreamInfo {
  int width = 0, height = 0, components = 0;
  bool progressive = false;
  int orientation = 1;  // EXIF 1..8
  ColorSpace colorSpace = ColorSpace::Gray;
  // Rows [validRows, height) were never decoded and come out transparent: Chrome keeps only the complete
  // iMCU rows of a truncated single-scan sequential file (the decoder is suspended at the end of the data).
  int validRows = 0;
};

class Decoder {
 public:
  explicit Decoder(ByteSpan data) : d_(data) {}

  // Parses markers up to the first SOS (headers only) or, with `scans`, decodes every scan.
  // Returns false when no valid frame header was found.
  bool parse(bool scans);
  const StreamInfo& info() const { return info_; }
  bool sawScan() const { return scanCount_ > 0; }

  // Runs IDCT, upsampling and color conversion into straight-alpha RGBA (opaque), no orientation applied.
  // `cmykProfile` (CMYK and YCCK files only) replaces the naive CMYK -> RGB formula with the profile's A2B transform.
  bool render(Bytes& rgba, const color::Transform* cmykProfile = nullptr);

  // The embedded ICC profile assembled from the APP2 "ICC_PROFILE" markers seen before the first scan, following
  // libjpeg's iccjpeg.c (the reader Chrome uses): every chunk 1..N present exactly once with a consistent count, in any
  // order; otherwise empty.
  Bytes iccProfile() const;

 private:
  int nextMarker();
  bool parseFrame(const uint8_t* s, size_t n, int marker);
  bool parseScan(const uint8_t* s, size_t n);
  void parseExif(const uint8_t* s, size_t n);
  void decodeScan(Component* comps[4], int ns, int ss, int se, int ah, int al);
  bool restart(BitReader& br, int& nextRst);
  bool resync(BitReader& br, int desired);
  void decodeBlock(BitReader& br, Component& c, int16_t* blk, int ss, int se, int ah, int al, int& eobrun);
  bool needsContextRows() const;
  void chooseColorSpace();

  struct IccChunk {
    int seq, count;
    ByteSpan data;
  };

  ByteSpan d_;
  std::vector<IccChunk> iccChunks_;
  size_t pos_ = 0;
  StreamInfo info_;
  bool haveFrame_ = false;
  bool jfif_ = false, adobe_ = false, exifSeen_ = false;
  int adobeTransform_ = 0;
  int restartInterval_ = 0;
  int hmax_ = 1, vmax_ = 1, mcusX_ = 0, mcusY_ = 0;
  int scanCount_ = 0;
  int validRows_ = -1;  // set when the first scan of a single-scan sequential file was cut short
  std::array<std::array<uint16_t, 64>, 4> quant_{};
  std::array<bool, 4> quantDefined_{};
  HuffTable dc_[4], ac_[4];
  std::vector<Component> comps_;
};

// EXIF orientation 1..8 (Exif 2.32 table 6) applied to an RGBA buffer; swaps w/h for the transposing cases.
void applyOrientation(Bytes& rgba, int& w, int& h, int orientation);

// Pixel-count limits: a hard cap and a plausibility check against the input size, so a corrupt
// header cannot make a tiny file allocate gigabytes.
constexpr int64_t kMaxPixels = int64_t{1} << 26;
constexpr int64_t kMaxPixelsPerByte = 1024;  // a flat image costs >= ~1 bit per 8x8 block (512 pixels per byte)
// Real progressive files have 10 to 30 scans; every scan walks the whole image, so a cap bounds the work of hostile files.
constexpr int kMaxScans = 256;

}  // namespace web::codec::jpeg

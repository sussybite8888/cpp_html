// PNG comparison (ARCHITECTURE.md section 14.4, "Images"). Header-only.
//
// A pixel differs when any RGBA channel differs by more than channelTolerance. The page passes when the differing
// fraction is at most `threshold`. Also reported: mean absolute channel difference (0..255) and the maximum
// channel difference. writeDiffPng() renders differing pixels red over a faded copy of the reference.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "base/bytes.h"
#include "base/file.h"
#include "base/json.h"
#include "codec/png.h"
#include "gfx/bitmap.h"

namespace web::compare {

struct ImageReport {
  int width = 0, height = 0;
  bool sizeMismatch = false;
  int refWidth = 0, refHeight = 0;
  uint64_t differing = 0, total = 0;
  double meanAbsDiff = 0;
  int maxDiff = 0;
  double threshold = 0.02;
  double fraction() const { return sizeMismatch ? 1.0 : (total ? double(differing) / double(total) : 0.0); }
  bool pass() const { return !sizeMismatch && fraction() <= threshold; }
};

inline RefPtr<gfx::Bitmap> loadPng(const std::string& path, std::string* error) {
  auto bytes = readFile(path);
  if (!bytes) {
    *error = "cannot read " + path;
    return nullptr;
  }
  auto bitmap = codec::decodePng(*bytes);
  if (!bitmap || bitmap->isEmpty()) {
    *error = "cannot decode PNG " + path;
    return nullptr;
  }
  return bitmap;
}

inline ImageReport compareImages(const gfx::Bitmap& ours, const gfx::Bitmap& ref, int channelTolerance, double threshold,
                                 RefPtr<gfx::Bitmap>* diffOut = nullptr) {
  ImageReport r;
  r.threshold = threshold;
  r.width = ours.width();
  r.height = ours.height();
  r.refWidth = ref.width();
  r.refHeight = ref.height();
  if (ours.width() != ref.width() || ours.height() != ref.height()) {
    r.sizeMismatch = true;
    r.total = static_cast<uint64_t>(ref.width()) * static_cast<uint64_t>(ref.height());
    r.differing = r.total;
    return r;
  }
  RefPtr<gfx::Bitmap> diff;
  if (diffOut) diff = gfx::Bitmap::create(ref.width(), ref.height());
  uint64_t sum = 0;
  for (int y = 0; y < ref.height(); ++y) {
    const uint8_t* a = ours.row(y);
    const uint8_t* b = ref.row(y);
    uint8_t* d = diff ? diff->row(y) : nullptr;
    for (int x = 0; x < ref.width(); ++x) {
      int worst = 0;
      for (int c = 0; c < 4; ++c) {
        int delta = std::abs(int(a[x * 4 + c]) - int(b[x * 4 + c]));
        sum += static_cast<uint64_t>(delta);
        worst = std::max(worst, delta);
      }
      r.maxDiff = std::max(r.maxDiff, worst);
      bool differs = worst > channelTolerance;
      if (differs) ++r.differing;
      if (d) {
        if (differs) {
          d[x * 4 + 0] = 255; d[x * 4 + 1] = 0; d[x * 4 + 2] = 0; d[x * 4 + 3] = 255;
        } else {
          // Faded luma of the reference.
          int luma = (b[x * 4] * 30 + b[x * 4 + 1] * 59 + b[x * 4 + 2] * 11) / 100;
          int faded = 255 - (255 - luma) / 4;
          d[x * 4 + 0] = d[x * 4 + 1] = d[x * 4 + 2] = static_cast<uint8_t>(faded);
          d[x * 4 + 3] = 255;
        }
      }
    }
  }
  r.total = static_cast<uint64_t>(ref.width()) * static_cast<uint64_t>(ref.height());
  r.meanAbsDiff = r.total ? double(sum) / (4.0 * double(r.total)) : 0.0;
  if (diffOut) *diffOut = diff;
  return r;
}

inline bool writeDiffPng(const std::string& path, const gfx::Bitmap& diff) {
  Bytes png = codec::encodePng(diff);
  return writeFile(path, png);
}

inline JsonValue toJson(const ImageReport& r) {
  JsonValue o = JsonValue::object();
  o.set("pass", r.pass());
  o.set("sizeMismatch", r.sizeMismatch);
  o.set("width", r.width);
  o.set("height", r.height);
  o.set("refWidth", r.refWidth);
  o.set("refHeight", r.refHeight);
  o.set("differingPixels", static_cast<int64_t>(r.differing));
  o.set("totalPixels", static_cast<int64_t>(r.total));
  o.set("fraction", r.fraction());
  o.set("threshold", r.threshold);
  o.set("meanAbsDiff", r.meanAbsDiff);
  o.set("maxDiff", r.maxDiff);
  return o;
}

inline std::string formatReport(const ImageReport& r) {
  char buf[256];
  std::string s = std::string("image: ") + (r.pass() ? "PASS" : "FAIL") + "\n";
  if (r.sizeMismatch) {
    std::snprintf(buf, sizeof buf, "  size mismatch: ours %dx%d, ref %dx%d\n", r.width, r.height, r.refWidth, r.refHeight);
    return s + buf;
  }
  std::snprintf(buf, sizeof buf, "  %llu of %llu pixels differ (%.4f%%, threshold %.4f%%)  mean abs diff %.4f  max diff %d\n",
                static_cast<unsigned long long>(r.differing), static_cast<unsigned long long>(r.total), r.fraction() * 100.0,
                r.threshold * 100.0, r.meanAbsDiff, r.maxDiff);
  return s + buf;
}

}  // namespace web::compare
